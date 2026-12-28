#!/usr/bin/env python3
"""Post-deploy smoke test of the gateway through its public route.

Run on the VPS from the repository checkout after deploy.sh switched the service
(it also works against a local gateway):

    python3 products/linux-buddy/vps-gateway/deploy/selfcheck.py [--base URL] [--env FILE]

Checks: /healthz; /v1/chat (chat_result with the seq echoed); /v1/audio with a
generated ADPCM utterance (deterministic only while VB_ASR_MODE is stub; for a real
ASR provider pass --speech-pcm with 16 kHz mono PCM16 speech); and the contract
negatives (bad codec -> 400, negative seq -> 400, wrong token -> 401 when a token is
configured). Keys are read from the gateway environment file and never printed.
Exit status is 0 only when no check failed.
"""
import argparse
import json
import os
import sys
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "tests"))
import test_gateway as fixtures  # noqa: E402  (ADPCM fixture encoder; also imports voice_gateway)

OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))   # the route is local: ignore http_proxy
WRONG_TOKEN = "selfcheck-wrong-token"


def read_env(path):
    """KEY=VALUE lines of a systemd EnvironmentFile; comments and blanks are skipped."""
    values = {}
    try:
        handle = open(path, encoding="utf-8")
    except OSError:
        return values
    with handle:
        for line in handle:
            line = line.strip()
            if line and not line.startswith("#") and "=" in line:
                name, _, value = line.partition("=")
                values[name.strip()] = value.strip().strip('"').strip("'")
    return values


def call(base, method, path, headers=None, body=None):
    """-> (status, raw body); status 0 means the route could not be reached."""
    request = urllib.request.Request(base + path, data=body, method=method, headers=headers or {})
    try:
        with OPENER.open(request, timeout=60) as response:
            return response.status, response.read()
    except urllib.error.HTTPError as error:
        return error.code, error.read()
    except OSError as error:
        return 0, str(error).encode("utf-8")


def encode_adpcm(pcm):
    if fixtures.audioop:
        return fixtures.audioop.lin2adpcm(pcm, 2, None)[0]
    return fixtures.ima_adpcm_encode_reference(pcm)


class Checks:
    def __init__(self):
        self.results = []

    def record(self, name, ok, detail):
        self.results.append((name, bool(ok), detail))

    def skip(self, name, detail):
        self.results.append((name, None, detail))

    def expect(self, name, response, status, **fields):
        code, raw = response
        try:
            body = json.loads(raw.decode("utf-8")) if code else {}
        except ValueError:
            body = {}
        problems = []
        if code != status:
            problems.append("HTTP %s (want %s)" % (code or "unreachable", status))
        problems += ["%s=%r (want %r)" % (key, body.get(key), value)
                     for key, value in fields.items() if body.get(key) != value]
        self.record(name, not problems, "ok" if not problems else
                    "; ".join(problems) + " | " + raw[:160].decode("utf-8", "replace"))

    def report(self):
        for name, ok, detail in self.results:
            print("%-4s %s: %s" % ("PASS" if ok else "SKIP" if ok is None else "FAIL", name, detail))
        failed = [name for name, ok, _ in self.results if ok is False]
        skipped = [name for name, ok, _ in self.results if ok is None]
        print("selfcheck: %d passed, %d failed, %d skipped" % (len(self.results) - len(failed) - len(skipped),
                                                                 len(failed), len(skipped)))
        return 1 if failed else 0


def chat_body(seq):
    return json.dumps({"version": 1, "type": "chat", "device_id": "selfcheck", "session_id": "selfcheck-1",
                       "seq": seq, "text": "hello"}).encode("utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--base", default="http://127.0.0.1/voice-buddy", help="public route base URL")
    parser.add_argument("--env", default="/etc/voice-buddy/gateway.env",
                        help="gateway EnvironmentFile (device token, ASR mode); use /dev/null for an anonymous gateway")
    parser.add_argument("--speech-pcm", help="16 kHz mono PCM16 speech, for a check with a real ASR provider")
    parser.add_argument("--stub", action="store_true",
                        help="skip checks that call a real upstream LLM/ASR provider")
    args = parser.parse_args()
    config = read_env(args.env)
    token = config.get("VB_DEVICE_TOKEN", "")
    json_type = {"Content-Type": "application/json"}
    checks = Checks()

    code, raw = call(args.base, "GET", "/healthz")
    try:
        body = json.loads(raw.decode("utf-8"))
    except ValueError:
        body = {}
    checks.record("healthz", code == 200 and body.get("ok") is True, "HTTP %s %s" % (code or "unreachable", body))

    headers = dict(json_type, **({"Authorization": "Bearer " + token} if token else {}))
    if args.stub:
        checks.skip("chat", "--stub: skipped real upstream /v1/chat call")
    else:
        checks.expect("chat", call(args.base, "POST", "/v1/chat", headers, chat_body(1)), 200,
                      type="chat_result", session_id="selfcheck-1", seq=1)
    checks.expect("chat rejects seq -1", call(args.base, "POST", "/v1/chat", headers, chat_body(-1)), 400,
                  error="bad_request")

    mode = (config.get("VB_ASR_MODE") or "stub").lower()
    if args.stub:
        pcm = None
    elif mode == "stub":
        pcm = fixtures.synth_pcm(16000, 1000)
    elif args.speech_pcm:
        with open(args.speech_pcm, "rb") as handle:
            pcm = handle.read()[:16000 * 2 * 8]   # the contract caps an utterance at 8 s
    else:
        pcm = None
    if args.stub:
        checks.skip("audio", "--stub: skipped real upstream /v1/audio call")
    elif pcm is None:
        checks.skip("audio", "VB_ASR_MODE=%s needs --speech-pcm with real speech" % mode)
    else:
        duration_ms = len(pcm) * 1000 // 32000
        audio = fixtures.audio_headers("standard", duration_ms, token or None)
        code, raw = call(args.base, "POST", "/v1/audio", audio, encode_adpcm(pcm))
        try:
            body = json.loads(raw.decode("utf-8")) if code else {}
        except ValueError:
            body = {}
        ok = (code == 200 and body.get("type") == "voice_result" and body.get("seq") == 7
              and body.get("transcript") and body.get("answer"))
        checks.record("audio (%s)" % mode, ok, "HTTP %s %s" % (code or "unreachable",
                                                               json.dumps(body, ensure_ascii=False)[:160]))
    audio_neg = fixtures.audio_headers("standard", 1000, token or None)
    checks.expect("audio rejects wrong codec",
                  call(args.base, "POST", "/v1/audio", dict(audio_neg, **{"X-VB-Codec": "pcm"}), b"\x00" * 100),
                  400, error="bad_audio_request")
    checks.expect("audio rejects rate mismatch",
                  call(args.base, "POST", "/v1/audio", dict(audio_neg, **{"X-VB-Sample-Rate": "8000"}), b"\x00" * 100),
                  400, error="bad_audio_request")

    if token:
        checks.expect("wrong token -> 401",
                      call(args.base, "POST", "/v1/chat", dict(json_type, Authorization="Bearer " + WRONG_TOKEN),
                           chat_body(1)), 401, error="unauthorized")
    else:
        checks.skip("wrong token -> 401", "no VB_DEVICE_TOKEN configured (anonymous gateway)")
    return checks.report()


if __name__ == "__main__":
    sys.exit(main())
