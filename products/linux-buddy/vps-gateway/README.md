# voice-buddy VPS gateway

P0 deployable server slice: one-shot voice upload, plus the text fallback path.

```text
XR872 wake-word + VAD + IMA ADPCM             XR872/QEMU completed ASR text
  -> POST /voice-buddy/v1/audio                 -> POST /voice-buddy/v1/chat
  -> remote ASR adapter (Bailian)               -> model adapter
  -> model adapter                              -> chat_result {session_id, seq, answer}
  -> voice_result {session_id, seq, transcript, answer}
```

The P0 gateway is a standalone public URL routed by the VPS web proxy to the
loopback service port. It does not require a WireGuard tunnel, NAT traversal
service, or a private `10.0.x.x` address. The device only stores the public URL.
Deploy the same route on TLS port 443 before production use.

## Endpoints

| Method | Path | Behaviour |
|---|---|---|
| GET | `/healthz` | Process liveness only; never checks upstreams |
| GET | `/metrics` | Prometheus text; only with `Authorization: Bearer $VB_ADMIN_TOKEN`, otherwise 404 |
| POST | `/v1/chat` | Completed ASR text -> short answer (QEMU regression, fallback channel) |
| POST | `/v1/audio` | IMA ADPCM utterance (`X-VB-*` headers) -> ASR -> model -> `voice_result` |

`/v1/audio` answers `400 bad_audio_request`, `401 unauthorized`, `408 audio_timeout`,
`413 audio_too_large`, `429 quota_exceeded`, `502 asr_unavailable` and
`502 model_unavailable` as `{error, detail}`, following the P0 contract in
`docs/vps-audio-asr-requirements.md`. The ADPCM wire format (headerless, classic
IMA, **high nibble first**, byte-for-byte equal to `audioop.lin2adpcm(pcm, 2, None)`)
is defined in `docs/voice-buddy-p0-audio-protocol.md` §2.1; the device encoder must
reproduce it, so run its output through the reference vectors listed there.
New device encoders may also send `X-VB-Sample-Count`; when present the gateway
strictly verifies encoded length and duration and removes odd-sample padding.
Existing deployed P0 firmware without this extension keeps working. Answers and
transcripts are UTF-8-safe and limited to 384 bytes for the shared C decoder.
The P1+ target architecture (WebSocket streaming, TTS, agent, memory, model
routing) is in `docs/voice-buddy-cloud-gateway-design.md`.

## Configuration

All settings come from the environment (see `gateway.env.example`); they are read
at request time. Secrets stay in `/etc/voice-buddy/gateway.env` (mode 600) and
never appear in responses or ordinary logs.

| Key | Meaning |
|---|---|
| `VB_GATEWAY_HOST` / `VB_GATEWAY_PORT` | Listen address; keep loopback behind the proxy |
| `VB_DEVICE_TOKEN` | Shared device bearer token |
| `VB_REQUIRE_DEVICE_TOKEN` | `1`: reject requests whenever the token is not configured (production). Unset: anonymous only when no token is configured, for local smoke tests; the startup log warns |
| `VB_ADMIN_TOKEN` | Token for `/metrics`; unset keeps `/metrics` at 404 |
| `VB_ASR_MODE` | `stub` (fixed transcript, no network) or `bailian` |
| `VB_ASR_API_KEY` | Bailian key for ASR; falls back to `VB_MODEL_API_KEY` |
| `VB_ASR_WS_URL` / `VB_ASR_MESSAGE_MODEL` | DashScope WebSocket endpoint / one-shot ASR model |
| `VB_ASR_TIMEOUT` | Whole ASR call budget in seconds |
| `VB_MODEL_MODE` | `echo` (fixed answer) or `openai_compatible` |
| `VB_MODEL_URL` / `VB_MODEL_NAME` / `VB_MODEL_API_KEY` / `VB_MODEL_TIMEOUT` | Chat-completions adapter |
| `VB_DEVICE_QUOTA_AUDIO_SECONDS_PER_DAY` | Per-device audio seconds per UTC day; `0` = unlimited |
| `VB_AUDIO_READ_TIMEOUT` | Seconds allowed for the request body to arrive |

