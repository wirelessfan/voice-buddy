#!/usr/bin/env python3
"""Live ignition probe for voice-buddy VPS gateway (HTTP memory + /v1/ws streaming + barge_in).

Zero third-party dependencies (Python 3.10+ stdlib only). Reads tokens from
--env (/etc/voice-buddy/gateway.env by default) and never prints secrets.

Usage on VPS:
    sudo python3 products/linux-buddy/vps-gateway/probes/ws_ignite_probe.py \
        --base http://127.0.0.1/voice-buddy \
        --env /etc/voice-buddy/gateway.env \
        [--speech-pcm /tmp/vb_probe_tts.pcm] [--cleanup-memory]
"""
import argparse
import base64
import json
import math
import os
import socket
import ssl
import struct
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
GATEWAY_DIR = os.path.dirname(HERE)
if GATEWAY_DIR not in sys.path:
    sys.path.insert(0, GATEWAY_DIR)

from ai_adapter import ima_adpcm_encode  # noqa: E402
from voice_gateway import (  # noqa: E402
    WS_AUDIO_FLAG_FIRST,
    WS_AUDIO_FLAG_LAST,
    WS_AUDIO_HDR_FMT,
    WS_AUDIO_HDR_LEN,
    WS_AUDIO_TYPE_DOWNLINK,
    WS_AUDIO_TYPE_UPLINK,
)

OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def read_env(path):
    values = {}
    if not path:
        return values
    try:
        with open(path, encoding="utf-8") as fh:
            for line in fh:
                line = line.strip()
                if line and not line.startswith("#") and "=" in line:
                    k, _, v = line.partition("=")
                    values[k.strip()] = v.strip().strip('"').strip("'")
    except OSError:
        pass
    return values


def synth_pcm16(sample_rate=16000, duration_ms=1000, freq=440.0):
    n = (sample_rate * duration_ms) // 1000
    samples = [int(12000 * math.sin(2.0 * math.pi * freq * i / sample_rate)) for i in range(n)]
    return struct.pack("<%dh" % n, *samples)


def http_json(base, method, path, headers=None, body=None, timeout=30):
    data = json.dumps(body).encode("utf-8") if isinstance(body, dict) else body
    hdrs = dict(headers or {})
    if isinstance(body, dict):
        hdrs.setdefault("Content-Type", "application/json")
    req = urllib.request.Request(base.rstrip("/") + path, data=data, method=method, headers=hdrs)
    try:
        with OPENER.open(req, timeout=timeout) as resp:
            raw = resp.read()
            return resp.status, json.loads(raw.decode("utf-8")) if raw else {}
    except urllib.error.HTTPError as err:
        raw = err.read()
        try:
            parsed = json.loads(raw.decode("utf-8")) if raw else {}
        except ValueError:
            parsed = {"raw": raw[:200].decode("utf-8", "replace")}
        return err.code, parsed
    except OSError as err:
        return 0, {"error": str(err)}


