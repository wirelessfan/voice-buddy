#!/usr/bin/env python3
"""End-to-end check of the P0 gateway against the real Bailian models.

Starts voice_gateway.py on a free loopback port with VB_ASR_MODE=bailian and
VB_MODEL_MODE=openai_compatible, sends one speech utterance through both audio
profiles as IMA ADPCM (exactly what the device will upload), and prints the
transcript, the answer and the gateway's own timing line for each request.
Two rejected requests (missing token, wrong codec) show the contract is enforced.

Usage:
    python -I gateway_e2e.py <key-file> [speech.pcm] [pcm-sample-rate]

<speech.pcm> is mono PCM16 little endian. Default: the 16 kHz sample written by
`bailian_probe.py tts` (text: "你好呀，我是你的小伙伴。今天想聊点什么？").
The key is read from the first line of <key-file> (keep it outside the repo) and
is handed to the child process through its environment only; it is never printed.
Only free-quota models are called (docs/voice-buddy-cloud-gateway-design.md §2.1).
"""
import http.client
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "tests"))
import test_gateway as fixtures  # noqa: E402  (also imports voice_gateway)

GATEWAY = os.path.join(os.path.dirname(HERE), "voice_gateway.py")
TOKEN = "e2e-device-token"
MASK = re.compile(r"sk-[A-Za-z0-9._-]{6,}")
PROFILES = {"standard": 16000, "low_cost": 8000}


def resample(pcm, src, dst):
    if src == dst:
        return pcm
    if fixtures.audioop:
        return fixtures.audioop.ratecv(pcm, 2, 1, src, dst, None)[0]
    samples = struct.unpack("<%dh" % (len(pcm) // 2), pcm)
    out = []
    for i in range(len(samples) * dst // src):
        pos = i * src / dst
        lo = int(pos)
        hi = min(lo + 1, len(samples) - 1)
        out.append(int(samples[lo] + (samples[hi] - samples[lo]) * (pos - lo)))
    return struct.pack("<%dh" % len(out), *out)


def encode_adpcm(pcm):
    if fixtures.audioop:
        return fixtures.audioop.lin2adpcm(pcm, 2, None)[0]
    return fixtures.ima_adpcm_encode_reference(pcm)


def request(port, method, path, headers, body=None):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=60)
    conn.request(method, path, body=body, headers=headers)
    resp = conn.getresponse()
    data = resp.read()
    conn.close()
    try:
        return resp.status, json.loads(data.decode("utf-8"))
    except ValueError:
        return resp.status, data.decode("utf-8", "replace")


def audio_headers(profile, duration_ms, **overrides):
    headers = {
        "Content-Type": "audio/x-ima-adpcm", "Authorization": "Bearer " + TOKEN, "X-VB-Version": "1",
        "X-VB-Device-Id": "e2e-device-0001", "X-VB-Session-Id": "e2e-session-0001", "X-VB-Seq": "1",
        "X-VB-Codec": "ima_adpcm", "X-VB-Profile": profile, "X-VB-Sample-Rate": str(PROFILES[profile]),
        "X-VB-Channels": "1", "X-VB-Duration-Ms": str(duration_ms),
    }
    headers.update(overrides)
    return headers


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    key = open(sys.argv[1], encoding="utf-8").read().strip().splitlines()[0].strip()
    pcm_path = sys.argv[2] if len(sys.argv) > 2 else os.path.join(tempfile.gettempdir(), "vb_probe_tts.pcm")
    src_rate = int(sys.argv[3]) if len(sys.argv) > 3 else 16000
    with open(pcm_path, "rb") as handle:
        source = handle.read()

    child_env = dict(os.environ)
    child_env.update({
        "VB_GATEWAY_HOST": "127.0.0.1", "VB_LOG_LEVEL": "INFO",
        "VB_DEVICE_TOKEN": TOKEN, "VB_REQUIRE_DEVICE_TOKEN": "1",
        "VB_ASR_MODE": "bailian", "VB_ASR_API_KEY": key, "VB_ASR_MESSAGE_MODEL": "qwen-audio-3.1-asr-flash-message",
        "VB_MODEL_MODE": "openai_compatible", "VB_MODEL_API_KEY": key, "VB_MODEL_NAME": "qwen3.8-flash",
        "PYTHONIOENCODING": "utf-8",
    })
    # The gateway only accepts a real port; pick a free one first so the child does not race for it.
    import socket
    probe = socket.socket()
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]
    probe.close()
    child_env["VB_GATEWAY_PORT"] = str(port)
    child = subprocess.Popen([sys.executable, "-I", GATEWAY], env=child_env, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
    try:
        for _ in range(100):
            try:
                if request(port, "GET", "/healthz", {})[0] == 200:
                    break
            except OSError:
                time.sleep(0.1)
        else:
            sys.exit("gateway did not become healthy")

        for seq, (profile, rate) in enumerate(PROFILES.items(), start=1):
            pcm = resample(source, src_rate, rate)
            duration_ms = len(pcm) * 1000 // (rate * 2)
            if duration_ms > 8000:
                pcm = pcm[:rate * 2 * 8]
                duration_ms = 8000
            body = encode_adpcm(pcm)
            print("[%s] pcm=%d bytes adpcm=%d bytes duration_ms=%d" % (profile, len(pcm), len(body), duration_ms))
            started = time.time()
            status, result = request(port, "POST", "/v1/audio", audio_headers(profile, duration_ms, **{"X-VB-Seq": str(seq)}), body)
            print("  HTTP %d in %.0f ms: %s" % (status, (time.time() - started) * 1000, json.dumps(result, ensure_ascii=False)))

        pcm = resample(source, src_rate, 16000)
        body = encode_adpcm(pcm)
        duration_ms = len(pcm) * 1000 // (16000 * 2)
        headers = audio_headers("standard", duration_ms, **{"X-VB-Seq": "3"})
        del headers["Authorization"]
        status, result = request(port, "POST", "/v1/audio", headers, body)
        print("[no token]    HTTP %d: %s" % (status, json.dumps(result, ensure_ascii=False)))
        status, result = request(port, "POST", "/v1/audio", audio_headers("standard", duration_ms, **{"X-VB-Codec": "pcm"}), body)
        print("[bad codec]   HTTP %d: %s" % (status, json.dumps(result, ensure_ascii=False)))
    finally:
        child.terminate()
        output = child.communicate()[0] or ""
    print("--- gateway log ---")
    for line in output.splitlines():
        if "audio device=" in line or "listening on" in line or "WARNING" in line or "Error" in line:
            print(MASK.sub("sk-****", line))


if __name__ == "__main__":
    main()