Only a pay-as-you-go Bailian key may be used here; Token Plan / Coding Plan keys
are not permitted for application back ends. Use the generic domain
`dashscope.aliyuncs.com` (the workspace domain answers 403 for this account).

## Local smoke test

```bash
VB_GATEWAY_PORT=18099 VB_MODEL_MODE=echo VB_ASR_MODE=stub VB_DEVICE_TOKEN=t0ken \
  python3 voice_gateway.py &
curl -s http://127.0.0.1:18099/healthz
curl -s -X POST http://127.0.0.1:18099/v1/chat -H 'Content-Type: application/json' \
  -H 'Authorization: Bearer t0ken' \
  -d '{"version":1,"type":"chat","device_id":"host","session_id":"s1","seq":1,"text":"hello"}'

python3 - <<'EOF'   # 1 s tone at 16 kHz, encoded exactly like the device will send it
import sys; sys.path.insert(0, "tests"); import test_gateway as t
open("tone.adpcm", "wb").write(t.adpcm_fixture(16000)[1])
EOF
curl -s -X POST http://127.0.0.1:18099/v1/audio -H 'Authorization: Bearer t0ken' \
  -H 'Content-Type: audio/x-ima-adpcm' -H 'X-VB-Version: 1' -H 'X-VB-Device-Id: host-0001' \
  -H 'X-VB-Session-Id: s1' -H 'X-VB-Seq: 1' -H 'X-VB-Codec: ima_adpcm' -H 'X-VB-Profile: standard' \
  -H 'X-VB-Sample-Rate: 16000' -H 'X-VB-Channels: 1' -H 'X-VB-Duration-Ms: 1000' \
  --data-binary @tone.adpcm
```

## Tests

Unit tests use the standard library only (`unittest`), need no network and no key.
CI runs them on Python 3.12 and 3.13 (`.github/workflows/vps-gateway.yml`).

```bash
python -m unittest discover -s products/linux-buddy/vps-gateway/tests -v
```