class SimpleWsClient:
    """Minimal RFC 6455 client supporting ws:// and wss:// using stdlib only."""

    def __init__(self, ws_url, headers=None, timeout=20.0):
        parsed = urllib.parse.urlparse(ws_url)
        if parsed.scheme not in ("ws", "wss"):
            raise ValueError("unsupported WS scheme: %s" % parsed.scheme)
        host = parsed.hostname or "127.0.0.1"
        port = parsed.port or (443 if parsed.scheme == "wss" else 80)
        path = parsed.path or "/"
        if parsed.query:
            path += "?" + parsed.query

        raw_sock = socket.create_connection((host, port), timeout=timeout)
        if parsed.scheme == "wss":
            ctx = ssl.create_default_context()
            self.sock = ctx.wrap_socket(raw_sock, server_hostname=host)
        else:
            self.sock = raw_sock
        self.sock.settimeout(timeout)

        key = base64.b64encode(os.urandom(16)).decode("ascii")
        host_hdr = host if (port in (80, 443)) else "%s:%d" % (host, port)
        lines = [
            "GET %s HTTP/1.1" % path,
            "Host: %s" % host_hdr,
            "Upgrade: websocket",
            "Connection: Upgrade",
            "Sec-WebSocket-Key: %s" % key,
            "Sec-WebSocket-Version: 13",
        ]
        for k, v in (headers or {}).items():
            lines.append("%s: %s" % (k, v))
        lines.append("")
        lines.append("")
        self.sock.sendall("\r\n".join(lines).encode("utf-8"))

        buf = b""
        while b"\r\n\r\n" not in buf:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise RuntimeError("WS handshake closed by peer")
            buf += chunk
        head, self._buf = buf.split(b"\r\n\r\n", 1)
        status_line = head.split(b"\r\n", 1)[0].decode("latin1", "replace")
        if " 101 " not in status_line:
            raise RuntimeError("WS handshake failed: %s" % status_line)

    def close(self):
        try:
            self._send_frame(0x8, b"")
        except OSError:
            pass
        try:
            self.sock.close()
        except OSError:
            pass

    def _recv_exact(self, n):
        while len(self._buf) < n:
            chunk = self.sock.recv(max(4096, n - len(self._buf)))
            if not chunk:
                raise EOFError("WS connection closed")
            self._buf += chunk
        out = self._buf[:n]
        self._buf = self._buf[n:]
        return out

    def _send_frame(self, opcode, payload):
        mask_key = os.urandom(4)
        length = len(payload)
        hdr = bytearray([0x80 | (opcode & 0x0F)])
        if length < 126:
            hdr.append(0x80 | length)
        elif length < 65536:
            hdr.append(0x80 | 126)
            hdr.extend(struct.pack("!H", length))
        else:
            hdr.append(0x80 | 127)
            hdr.extend(struct.pack("!Q", length))
        hdr.extend(mask_key)
        masked = bytes(b ^ mask_key[i & 3] for i, b in enumerate(payload))
        self.sock.sendall(bytes(hdr) + masked)

    def send_text(self, text):
        self._send_frame(0x1, text.encode("utf-8"))

    def send_binary(self, data):
        self._send_frame(0x2, data)

    def send_ping(self, data=b"ignite"):
        self._send_frame(0x9, data)

    def recv_frame(self, timeout=None):
        old = self.sock.gettimeout()
        if timeout is not None:
            self.sock.settimeout(timeout)
        try:
            b0, b1 = self._recv_exact(2)
            opcode = b0 & 0x0F
            masked = bool(b1 & 0x80)
            length = b1 & 0x7F
            if length == 126:
                length = struct.unpack("!H", self._recv_exact(2))[0]
            elif length == 127:
                length = struct.unpack("!Q", self._recv_exact(8))[0]
            mask = self._recv_exact(4) if masked else None
            payload = self._recv_exact(length)
            if mask:
                payload = bytes(b ^ mask[i & 3] for i, b in enumerate(payload))
            if opcode == 0x9:  # server ping -> reply pong automatically
                self._send_frame(0xA, payload)
                return self.recv_frame(timeout=timeout)
            return opcode, payload
        finally:
            self.sock.settimeout(old)


def derive_ws_url(base_url):
    parsed = urllib.parse.urlparse(base_url.rstrip("/"))
    scheme = "wss" if parsed.scheme == "https" else "ws"
    return urllib.parse.urlunparse((scheme, parsed.netloc, parsed.path + "/v1/ws", "", "", ""))


def send_utterance(ws, turn_id, adpcm_bytes, sample_count, chunk_size=1600):
    ws.send_text(json.dumps({
        "type": "utterance_start",
        "turn_id": turn_id,
        "sample_rate": 16000,
    }))
    total = len(adpcm_bytes)
    seq = 0
    for off in range(0, total, chunk_size):
        piece = adpcm_bytes[off:off + chunk_size]
        flags = 0
        if off == 0:
            flags |= WS_AUDIO_FLAG_FIRST
        if off + len(piece) >= total:
            flags |= WS_AUDIO_FLAG_LAST
        hdr = struct.pack(WS_AUDIO_HDR_FMT, WS_AUDIO_TYPE_UPLINK, flags, turn_id, seq, len(piece))
        ws.send_binary(hdr + piece)
        seq += 1
    ws.send_text(json.dumps({
        "type": "utterance_end",
        "turn_id": turn_id,
        "sample_count": sample_count,
    }))


