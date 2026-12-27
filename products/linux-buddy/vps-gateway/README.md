# voice-buddy VPS gateway

This is the first deployable server slice for the P0 text path.

```text
XR872/QEMU completed ASR text
  -> VPS public URL http://<vps-public-host>/voice-buddy/v1/chat
  -> model adapter (echo for smoke test, then Alibaba Bailian)
  -> chat_result {session_id, seq, answer}
```

音频优先版本使用同一公网入口

```text
XR872 wake-word + VAD + IMA ADPCM
  -> /voice-buddy/v1/audio
  -> remote ASR adapter
  -> model adapter
  -> voice_result {session_id, seq, transcript, answer}
```

The P0 gateway is a standalone public URL routed by the VPS web proxy to the
loopback service port. It does not require a WireGuard tunnel, NAT traversal
service, or a private `10.0.x.x` address. The device only stores the public URL.
Deploy the same route on TLS port 443 before production use.

The current implementation and public regression cover `/healthz` and `/v1/chat`.
`/v1/audio` is the next implementation slice. Its contract is documented in
`docs/voice-buddy-p0-audio-protocol.md`.
The implementation handoff and acceptance checklist are in
`docs/vps-audio-asr-requirements.md`.
The P1+ target architecture (WebSocket streaming, TTS, agent, memory, model
routing), aligned with this P0 contract, is in
`docs/voice-buddy-cloud-gateway-design.md`.

The ASR provider is intentionally configurable. Use the commented `VB_ASR_*`
settings in `gateway.env.example` as the deployment placeholder, and keep the
provider key on the VPS with file mode 600.

## Local smoke test

```bash
VB_GATEWAY_HOST=127.0.0.1 VB_MODEL_MODE=echo python3 voice_gateway.py
curl http://127.0.0.1:18082/healthz
curl -X POST http://127.0.0.1:18082/v1/chat -H 'Content-Type: application/json' \
  -d '{"version":1,"type":"chat","device_id":"host","session_id":"s1","seq":1,"text":"你好"}'
```

## VPS install

The repeatable installer is `deploy_vps.sh`. It creates the unprivileged
`voicebuddy` user, installs the unit and starts the service. It never writes a
model key. Edit `/etc/voice-buddy/gateway.env` on the VPS, keep mode 600, then
restart with `systemctl restart voice-buddy-gateway`.

The initial echo mode proves networking without consuming model quota. Switch
to the configured Bailian-compatible endpoint only after the API key has been
placed on the VPS. The device never receives that key.

## Public reverse-proxy route

Include `caddy-voice-buddy.caddy` inside the existing public `:80` site, then
reload Caddy. The route strips `/voice-buddy` before forwarding, so the gateway
continues to receive `/healthz` and `/v1/chat`.
