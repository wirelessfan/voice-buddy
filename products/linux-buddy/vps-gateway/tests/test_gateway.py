#!/usr/bin/env python3
"""Host tests for the VPS gateway (P0).

Covers /healthz, /v1/chat, /v1/audio (contract validation, error mapping, quota,
logging), the IMA ADPCM decoder, the WebSocket codec and the Bailian ASR adapter
against scripted events. Standard library only: no network, no keys.

Run from the repository root:
    python -m unittest discover -s products/linux-buddy/vps-gateway/tests -v
"""
import contextlib
import http.client
import json
import logging
import math
import os
import random
import socket
import struct
import sys
import threading
import time
import unittest
import warnings

try:
    with warnings.catch_warnings():   # removed in Python 3.13; only used to cross-check the decoder and build fixtures
        warnings.simplefilter("ignore", DeprecationWarning)
        import audioop
except ImportError:  # pragma: no cover
    audioop = None

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import voice_gateway as gw  # noqa: E402

TOKEN = "unit-device-token"
ADMIN = "unit-admin-token"
STUB_TEXT = "今天的天气怎么样"


@contextlib.contextmanager
def env(**values):
    """Temporarily set environment variables (None removes them)."""
    saved = {name: os.environ.get(name) for name in values}
    for name, value in values.items():
        if value is None:
            os.environ.pop(name, None)
        else:
            os.environ[name] = value
    try:
        yield
    finally:
        for name, value in saved.items():
            if value is None:
                os.environ.pop(name, None)
            else:
                os.environ[name] = value


class Server:
    """Gateway on an ephemeral loopback port, serving in a daemon thread."""

    def __init__(self):
        self.httpd = gw.ThreadingHTTPServer(("127.0.0.1", 0), gw.Handler)
        self.httpd.daemon_threads = True
        self.port = self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def stop(self):
        self.httpd.shutdown()
        self.httpd.server_close()


def call(port, method, path, headers=None, body=None):
    """One HTTP/1.0 request; returns (status, headers, parsed JSON or raw bytes)."""
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    conn.request(method, path, body=body, headers=headers or {})
    resp = conn.getresponse()
    data = resp.read()
    conn.close()
    try:
        return resp.status, dict(resp.getheaders()), json.loads(data.decode("utf-8"))
    except ValueError:
        return resp.status, dict(resp.getheaders()), data