The deploy kit has its own end-to-end test, run as root in CI (and usable in WSL):
`tests/deploy_sim.sh` simulates GitHub (compare + check runs + releases), a
`systemctl` stand-in that starts the real gateway, and a QEMU stand-in that prints
the firmware self-test log; with `KIT_ARCHIVE=<kit.tar.gz>` it boots the real
emulator and firmware instead. It asserts every state transition (CI pending/failed/
green, gateway vs firmware change, missing release retried, failing firmware or
gateway rolled back and not retried, the timer's copy of deploy.sh following main).

End-to-end against the real Bailian models (free-quota models only). It starts the
gateway on a free port, encodes one utterance as ADPCM and uploads it with both
profiles:

```bash
python -I products/linux-buddy/vps-gateway/probes/bailian_probe.py /path/to/key.txt tts   # sample speech
python -I products/linux-buddy/vps-gateway/probes/gateway_e2e.py /path/to/key.txt
```

The key file lives outside the repository (one line, `sk-ws-...`); both scripts
read it and never print it.

## Continuous deployment on the VPS (pull model)

`deploy/deploy.sh`, started by `voice-buddy-deploy.timer` every two minutes, keeps
the VPS in step with `main` without any GitHub credential:

1. fetch `main`; stop unless the head commit changed;
2. classify the change: **gateway** (runtime files: `voice_gateway.py`,
   `deploy_vps.sh`, the unit, `deploy/`) or **firmware** (`products/xr-buddy/qemu/`);
   documentation, tests and probes change nothing by themselves;
3. wait until every GitHub check run of that commit succeeded (a commit that no
   workflow covers has no check run and is not gated);
4. gateway: run the unit tests on the VPS, install and restart, wait for `/healthz`,
   run `deploy/selfcheck.py` through the public Caddy route;
5. firmware: install the QEMU kit published for that commit as GitHub Release
   `qemu-<sha>` (`deploy/qemu-kit.sh --release`), then boot the firmware under
   `qemu-system-arm -M xr872` against this gateway (`deploy/qemu_check.sh`): the
   device's own self-test posts `/v1/chat`, one IMA ADPCM utterance to `/v1/audio`
   and a rejected codec, all through the gateway's loopback port;
6. the firmware check also runs after a gateway change, so a gateway the device
   cannot talk to is rolled back;
7. roll back to the previous installation or kit on any failure, and do not retry
   that commit. A kit that cannot be downloaded yet stays pending and is retried on
   a later tick without restarting the gateway; the download is resumable
   (`/opt/voice-buddy-qemu.download/*.part`, a slow link assembles a kit over
   several ticks), and the pending kit stays pending when `main` moves on with
   gateway-only changes until its own release is installed.

One-time setup, as root on the VPS, from any checkout of the repository:

```bash
bash products/linux-buddy/vps-gateway/deploy/bootstrap.sh
```

The QEMU kit is not part of the repository. It is built by
`.github/workflows/xr-buddy-qemu.yml` (Linux x86_64 QEMU from
`wirelessfan/qemu-ext`, firmware from the xradio SDK and the xpack GCC 10.3.1
toolchain) and published as Release `qemu-<sha>` on every `main` commit that touches
`products/xr-buddy/qemu/`. Install or replace it by hand with
`bash deploy/qemu-kit.sh <voice-buddy-qemu-kit.tar.gz>` or
`bash deploy/qemu-kit.sh --release qemu-<sha>`; it lands in `/opt/voice-buddy-qemu`
(`bin/qemu-system-arm`, `rom/xr872_rom.bin`, `fw/vb_qemu-gw.axf`, `kit.env`). The
host needs the emulator's shared libraries (Debian/Ubuntu:
`libpixman-1-0 libslirp0`, plus `libglib2.0-0 libncursesw6 zlib1g` which are
normally present). The firmware is built for the gateway's port
(`/etc/voice-buddy/gateway.env` `VB_GATEWAY_PORT`, 18082); `qemu_check.sh` refuses a
kit built for another port.

State and logs live in `/var/lib/voice-buddy-deploy` (`deployed_sha`, `failed_sha`,
`kit_pending_sha`, `unittest.log`, `install.log`, `qemu-kit.log`, `qemu-check.log`);
follow the timer with `journalctl -u voice-buddy-deploy -f`. The timer runs the
installed copy `/opt/voice-buddy-deploy/bin/deploy.sh`, not the file inside the
checkout that the deploy itself rewrites; after a successful deploy that copy is
replaced by the version of the commit just deployed. The VPS follows `main`: a
manual install from another checkout is replaced the next time `main` changes a
runtime file. `/opt/voice-buddy-deploy/bin/deploy.sh --force` redeploys the current
head and reruns the QEMU check with the installed kit.
`tests/deploy_sim.sh` drives the whole state machine on one host against a
stand-in GitHub, systemctl and QEMU (or a real kit with `KIT_ARCHIVE=...`); CI runs
it in the `deploy-kit` job.

## VPS install

`deploy_vps.sh` installs the files for a one-off deployment (`deploy/deploy.sh`
calls it on every update). It creates the unprivileged `voicebuddy` user, installs
the unit and restarts the service. It never writes a model key and never touches an
existing `gateway.env`. Edit `/etc/voice-buddy/gateway.env` on the VPS, keep mode
600, then restart with `systemctl restart voice-buddy-gateway`.

The initial echo + stub mode proves networking without consuming model quota.
Switch to `VB_ASR_MODE=bailian` and `VB_MODEL_MODE=openai_compatible` only after
the API key has been placed on the VPS. The device never receives that key.

## Public reverse-proxy route

Include `caddy-voice-buddy.caddy` inside the existing public `:80` site, then
reload Caddy. The route strips `/voice-buddy` before forwarding, so the gateway
continues to receive `/healthz`, `/v1/chat` and `/v1/audio`.