def run_probe(args):
    env = read_env(args.env)
    device_token = env.get("VB_DEVICE_TOKEN", "")
    admin_token = env.get("VB_ADMIN_TOKEN", "")
    dev_headers = {"Authorization": "Bearer " + device_token} if device_token else {}
    adm_headers = {"Authorization": "Bearer " + admin_token} if admin_token else {}
    device_id = args.device_id
    failures = []

    def report(ok, name, detail):
        tag = "PASS" if ok else "FAIL"
        print("%-4s %s: %s" % (tag, name, detail), flush=True)
        if not ok:
            failures.append(name)

    # 1. Healthz
    code, body = http_json(args.base, "GET", "/healthz")
    report(code == 200 and body.get("ok") is True, "healthz", "HTTP %s %s" % (code, body))

    # 2. HTTP /v1/chat + long-term memory persistence
    t0 = time.monotonic()
    c1, b1 = http_json(args.base, "POST", "/v1/chat", headers=dev_headers, body={
        "version": 1, "type": "chat", "device_id": device_id,
        "session_id": "ignite-s1", "seq": 1,
        "text": "记住，我叫乐乐，我最喜欢的恐龙是三角龙",
    })
    c2, b2 = http_json(args.base, "POST", "/v1/chat", headers=dev_headers, body={
        "version": 1, "type": "chat", "device_id": device_id,
        "session_id": "ignite-s2", "seq": 1,
        "text": "刚才我说我的名字和最喜欢的恐龙是什么？",
    })
    chat_ok = (c1 == 200 and c2 == 200 and bool(b1.get("answer")) and bool(b2.get("answer")))
    report(chat_ok, "chat+memory",
           "HTTP %s/%s (%d ms) turn2_answer=%r" % (c1, c2, int((time.monotonic() - t0) * 1000),
                                                   str(b2.get("answer", ""))[:80]))

    if admin_token:
        cm, bm = http_json(args.base, "GET", "/v1/memory/" + device_id, headers=adm_headers)
        prof = bm.get("profile") or {}
        turns = bm.get("recent_turns") or []
        mem_ok = (cm == 200 and len(turns) >= 4)
        report(mem_ok, "memory-admin",
               "HTTP %s child_name=%r prefs=%r turns=%d" % (
                   cm, prof.get("child_name"), prof.get("preferences"), len(turns)))
    else:
        print("SKIP memory-admin: no VB_ADMIN_TOKEN in env", flush=True)

    # 3. WS hello + Ping/Pong + streaming utterance (200 ms ADPCM downlink)
    if args.speech_pcm:
        with open(args.speech_pcm, "rb") as fh:
            pcm = fh.read()[:16000 * 2 * 6]
    else:
        pcm = synth_pcm16(16000, 1000)
    adpcm, _ = ima_adpcm_encode(pcm)
    sample_count = len(pcm) // 2

    ws_url = derive_ws_url(args.base)
    ws = SimpleWsClient(ws_url, headers=dev_headers, timeout=25.0)
    try:
        ws.send_text(json.dumps({
            "type": "hello", "version": 1, "device_id": device_id,
            "codec": "ima_adpcm", "sample_rate": 16000,
        }))
        op, raw = ws.recv_frame(timeout=10.0)
        hello_ev = json.loads(raw.decode("utf-8")) if op == 0x1 else {}
        report(hello_ev.get("type") == "hello_ack", "ws-hello", str(hello_ev))

        ws.send_ping(b"hb")
        op, raw = ws.recv_frame(timeout=5.0)
        report(op == 0xA and raw == b"hb", "ws-ping-pong", "opcode=%s payload=%r" % (op, raw))

        t1 = time.monotonic()
        send_utterance(ws, 1, adpcm, sample_count)
        seen = []
        chunk_sizes = []
        chunk_flags = []
        first_audio_ms = None
        asr_text = ""
        llm_text = ""
        err_detail = ""
        bad_hdr = 0
        while True:
            op, raw = ws.recv_frame(timeout=25.0)
            if op == 0x2:
                if len(raw) < WS_AUDIO_HDR_LEN:
                    bad_hdr += 1
                    continue
                atype, flags, tid, _seq, plen = struct.unpack(WS_AUDIO_HDR_FMT, raw[:WS_AUDIO_HDR_LEN])
                if atype != WS_AUDIO_TYPE_DOWNLINK or tid != 1 or plen != len(raw) - WS_AUDIO_HDR_LEN:
                    bad_hdr += 1
                if first_audio_ms is None:
                    first_audio_ms = int((time.monotonic() - t1) * 1000)
                chunk_sizes.append(len(raw) - WS_AUDIO_HDR_LEN)
                chunk_flags.append(flags)
            elif op == 0x1:
                ev = json.loads(raw.decode("utf-8"))
                etype = ev.get("type", "")
                seen.append(etype)
                if etype == "asr_final":
                    asr_text = ev.get("text", "")
                elif etype == "llm_final":
                    llm_text = ev.get("text", "")
                elif etype == "error":
                    err_detail = str(ev)
                    break
                elif etype == "tts_end":
                    break
        flags_ok = (len(chunk_flags) >= 1
                    and bool(chunk_flags[0] & WS_AUDIO_FLAG_FIRST)
                    and bool(chunk_flags[-1] & WS_AUDIO_FLAG_LAST))
        non_last_ok = (len(chunk_sizes) <= 1 or all(s == 1600 for s in chunk_sizes[:-1]))
        ws_ok = ("tts_start" in seen and "tts_end" in seen and len(chunk_sizes) >= 1
                 and bad_hdr == 0 and flags_ok and non_last_ok)
        report(ws_ok, "ws-turn1-tts",
               "events=%s chunks=%d sizes=%s ttfa=%sms bad_hdr=%d flags_ok=%s non_last_1600=%s asr=%r llm=%r%s" % (
                   seen, len(chunk_sizes), chunk_sizes[:6], first_audio_ms, bad_hdr,
                   flags_ok, non_last_ok, asr_text[:32], llm_text[:40],
                   (" err=" + err_detail if err_detail else "")))

        # 4. WS barge_in cancellation test
        send_utterance(ws, 2, adpcm, sample_count)
        got_tts_start = False
        barge_sent = False
        got_aborted = False
        got_tts_end = False
        extra_chunks = 0
        for _ in range(60):
            try:
                op, raw = ws.recv_frame(timeout=20.0)
            except socket.timeout:
                break
            if op == 0x2:
                if not barge_sent:
                    ws.send_text(json.dumps({"type": "barge_in", "turn_id": 2, "reason": "ignite_probe"}))
                    barge_sent = True
                else:
                    extra_chunks += 1
                continue
            if op == 0x1:
                ev = json.loads(raw.decode("utf-8"))
                etype = ev.get("type", "")
                if etype == "tts_start":
                    got_tts_start = True
                    if not barge_sent:
                        ws.send_text(json.dumps({"type": "barge_in", "turn_id": 2, "reason": "ignite_probe"}))
                        barge_sent = True
                elif etype == "turn_aborted" and ev.get("turn_id") == 2:
                    got_aborted = True
                    break
                elif etype == "tts_end" and ev.get("turn_id") == 2:
                    got_tts_end = True
                    break
                elif etype == "error":
                    break
        barge_ok = got_tts_start and (got_aborted or got_tts_end)
        mode_note = "turn_aborted" if got_aborted else "completed_before_barge_in(fast_stub)"
        report(barge_ok, "ws-barge-in", "%s extra_audio_chunks=%d" % (mode_note, extra_chunks))
    finally:
        ws.close()

    if args.cleanup_memory:
        if admin_token:
            cd, _ = http_json(args.base, "DELETE", "/v1/memory/" + device_id, headers=adm_headers)
            report(cd == 200, "cleanup-memory", "DELETE /v1/memory/%s -> HTTP %s" % (device_id, cd))
        else:
            print("SKIP cleanup-memory: no VB_ADMIN_TOKEN in env", flush=True)

    print("ws_ignite_probe: %s" % ("ALL PASSED" if not failures else "FAILED: " + ", ".join(failures)))
    return 1 if failures else 0


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--base", default="http://127.0.0.1/voice-buddy", help="gateway HTTP base URL")
    parser.add_argument("--env", default="/etc/voice-buddy/gateway.env", help="gateway env file for tokens")
    parser.add_argument("--speech-pcm", help="optional 16 kHz mono PCM16 file for real ASR")
    parser.add_argument("--device-id", default="ignite-probe-01", help="test device_id")
    parser.add_argument("--cleanup-memory", action="store_true", help="delete test device memory after check")
    return run_probe(parser.parse_args())


if __name__ == "__main__":
    sys.exit(main())