def synth_pcm(rate, ms=1000, seed=7):
    """Deterministic speech-like PCM16: three tones under a slow envelope plus noise."""
    rnd = random.Random(seed)
    out = bytearray()
    for i in range(rate * ms // 1000):
        t = i / rate
        v = 6000 * (0.6 * math.sin(2 * math.pi * 220 * t) + 0.3 * math.sin(2 * math.pi * 450 * t)
                    + 0.2 * math.sin(2 * math.pi * 900 * t)) * (0.5 + 0.5 * math.sin(2 * math.pi * 3 * t))
        out += struct.pack("<h", max(-32768, min(32767, int(v + rnd.uniform(-200, 200)))))
    return bytes(out)


def adpcm_fixture(rate, ms=1000):
    """(pcm16, ima_adpcm) for `ms` milliseconds at `rate`; audioop when present, else the reference encoder."""
    pcm = synth_pcm(rate, ms)
    encoded = audioop.lin2adpcm(pcm, 2, None)[0] if audioop else ima_adpcm_encode_reference(pcm)
    return pcm, encoded


# Classic IMA ADPCM tables (89 step sizes; index delta per 3-bit magnitude).
_STEPS = (7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
          50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253,
          279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166,
          1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
          4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289,
          16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767)
_INDEX = (-1, -1, -1, -1, 2, 4, 6, 8)


def ima_adpcm_encode_reference(pcm16):
    """Fixture encoder written from the Intel IMA ADPCMEncoder reference, high nibble first.

    Used instead of audioop where the standard library no longer has it; the test
    below proves both produce the same bytes.
    """
    codes, predictor, index = [], 0, 0
    for (sample,) in struct.iter_unpack("<h", pcm16):
        step = _STEPS[index]
        diff = sample - predictor
        sign = 8 if diff < 0 else 0
        diff = -diff if sign else diff
        delta, vpdiff = 0, step >> 3
        if diff >= step:
            delta, diff, vpdiff = delta | 4, diff - step, vpdiff + step
        step >>= 1
        if diff >= step:
            delta, diff, vpdiff = delta | 2, diff - step, vpdiff + step
        step >>= 1
        if diff >= step:
            delta, vpdiff = delta | 1, vpdiff + step
        predictor = max(-32768, min(32767, predictor - vpdiff if sign else predictor + vpdiff))
        index = max(0, min(88, index + _INDEX[delta]))
        codes.append(sign | delta)
    if len(codes) % 2:
        codes.append(0)
    return bytes(codes[i] << 4 | codes[i + 1] for i in range(0, len(codes), 2))


def audio_headers(profile="standard", duration_ms=1000, auth=TOKEN, **overrides):
    rate = 16000 if profile == "standard" else 8000
    headers = {
        "Content-Type": "audio/x-ima-adpcm", "X-VB-Version": "1", "X-VB-Device-Id": "xr872-0001",
        "X-VB-Session-Id": "session-001", "X-VB-Seq": "7", "X-VB-Codec": "ima_adpcm", "X-VB-Profile": profile,
        "X-VB-Sample-Rate": str(rate), "X-VB-Channels": "1", "X-VB-Duration-Ms": str(duration_ms),
    }
    if auth:
        headers["Authorization"] = "Bearer " + auth
    headers.update(overrides)
    return headers


needs_audioop = unittest.skipIf(audioop is None, "audioop is unavailable on this Python")

class GatewayTestCase(unittest.TestCase):
    server = None

    @classmethod
    def setUpClass(cls):
        cls.server = Server()

    @classmethod
    def tearDownClass(cls):
        cls.server.stop()

    def base(self, **extra):
        """Known gateway configuration; the handler reads the environment per request."""
        values = {
            "VB_DEVICE_TOKEN": TOKEN, "VB_MODEL_MODE": "echo", "VB_ASR_MODE": "stub", "VB_ADMIN_TOKEN": ADMIN,
            "VB_REQUIRE_DEVICE_TOKEN": None, "VB_DEVICE_QUOTA_AUDIO_SECONDS_PER_DAY": None, "VB_ASR_STUB_FAIL": None,
            "VB_ASR_STUB_EMPTY": None, "VB_ASR_STUB_DELAY": None, "VB_ASR_STUB_TEXT": None, "VB_ASR_TIMEOUT": None,
            "VB_AUDIO_READ_TIMEOUT": None, "VB_MODEL_API_KEY": None, "VB_MODEL_NAME": None,
        }
        values.update(extra)
        return env(**values)

    def audio(self, body, profile="standard", duration_ms=1000, auth=TOKEN, **overrides):
        return call(self.server.port, "POST", "/v1/audio",
                    audio_headers(profile, duration_ms, auth, **overrides), body)

    # ---- liveness / text path ---------------------------------------------------------------
    def test_healthz(self):
        status, _, body = call(self.server.port, "GET", "/healthz")
        self.assertEqual((status, body["ok"], body["service"]), (200, True, "voice-buddy-gateway"))

    def test_chat_ok_and_seq_echo(self):
        payload = {"version": 1, "type": "chat", "device_id": "host", "session_id": "s1", "seq": 7, "text": "你好"}
        with self.base():
            status, _, body = call(self.server.port, "POST", "/v1/chat", {"Content-Type": "application/json",
                                                                          "Authorization": "Bearer " + TOKEN},
                                   json.dumps(payload).encode("utf-8"))
        self.assertEqual(status, 200)
        self.assertEqual((body["type"], body["session_id"], body["seq"]), ("chat_result", "s1", 7))
        self.assertTrue(body["answer"])

    def test_chat_rejects_negative_seq(self):
        """G3: the P0 protocol requires seq to be a non-negative integer."""
        for seq in (-1, True, "3", None):
            payload = {"version": 1, "type": "chat", "device_id": "host", "session_id": "s1", "seq": seq, "text": "你好"}
            with self.base():
                status, _, body = call(self.server.port, "POST", "/v1/chat", {"Content-Type": "application/json",
                                                                              "Authorization": "Bearer " + TOKEN},
                                       json.dumps(payload).encode("utf-8"))
            self.assertEqual((status, body["error"]), (400, "bad_request"), "seq=%r" % (seq,))

    def test_chat_rejects_bad_envelope(self):
        good = {"version": 1, "type": "chat", "device_id": "host", "session_id": "s1", "seq": 1, "text": "你好"}
        for change in ({"version": 2}, {"type": "voice"}, {"text": "   "}, {"session_id": 5}, {"text": "字" * 70}):
            payload = dict(good, **change)
            with self.base():
                status, _, body = call(self.server.port, "POST", "/v1/chat", {"Content-Type": "application/json",
                                                                              "Authorization": "Bearer " + TOKEN},
                                       json.dumps(payload).encode("utf-8"))
            self.assertEqual((status, body["error"]), (400, "bad_request"), change)

    def test_chat_requires_token(self):
        payload = json.dumps({"version": 1, "type": "chat", "device_id": "host", "session_id": "s1",
                              "seq": 1, "text": "hi"}).encode()
        with self.base():
            for headers in ({"Content-Type": "application/json"},
                            {"Content-Type": "application/json", "Authorization": "Bearer wrong"}):
                status, _, body = call(self.server.port, "POST", "/v1/chat", headers, payload)
                self.assertEqual((status, body["error"]), (401, "unauthorized"))

    # ---- audio path ---------------------------------------------------------------------------
    def test_audio_standard_profile(self):
        _, adpcm = adpcm_fixture(16000)
        with self.base():
            status, _, body = self.audio(adpcm)
        self.assertEqual(status, 200)
        self.assertEqual(body, {"version": 1, "type": "voice_result", "session_id": "session-001", "seq": 7,
                                "transcript": STUB_TEXT, "answer": "我收到啦。"})

    def test_audio_low_cost_profile(self):
        _, adpcm = adpcm_fixture(8000)
        with self.base(VB_ASR_STUB_TEXT="打开小灯"):
            status, _, body = self.audio(adpcm, profile="low_cost")
        self.assertEqual(status, 200)
        self.assertEqual((body["transcript"], body["seq"]), ("打开小灯", 7))

    def test_audio_requires_token(self):
        with self.base():
            for auth in (None, "wrong"):
                status, _, body = self.audio(b"\x00" * 8000, auth=auth)
                self.assertEqual((status, body["error"]), (401, "unauthorized"))

    def test_audio_anonymous_only_when_allowed(self):
        """G5: without a configured token the gateway is anonymous unless the contract flag is set."""
        _, adpcm = adpcm_fixture(16000)
        with self.base(VB_DEVICE_TOKEN=None, VB_REQUIRE_DEVICE_TOKEN=None):
            status, _, _ = self.audio(adpcm, auth=None)
        self.assertEqual(status, 200)
        with self.base(VB_DEVICE_TOKEN=None, VB_REQUIRE_DEVICE_TOKEN="1"):
            status, _, body = self.audio(adpcm, auth=None)
        self.assertEqual((status, body["error"]), (401, "unauthorized"))

    def test_audio_header_validation(self):
        _, adpcm = adpcm_fixture(16000)
        cases = [("X-VB-Version", "2"), ("X-VB-Codec", "pcm"), ("X-VB-Profile", "premium"),
                 ("X-VB-Sample-Rate", "8000"), ("X-VB-Channels", "2"), ("X-VB-Device-Id", "bad id!"),
                 ("X-VB-Session-Id", ""), ("X-VB-Seq", "-1"), ("X-VB-Seq", "x"), ("X-VB-Seq", ""),
                 ("X-VB-Duration-Ms", "abc"), ("X-VB-Duration-Ms", "0"), ("X-VB-Duration-Ms", "-5")]
        with self.base():
            for name, value in cases:
                status, _, body = self.audio(adpcm, **{name: value})
                self.assertEqual((status, body["error"]), (400, "bad_audio_request"), "%s=%s" % (name, value))

    def test_audio_too_large(self):
        _, adpcm = adpcm_fixture(16000, ms=500)
        with self.base():
            status, _, body = self.audio(adpcm, duration_ms=9000)
            self.assertEqual((status, body["error"]), (413, "audio_too_large"))
            # A declared length beyond the profile cap is answered before any body arrives.
            conn = http.client.HTTPConnection("127.0.0.1", self.server.port, timeout=10)
            conn.putrequest("POST", "/v1/audio")
            for name, value in audio_headers(duration_ms=1000).items():
                conn.putheader(name, value)
            conn.putheader("Content-Length", "90000")
            conn.endheaders()
            resp = conn.getresponse()
            body = json.loads(resp.read().decode("utf-8"))
            conn.close()
            self.assertEqual((resp.status, body["error"]), (413, "audio_too_large"))

    def test_audio_rejects_chunked_and_missing_length(self):
        headers = audio_headers()
        with self.base():
            conn = http.client.HTTPConnection("127.0.0.1", self.server.port, timeout=10)
            conn.putrequest("POST", "/v1/audio")
            for name, value in headers.items():
                conn.putheader(name, value)
            conn.putheader("Transfer-Encoding", "chunked")
            conn.endheaders()
            conn.send(b"10\r\n" + b"\x00" * 16 + b"\r\n0\r\n\r\n")
            resp = conn.getresponse()
            body = json.loads(resp.read().decode("utf-8"))
            conn.close()
            self.assertEqual((resp.status, body["error"]), (400, "bad_audio_request"))
            conn = http.client.HTTPConnection("127.0.0.1", self.server.port, timeout=10)
            conn.putrequest("POST", "/v1/audio")
            for name, value in headers.items():
                conn.putheader(name, value)
            conn.endheaders()
            resp = conn.getresponse()
            body = json.loads(resp.read().decode("utf-8"))
            conn.close()
            self.assertEqual((resp.status, body["error"]), (400, "bad_audio_request"))

    def test_audio_duration_mismatch_and_truncation(self):
        _, adpcm = adpcm_fixture(16000)
        with self.base():
            status, _, body = self.audio(adpcm, duration_ms=500)
            self.assertEqual((status, body["error"]), (400, "bad_audio_request"))
            # Headers promise 8000 bytes but only half arrive, then the client closes: truncated.
            sock = raw_audio_request(self.server.port, adpcm, sent_bytes=len(adpcm) // 2)
            sock.shutdown(socket.SHUT_WR)
            data = recv_all(sock)
            sock.close()
            self.assertIn(b" 400 ", data.split(b"\r\n", 1)[0])

    def test_audio_body_timeout(self):
        """Headers claim 8000 bytes, half arrive, the rest never does -> 408."""
        _, adpcm = adpcm_fixture(16000)
        with self.base(VB_AUDIO_READ_TIMEOUT="0.5"):
            sock = raw_audio_request(self.server.port, adpcm, sent_bytes=len(adpcm) // 2)
            data = recv_all(sock)
            sock.close()
        head, _, body = data.partition(b"\r\n\r\n")
        self.assertIn(b" 408 ", head.split(b"\r\n", 1)[0])
        self.assertEqual(json.loads(body.decode("utf-8")), {"error": "audio_timeout", "detail": "request body was not received in time"})

    def test_audio_asr_failures(self):
        _, adpcm = adpcm_fixture(16000)
        with self.base(VB_ASR_STUB_FAIL="1"):
            status, _, body = self.audio(adpcm)
            self.assertEqual((status, body["error"]), (502, "asr_unavailable"))
        with self.base(VB_ASR_STUB_EMPTY="1"):
            status, _, body = self.audio(adpcm)
            self.assertEqual((status, body["error"]), (502, "asr_unavailable"))
            self.assertTrue(body["detail"].startswith("asr_empty"))
        with self.base(VB_ASR_STUB_DELAY="1.0", VB_ASR_TIMEOUT="0.2"):
            status, _, body = self.audio(adpcm)
            self.assertEqual((status, body["error"]), (408, "audio_timeout"))
        with self.base(VB_ASR_MODE="unknown"):
            status, _, body = self.audio(adpcm)
            self.assertEqual((status, body["error"]), (502, "asr_unavailable"))

    def test_audio_model_unavailable(self):
        _, adpcm = adpcm_fixture(16000)
        with self.base(VB_MODEL_MODE="openai_compatible"):
            status, _, body = self.audio(adpcm)
            self.assertEqual((status, body["error"]), (502, "model_unavailable"))

    def test_audio_quota_exceeded(self):
        _, adpcm = adpcm_fixture(16000)
        with self.base(VB_DEVICE_QUOTA_AUDIO_SECONDS_PER_DAY="1.5"):
            first, _, _ = self.audio(adpcm)
            second, _, body = self.audio(adpcm)
        self.assertEqual(first, 200)
        self.assertEqual((second, body["error"]), (429, "quota_exceeded"))

    def test_sequential_requests_keep_session_and_seq(self):
        """Acceptance item 6: 30 sequential requests keep session_id and echo an increasing seq."""
        _, adpcm = adpcm_fixture(16000)
        with self.base():
            for seq in range(1, 31):
                status, _, body = self.audio(adpcm, **{"X-VB-Seq": str(seq)})
                self.assertEqual(status, 200)
                self.assertEqual((body["session_id"], body["seq"]), ("session-001", seq))

    def test_logs_have_no_token_or_audio(self):
        """Acceptance item 7: logs carry identifiers and timings only."""
        records = []

        class Capture(logging.Handler):
            def emit(self, record):
                records.append(record.getMessage())

        capture = Capture()
        gw.LOG.addHandler(capture)
        previous = gw.LOG.level
        gw.LOG.setLevel(logging.INFO)
        try:
            _, adpcm = adpcm_fixture(16000)
            with self.base(VB_MODEL_API_KEY="unit-model-key"):
                self.audio(adpcm)
                self.audio(adpcm, **{"X-VB-Codec": "pcm"})
                # the gateway logs a request after answering it, so the server thread
                # can still be about to write when the client is done: wait for the line
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline and not any("status=400 error=bad_audio_request" in r for r in records):
                    time.sleep(0.01)
        finally:
            gw.LOG.removeHandler(capture)
            gw.LOG.setLevel(previous)
        text = "\n".join(records)
        self.assertNotIn(TOKEN, text)
        self.assertNotIn("unit-model-key", text)
        self.assertNotIn(adpcm[:12].hex(), text)
        self.assertNotIn(adpcm[:12].hex().upper(), text)
        self.assertIn("audio device=xr872-0001 session=session-001 seq=7 profile=standard duration_ms=1000", text)
        self.assertIn("status=200", text)
        self.assertIn("status=400 error=bad_audio_request", text)

    def test_metrics_requires_admin_token(self):
        payload = json.dumps({"version": 1, "type": "chat", "device_id": "host", "session_id": "s1",
                              "seq": 1, "text": "hi"}).encode()
        with self.base():
            call(self.server.port, "POST", "/v1/chat", {"Content-Type": "application/json",
                                                        "Authorization": "Bearer " + TOKEN}, payload)
            hidden, _, _ = call(self.server.port, "GET", "/metrics")
            shown, _, raw = call(self.server.port, "GET", "/metrics", {"Authorization": "Bearer " + ADMIN})
        text = raw.decode("utf-8")
        self.assertEqual(hidden, 404)
        self.assertEqual(shown, 200)
        self.assertIn('vb_requests_total{path="/v1/chat",status="200"}', text)


class CodecTestCase(unittest.TestCase):
    def test_ima_adpcm_hand_vectors(self):
        """Worked by hand from the Intel reference, e.g. code 5 at step 7 -> +8, index +4 -> step 11 -> +14."""
        for data, samples in ((b"\x55", (8, 22)), (b"\x15", (1, 9)), (b"\xDD", (-8, -22)),
                              (b"\x55\x55\x55", (8, 22, 44, 74, 120, 188)), (b"\x7F\x77", (11, -19, 44, 180))):
            self.assertEqual(struct.unpack("<%dh" % len(samples), gw.ima_adpcm_decode(data)[0]), samples, data.hex())
        if audioop:   # the standard library agrees with the hand computation
            self.assertEqual(audioop.adpcm2lin(b"\x7F\x77", 2, None)[0], struct.pack("<4h", 11, -19, 44, 180))
        self.assertEqual(gw.ima_adpcm_decode(b""), (b"", (0, 0)))

    @needs_audioop
    def test_ima_adpcm_decoder_matches_audioop(self):
        for rate, seed in ((16000, 7), (8000, 11)):
            pcm = synth_pcm(rate, 500, seed)
            encoded, _ = audioop.lin2adpcm(pcm, 2, None)
            expected, _ = audioop.adpcm2lin(encoded, 2, None)
            self.assertEqual(len(encoded), len(pcm) // 4)
            self.assertEqual(gw.ima_adpcm_decode(encoded)[0], expected)
        ramp = b"".join(struct.pack("<h", v) for v in range(-32768, 32768, 7))
        encoded, _ = audioop.lin2adpcm(ramp, 2, None)
        expected, _ = audioop.adpcm2lin(encoded, 2, None)
        self.assertEqual(gw.ima_adpcm_decode(encoded)[0], expected)

    @needs_audioop
    def test_reference_encoder_matches_audioop(self):
        for rate, seed in ((16000, 3), (8000, 9)):
            pcm = synth_pcm(rate, 300, seed)
            self.assertEqual(ima_adpcm_encode_reference(pcm), audioop.lin2adpcm(pcm, 2, None)[0])

    def test_ima_adpcm_round_trip_with_reference_encoder(self):
        pcm = synth_pcm(16000, 400)
        decoded = gw.ima_adpcm_decode(ima_adpcm_encode_reference(pcm))[0]
        # Lossy, but the decoder must track the encoder closely enough for speech.
        error = sum(abs(a - b) for a, b in zip(struct.unpack("<%dh" % (len(pcm) // 2), decoded),
                                               struct.unpack("<%dh" % (len(pcm) // 2), pcm))) / (len(pcm) // 2)
        self.assertLess(error, 400)

    def test_ima_adpcm_state_continues_across_chunks(self):
        pcm = synth_pcm(16000, 600)
        encoded = ima_adpcm_encode_reference(pcm)
        whole = gw.ima_adpcm_decode(encoded)[0]
        cut = len(encoded) // 2
        first, state = gw.ima_adpcm_decode(encoded[:cut])
        second, _ = gw.ima_adpcm_decode(encoded[cut:], state)
        self.assertEqual(first + second, whole)

    def test_ws_accept_key(self):
        self.assertEqual(gw.WsClient.accept_key("dGhlIHNhbXBsZSBub25jZQ=="), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=")

    def test_ws_frame_roundtrip_all_lengths(self):
        for size in (0, 5, 125, 126, 65535, 65536):
            data = os.urandom(size)
            frame = gw.WsClient.encode_frame(0x2, data)
            self.assertEqual((frame[0], frame[1] & 0x80), (0x82, 0x80), size)   # FIN + binary, masked
            fin, opcode, payload = gw.WsClient.read_frame(reader(frame))
            self.assertEqual((fin, opcode, payload), (True, 0x2, data), size)

    def test_ws_client_mask_follows_rfc6455(self):
        """Byte i must be XORed with mask[i % 4]. A symmetric encode/decode bug hid behind the
        round trip above and made DashScope reject every JSON frame (1009 json_parse_error)."""
        mask = b"\x01\x02\x03\x04"
        for size in range(0, 10):
            data = bytes(range(256 - size, 256))
            self.assertEqual(gw.WsClient._xor_mask(data, mask), bytes(b ^ mask[i % 4] for i, b in enumerate(data)), size)
        data = b'{"header":{"action":"run-task"}}'   # 30 bytes: not a multiple of 4, like real JSON frames
        frame = gw.WsClient.encode_frame(0x1, data)
        mask, masked = frame[2:6], frame[6:]
        self.assertEqual(bytes(b ^ mask[i % 4] for i, b in enumerate(masked)), data)
        self.assertEqual(len(frame), 2 + 4 + len(data))

    def test_ws_reads_unmasked_server_frames(self):
        self.assertEqual(gw.WsClient.read_frame(reader(bytes([0x81, 0x03]) + b"abc")), (True, 0x1, b"abc"))
        self.assertEqual(gw.WsClient.read_frame(reader(bytes([0x89, 0x04]) + b"ping")), (True, 0x9, b"ping"))
        extended = bytes([0x82, 126]) + struct.pack(">H", 300) + b"\x55" * 300
        self.assertEqual(len(gw.WsClient.read_frame(reader(extended))[2]), 300)
        with self.assertRaises(gw.WsError):
            gw.WsClient.read_frame(reader(bytes([0x82, 127]) + struct.pack(">Q", gw.WsClient.MAX_FRAME + 1)))

    def test_ws_recv_message_handles_ping_and_fragments(self):
        stream = (bytes([0x89, 0x04]) + b"ping"            # ping -> must be answered
                  + bytes([0x01, 0x02]) + b"ab"            # text, FIN=0
                  + bytes([0x80, 0x01]) + b"c")           # continuation, FIN=1
        ws = gw.WsClient("ws://example.invalid/")
        ws.sock = FakeSocket(stream)
        self.assertEqual(ws.recv_message(), "abc")
        self.assertEqual(len(ws.sock.sent), 1)
        self.assertEqual((ws.sock.sent[0][0] & 0x0F, ws.sock.sent[0][1] & 0x80), (0xA, 0x80))
        pong = gw.WsClient.read_frame(reader(ws.sock.sent[0]))
        self.assertEqual(pong[2], b"ping")

    def test_ws_rejects_bad_handshake(self):
        ws = gw.WsClient("ws://example.invalid/")
        self.assertIsNone(ws.sock)
        self.assertEqual(ws.path, "/")
        with self.assertRaises(gw.WsError):
            gw.WsClient("http://example.invalid/")

    def test_bearer_matches(self):
        self.assertTrue(gw.bearer_matches("Bearer t", "t"))
        self.assertFalse(gw.bearer_matches("Bearer x", "t"))
        self.assertFalse(gw.bearer_matches("Bearer ", ""))
        self.assertFalse(gw.bearer_matches("", ""))


class FakeSocket:
    def __init__(self, data):
        self.buffer = bytes(data)
        self.sent = []

    def recv(self, count):
        out, self.buffer = self.buffer[:count], self.buffer[count:]
        return out

    def sendall(self, data):
        self.sent.append(data)


def reader(data):
    """read_exact(n) over a fixed byte buffer: returns exactly n bytes per call, like a socket."""
    buffer = bytes(data)
    offset = 0

    def read(count):
        nonlocal offset
        out = buffer[offset:offset + count]
        offset += count
        return out

    return read


def recv_all(sock):
    """Read until the peer closes (the gateway answers HTTP/1.0 and closes)."""
    data = b""
    while True:
        chunk = sock.recv(4096)
        if not chunk:
            return data
        data += chunk


def raw_audio_request(port, adpcm, declared_bytes=None, sent_bytes=None):
    """Send /v1/audio headers by hand with an explicit Content-Length; returns the raw response."""
    sock = socket.create_connection(("127.0.0.1", port), timeout=10)
    lines = ["POST /v1/audio HTTP/1.0"]
    lines += ["%s: %s" % (name, value) for name, value in audio_headers().items()]
    lines.append("Content-Length: %d" % (declared_bytes or len(adpcm)))
    sock.sendall(("\r\n".join(lines) + "\r\n\r\n").encode("ascii") + adpcm[:sent_bytes or len(adpcm)])
    return sock


def event(name, output=None, **header_extra):
    return {"header": dict({"task_id": "t1", "event": name}, **header_extra),
            "payload": {"output": output} if output is not None else {}}


class ScriptedWebSocket:
    """Stands in for WsClient inside asr_bailian: records what is sent, replays events."""
    events = []
    instances = []

    def __init__(self, url, headers=None, timeout=0.0):
        self.url, self.headers, self.sent = url, headers, []
        ScriptedWebSocket.instances.append(self)

    def connect(self):
        pass

    def send_text(self, text):
        self.sent.append(("text", json.loads(text)))

    def send_binary(self, data):
        self.sent.append(("bin", len(data)))

    def recv_message(self):
        return json.dumps(ScriptedWebSocket.events.pop(0))

    def close(self):
        pass


class AsrAdapterTestCase(unittest.TestCase):
    pcm = synth_pcm(16000, 500)   # 16000 bytes, 500 ms

    def run_adapter(self, events, **values):
        ScriptedWebSocket.events = list(events)
        ScriptedWebSocket.instances = []
        original = gw.WsClient
        gw.WsClient = ScriptedWebSocket
        try:
            with env(VB_ASR_API_KEY="unit-asr-key", VB_ASR_MODE="bailian", **values):
                return gw.transcribe(self.pcm, 16000, 1, {})
        finally:
            gw.WsClient = original

    def test_bailian_adapter_collects_final_sentences(self):
        partial = event("result-generated", {"sentence": {"sentence_id": 1, "text": "你好", "sentence_end": False},
                                             "request_id": "req-1"})
        final = event("result-generated", {"sentence": {"sentence_id": 1, "text": "你好呀", "sentence_end": True}})
        transcript, request_id, duration_ms = self.run_adapter(
            [event("task-started"), partial, final, event("task-finished")])
        self.assertEqual((transcript, request_id, duration_ms), ("你好呀", "req-1", 500))
        ws = ScriptedWebSocket.instances[0]
        self.assertEqual(ws.url, gw.WS_URL_DEFAULT)
        self.assertEqual(ws.headers["Authorization"], "Bearer unit-asr-key")
        run = ws.sent[0][1]
        self.assertEqual((run["header"]["action"], run["payload"]["model"]), ("run-task", "qwen-audio-3.1-asr-flash-message"))
        self.assertEqual(run["payload"]["parameters"], {"format": "pcm", "sample_rate": 16000, "channels": 1})
        self.assertEqual([size for kind, size in ws.sent if kind == "bin"], [3200] * 5)   # 100 ms frames
        self.assertEqual(ws.sent[-1][1]["header"]["action"], "finish-task")

    def test_bailian_adapter_maps_failures(self):
        failed = event("task-failed", error_code="InvalidParameter", error_message="bad format")
        with self.assertRaises(gw.AsrError) as caught:
            self.run_adapter([failed])
        self.assertIn("InvalidParameter", str(caught.exception))
        empty = event("result-generated", {"sentence": {"sentence_id": 1, "text": "", "sentence_end": True}})
        with self.assertRaises(gw.AsrEmpty):
            self.run_adapter([event("task-started"), empty, event("task-finished")])

    def test_bailian_adapter_requires_key(self):
        with env(VB_ASR_MODE="bailian", VB_ASR_API_KEY=None, VB_MODEL_API_KEY=None):
            with self.assertRaises(gw.AsrError):
                gw.transcribe(self.pcm, 16000, 1, {})

    def test_transcribe_rejects_unknown_mode(self):
        with env(VB_ASR_MODE="nope"):
            with self.assertRaises(gw.AsrError):
                gw.transcribe(self.pcm, 16000, 1, {})

    def test_stub_reports_duration(self):
        with env(VB_ASR_MODE="stub", VB_ASR_STUB_TEXT=None, VB_ASR_STUB_FAIL=None, VB_ASR_STUB_EMPTY=None,
                VB_ASR_STUB_DELAY=None):
            transcript, _, duration_ms = gw.transcribe(self.pcm, 8000, 1, {})
        self.assertEqual((transcript, duration_ms), (STUB_TEXT, 1000))




class WsGatewayTestCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = gw.ThreadingHTTPServer(("127.0.0.1", 0), gw.Handler)
        cls.port = cls.server.server_address[1]
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()

    def test_ws_requires_device_token_when_configured(self):
        with env(VB_DEVICE_TOKEN="ws-secret"):
            ws = gw.WsClient("ws://127.0.0.1:%d/v1/ws" % self.port, timeout=5.0)
            with self.assertRaises(gw.WsError) as caught:
                ws.connect()
            self.assertIn("401", str(caught.exception))

    def test_ws_chunk_upload_and_downlink_tts(self):
        with env(VB_DEVICE_TOKEN="ws-secret", VB_ASR_MODE="stub", VB_MODEL_MODE="echo"):
            ws = gw.WsClient(
                "ws://127.0.0.1:%d/v1/ws" % self.port,
                headers={"Authorization": "Bearer ws-secret"},
                timeout=5.0,
            )
            ws.connect()
            try:
                ws.send_text(json.dumps({
                    "type": "hello", "version": 1, "device_id": "xr-ws-1",
                    "session_id": "s-ws-1", "codec": "ima_adpcm", "sample_rate": 16000,
                }))
                ack = json.loads(ws.recv_message())
                self.assertEqual(ack["type"], "hello_ack")
                self.assertEqual(ack["session_id"], "s-ws-1")

                ws.send_text(json.dumps({
                    "type": "utterance_start", "turn_id": 1,
                    "codec": "ima_adpcm", "sample_rate": 16000,
                }))
                adpcm = ima_adpcm_encode_reference(synth_pcm(16000, 600))
                chunk_size = len(adpcm) // 3
                for seq in range(3):
                    part = adpcm[seq * chunk_size:(seq + 1) * chunk_size if seq < 2 else len(adpcm)]
                    flags = (gw.WS_AUDIO_FLAG_FIRST if seq == 0 else 0) | (gw.WS_AUDIO_FLAG_LAST if seq == 2 else 0)
                    hdr = struct.pack(gw.WS_AUDIO_HDR_FMT, gw.WS_AUDIO_TYPE_UPLINK, flags, 1, seq, len(part))
                    ws.send_binary(hdr + part)

                ws.send_text(json.dumps({
                    "type": "utterance_end", "turn_id": 1,
                    "sample_count": 9600, "duration_ms": 600,
                }))

                asr = json.loads(ws.recv_message())
                llm = json.loads(ws.recv_message())
                tts_start = json.loads(ws.recv_message())
                tts_bin = ws.recv_message()
                tts_end = json.loads(ws.recv_message())

                self.assertEqual((asr["type"], asr["turn_id"]), ("asr_final", 1))
                self.assertTrue(len(asr["text"]) > 0)
                self.assertEqual((llm["type"], llm["turn_id"]), ("llm_final", 1))
                self.assertEqual((tts_start["type"], tts_start["turn_id"]), ("tts_start", 1))
                self.assertIsInstance(tts_bin, bytes)
                ft, fl, tid, sq, plen = struct.unpack(gw.WS_AUDIO_HDR_FMT, tts_bin[:gw.WS_AUDIO_HDR_LEN])
                self.assertEqual((ft, tid, sq, plen), (gw.WS_AUDIO_TYPE_DOWNLINK, 1, 0, len(tts_bin) - 8))
                self.assertEqual((tts_end["type"], tts_end["turn_id"]), ("tts_end", 1))
            finally:
                ws.close()

    def test_ws_barge_in_aborts_turn_and_allows_next_turn(self):
        with env(VB_DEVICE_TOKEN="", VB_REQUIRE_DEVICE_TOKEN="0", VB_ASR_MODE="stub", VB_MODEL_MODE="echo"):
            ws = gw.WsClient("ws://127.0.0.1:%d/v1/ws" % self.port, timeout=5.0)
            ws.connect()
            try:
                ws.send_text(json.dumps({
                    "type": "hello", "version": 1, "device_id": "xr-ws-2",
                    "session_id": "s-ws-2", "codec": "ima_adpcm", "sample_rate": 16000,
                }))
                self.assertEqual(json.loads(ws.recv_message())["type"], "hello_ack")

                # Start turn 1, send one chunk, then barge-in before utterance_end
                ws.send_text(json.dumps({"type": "utterance_start", "turn_id": 1, "sample_rate": 16000}))
                part = b"\x11" * 160
                ws.send_binary(struct.pack(gw.WS_AUDIO_HDR_FMT, gw.WS_AUDIO_TYPE_UPLINK, 1, 1, 0, len(part)) + part)
                ws.send_text(json.dumps({"type": "barge_in", "turn_id": 1, "reason": "button"}))
                aborted = json.loads(ws.recv_message())
                self.assertEqual((aborted["type"], aborted["turn_id"]), ("turn_aborted", 1))

                # Immediately start turn 2 and complete cleanly
                ws.send_text(json.dumps({"type": "utterance_start", "turn_id": 2, "sample_rate": 16000}))
                adpcm = ima_adpcm_encode_reference(synth_pcm(16000, 200))
                ws.send_binary(struct.pack(gw.WS_AUDIO_HDR_FMT, gw.WS_AUDIO_TYPE_UPLINK, 3, 2, 0, len(adpcm)) + adpcm)
                ws.send_text(json.dumps({"type": "utterance_end", "turn_id": 2, "sample_count": 3200, "duration_ms": 200}))
                self.assertEqual((json.loads(ws.recv_message())["type"], ), ("asr_final",))
                self.assertEqual((json.loads(ws.recv_message())["type"], ), ("llm_final",))
                self.assertEqual((json.loads(ws.recv_message())["type"], ), ("tts_start",))
                self.assertIsInstance(ws.recv_message(), bytes)
                self.assertEqual((json.loads(ws.recv_message())["type"], ), ("tts_end",))
            finally:
                ws.close()


if __name__ == "__main__":
    unittest.main()
