#!/usr/bin/env python3
"""Unit and end-to-end tests for voice-buddy gateway v2:
- IMA-ADPCM encoder & streaming chunker
- SQLite long-term memory + admin API
- Streaming SSE LLM + CosyVoice WebSocket TTS + real mid-turn barge-in cancellation
- Kids voice mailbox guardrails + WeCom adapter + live WS mail_notify & mail_play
"""
import hashlib
import json
import math
import os
import re
import struct
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.parse
import urllib.request
import warnings
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

try:
    with warnings.catch_warnings():  # removed in Python 3.13
        warnings.simplefilter("ignore", DeprecationWarning)
        import audioop
except ImportError:  # pragma: no cover
    audioop = None

GATEWAY_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if GATEWAY_DIR not in sys.path:
    sys.path.insert(0, GATEWAY_DIR)

import voice_gateway as vg
from ai_adapter import (
    BailianTtsAdapter,
    OpenAICompatibleAdapter,
    TurnCanceled,
    ima_adpcm_encode,
    pcm16_to_adpcm_chunks,
)
from mailbox import MailboxError, MailboxStore
from memory_store import MemoryStore
from wechat_wecom_adapter import WeComAdapter


def _sine_pcm16(sample_rate=16000, duration_ms=1000, freq=440.0):
    n = (sample_rate * duration_ms) // 1000
    samples = [int(12000 * math.sin(2.0 * math.pi * freq * i / sample_rate)) for i in range(n)]
    return struct.pack("<%dh" % n, *samples)


def _http_req(port, method, path, body=None, headers=None):
    url = "http://127.0.0.1:%d%s" % (port, path)
    data = body.encode("utf-8") if isinstance(body, str) else body
    req = urllib.request.Request(url, data=data, method=method, headers=headers or {})
    try:
        with urllib.request.urlopen(req, timeout=5) as resp:
            return resp.status, resp.read(), resp.headers
    except urllib.error.HTTPError as err:
        return err.code, err.read(), err.headers


class AdpcmEncoderTestCase(unittest.TestCase):
    def test_encoder_matches_audioop_and_decodes_cleanly(self):
        pcm = _sine_pcm16(16000, 400)
        encoded, state = ima_adpcm_encode(pcm)
        if audioop is not None:
            expected, _ = audioop.lin2adpcm(pcm, 2, None)
            self.assertEqual(encoded, expected)
        decoded, _ = vg.ima_adpcm_decode(encoded)
        self.assertEqual(len(decoded), len(pcm))
        self.assertNotEqual(state, (0, 0))

    def test_200ms_downlink_chunk_fits_device_tts_queue(self):
        pcm = _sine_pcm16(16000, 400)
        chunks = list(pcm16_to_adpcm_chunks([pcm], 16000, chunk_ms=200))
        self.assertEqual(len(chunks), 2)
        self.assertEqual(len(chunks[0]), 1600)
        self.assertEqual(len(chunks[1]), 1600)
        voice_app_h = os.path.join(
            os.path.dirname(os.path.dirname(os.path.dirname(GATEWAY_DIR))),
            "products", "xr-buddy", "app", "voice_app.h",
        )
        if os.path.exists(voice_app_h):
            with open(voice_app_h, "r", encoding="utf-8") as fh:
                hdr_src = fh.read()
            m = re.search(r"VB_VOICE_TTS_QUEUE_SAMPLES\s+\(VB_VOICE_TTS_FRAME_MAX\s*\*\s*(\d+)u?\)", hdr_src)
            self.assertIsNotNone(m)
            self.assertGreaterEqual(int(m.group(1)), 20)

    def test_streaming_chunker_honors_cancel(self):
        pcm = _sine_pcm16(16000, 1000)
        cancel = threading.Event()
        chunks = []
        with self.assertRaises(TurnCanceled):
            for idx, chunk in enumerate(pcm16_to_adpcm_chunks([pcm], 16000, chunk_ms=200, cancel_event=cancel)):
                chunks.append(chunk)
                if idx == 1:
                    cancel.set()
        self.assertEqual(len(chunks), 2)


class MemoryStoreTestCase(unittest.TestCase):
    def test_profile_extraction_history_and_trimming(self):
        mem = MemoryStore(":memory:")
        try:
            mem.record_turn("dev-kid-1", "s1", "你好，我叫小明，我喜欢恐龙和画画", "你好小明！恐龙很酷哦。", max_turns=2)
            prof = mem.get_profile("dev-kid-1")
            self.assertEqual(prof["child_name"], "小明")
            self.assertIn("恐龙和画画", prof["preferences"])

            mem.record_turn("dev-kid-1", "s1", "霸王龙吃什么？", "霸王龙是肉食恐龙。", max_turns=2)
            mem.record_turn("dev-kid-1", "s2", "三角龙呢？", "三角龙吃植物。", max_turns=2)

            turns = mem.recent_turns("dev-kid-1", limit_pairs=10)
            self.assertEqual(len(turns), 4)
            prof2 = mem.get_profile("dev-kid-1")
            self.assertIn("我叫小明", prof2["summary"])

            msgs = mem.build_context_messages("dev-kid-1", "明天讲个故事", "基础提示词", history_limit=2)
            self.assertEqual(msgs[0]["role"], "system")
            self.assertIn("小明", msgs[0]["content"])
            self.assertEqual(msgs[-1], {"role": "user", "content": "明天讲个故事"})
        finally:
            mem.close()


class MailboxTestCase(unittest.TestCase):
    def test_guardrails_whitelist_and_expiry_cleanup(self):
        with tempfile.TemporaryDirectory() as tmp:
            db = os.path.join(tmp, "mail.db")
            audio_dir = os.path.join(tmp, "audio")
            mbox = MailboxStore(db, audio_dir=audio_dir, min_duration_ms=800, max_duration_ms=60000,
                                ttl_days=1, rate_limit_per_min=2)
            try:
                mbox.bind_family_member("kid-1", "mom", role="parent", display_name="妈妈", wecom_userid="mom_wx")
                self.assertEqual(mbox.resolve_target_wecom_users("kid-1", "mom"), ["mom_wx"])
                self.assertIsNotNone(mbox.resolve_device_for_wecom_user("mom_wx"))
                self.assertIsNone(mbox.resolve_device_for_wecom_user("stranger_wx"))

                with self.assertRaises(MailboxError) as ctx:
                    mbox.save_outgoing_mail("kid-1", "mom", b"\x00" * 100, 16000, 200, 500)
                self.assertEqual(ctx.exception.code, "mail_too_short")

                with self.assertRaises(MailboxError) as ctx:
                    mbox.save_outgoing_mail("kid-1", "mom", b"\x00" * 100, 16000, 200, 61000)
                self.assertEqual(ctx.exception.code, "mail_too_long")

                m1 = mbox.save_outgoing_mail("kid-1", "mom", b"\x11" * 800, 16000, 1600, 1000, "妈妈我画完画了")
                mbox.save_outgoing_mail("kid-1", "mom", b"\x22" * 800, 16000, 1600, 1000, "晚上带草莓吗")
                with self.assertRaises(MailboxError) as ctx:
                    mbox.save_outgoing_mail("kid-1", "mom", b"\x33" * 800, 16000, 1600, 1000, "第三条")
                self.assertEqual(ctx.exception.code, "mail_rate_limited")

                audio = mbox.read_audio(m1["msg_id"])
                self.assertEqual(audio["adpcm"], b"\x11" * 800)
                removed = mbox.cleanup_expired(now=int(time.time()) + 2 * 86400)
                self.assertEqual(removed, 2)
                self.assertEqual(os.listdir(audio_dir), [])
            finally:
                mbox.close()


class StreamingAdaptersTestCase(unittest.TestCase):
    def test_sse_llm_and_cancel(self):
        class SseHandler(BaseHTTPRequestHandler):
            def do_POST(self):
                length = int(self.headers.get("Content-Length", "0"))
                _ = self.rfile.read(length)
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.end_headers()
                try:
                    for tok in ("你好", "小明，", "今天真棒！"):
                        line = "data: " + json.dumps({"choices": [{"delta": {"content": tok}}]}) + "\n\n"
                        self.wfile.write(line.encode("utf-8"))
                        self.wfile.flush()
                        time.sleep(0.02)
                    self.wfile.write(b"data: [DONE]\n\n")
                    self.wfile.flush()
                except (BrokenPipeError, ConnectionResetError, OSError):
                    pass

            def log_message(self, *args):
                pass

        srv = ThreadingHTTPServer(("127.0.0.1", 0), SseHandler)
        th = threading.Thread(target=srv.serve_forever, daemon=True)
        th.start()
        try:
            url = "http://127.0.0.1:%d/v1/chat/completions" % srv.server_address[1]
            adapter = OpenAICompatibleAdapter(url=url, api_key="test-key", model="qwen3.8-flash", stream=True)
            parts = list(adapter.stream_reply([{"role": "user", "content": "hi"}]))
            self.assertEqual("".join(parts), "你好小明，今天真棒！")

            cancel = threading.Event()
            got = []
            with self.assertRaises(TurnCanceled):
                for tok in adapter.stream_reply([{"role": "user", "content": "hi"}], cancel_event=cancel):
                    got.append(tok)
                    cancel.set()
            self.assertEqual(len(got), 1)
        finally:
            srv.shutdown()
            srv.server_close()

    def test_bailian_tts_ws_adapter(self):
        class FakeCosyHandler(BaseHTTPRequestHandler):
            def do_GET(self):
                key = self.headers["Sec-WebSocket-Key"]
                accept = vg.WsClient.accept_key(key)
                self.connection.sendall((
                    "HTTP/1.1 101 Switching Protocols\r\n"
                    "Upgrade: websocket\r\n"
                    "Connection: Upgrade\r\n"
                    "Sec-WebSocket-Accept: %s\r\n\r\n" % accept
                ).encode("ascii"))
                self.close_connection = True
                sock = self.connection

                def read_exact(n):
                    buf = b""
                    while len(buf) < n:
                        c = sock.recv(n - len(buf))
                        if not c:
                            raise EOFError()
                        buf += c
                    return buf

                _, _, payload = vg.WsClient.read_frame(read_exact)
                ev = json.loads(payload.decode("utf-8"))
                task_id = ev["header"]["task_id"]
                sock.sendall(vg.ws_encode_server_frame(0x1, json.dumps(
                    {"header": {"event": "task-started", "task_id": task_id}}
                ).encode("utf-8")))
                vg.WsClient.read_frame(read_exact)
                vg.WsClient.read_frame(read_exact)
                sock.sendall(vg.ws_encode_server_frame(0x2, b"\x01\x00" * 320))
                sock.sendall(vg.ws_encode_server_frame(0x2, b"\x02\x00" * 320))
                sock.sendall(vg.ws_encode_server_frame(0x1, json.dumps(
                    {"header": {"event": "task-finished", "task_id": task_id}}
                ).encode("utf-8")))

            def log_message(self, *args):
                pass

        srv = ThreadingHTTPServer(("127.0.0.1", 0), FakeCosyHandler)
        th = threading.Thread(target=srv.serve_forever, daemon=True)
        th.start()
        try:
            url = "ws://127.0.0.1:%d/api-ws/v1/inference" % srv.server_address[1]
            tts = BailianTtsAdapter(vg.WsClient, api_key="k", ws_url=url, timeout=5.0)
            pcm_chunks = list(tts.synthesize_pcm16_stream("你好", 16000))
            self.assertEqual(len(pcm_chunks), 2)
            self.assertEqual(len(b"".join(pcm_chunks)), 1280)
        finally:
            srv.shutdown()
            srv.server_close()


class GatewayV2EndToEndTestCase(unittest.TestCase):
    def setUp(self):
        self._orig_env = dict(os.environ)
        self._tmp = tempfile.TemporaryDirectory()
        os.environ["VB_DEVICE_TOKEN"] = "dev-tok"
        os.environ["VB_REQUIRE_DEVICE_TOKEN"] = "1"
        os.environ["VB_ADMIN_TOKEN"] = "adm-tok"
        os.environ["VB_MODEL_MODE"] = "echo"
        os.environ["VB_ASR_MODE"] = "stub"
        os.environ["VB_TTS_MODE"] = "stub"
        os.environ["VB_MEMORY_DB_PATH"] = os.path.join(self._tmp.name, "memory.db")
        os.environ["VB_MAILBOX_DB_PATH"] = os.path.join(self._tmp.name, "mailbox.db")
        os.environ["VB_MAILBOX_AUDIO_DIR"] = os.path.join(self._tmp.name, "mail_audio")
        os.environ["VB_WECOM_CALLBACK_TOKEN"] = "wecom-cb-tok"
        vg.reset_runtime_stores()
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), vg.Handler)
        self.port = self.server.server_address[1]
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        vg.reset_runtime_stores()
        os.environ.clear()
        os.environ.update(self._orig_env)
        self._tmp.cleanup()

    def _ws_connect(self, device_id="kid-box-1"):
        ws = vg.WsClient(
            "ws://127.0.0.1:%d/v1/ws" % self.port,
            headers={"Authorization": "Bearer dev-tok"},
            timeout=5.0,
        )
        ws.connect()
        ws.send_text(json.dumps({
            "type": "hello",
            "version": 1,
            "device_id": device_id,
            "session_id": "s-1",
            "sample_rate": 16000,
        }))
        ack = json.loads(ws.recv_message())
        self.assertEqual(ack["type"], "hello_ack")
        return ws

    def test_mid_tts_barge_in_cancels_stream_and_allows_next_turn(self):
        os.environ["VB_TTS_STUB_CHUNKS"] = "20"
        os.environ["VB_TTS_STUB_CHUNK_DELAY_MS"] = "40"
        os.environ["VB_TTS_STUB_SAMPLES"] = "3200"
        ws = self._ws_connect("kid-barge")
        try:
            ws.send_text(json.dumps({"type": "utterance_start", "turn_id": 1, "sample_rate": 16000}))
            hdr = struct.pack(vg.WS_AUDIO_HDR_FMT, vg.WS_AUDIO_TYPE_UPLINK,
                              vg.WS_AUDIO_FLAG_FIRST | vg.WS_AUDIO_FLAG_LAST, 1, 0, 160)
            ws.send_binary(hdr + b"\x00" * 160)
            ws.send_text(json.dumps({"type": "utterance_end", "turn_id": 1, "sample_count": 320}))

            seen_types = []
            while True:
                msg = ws.recv_message()
                if isinstance(msg, bytes):
                    seen_types.append("audio")
                    break
                ev = json.loads(msg)
                seen_types.append(ev["type"])
            self.assertIn("tts_start", seen_types)

            ws.send_text(json.dumps({"type": "barge_in", "turn_id": 1, "reason": "button"}))

            got_aborted = False
            extra_audio = 0
            for _ in range(10):
                msg = ws.recv_message()
                if isinstance(msg, bytes):
                    extra_audio += 1
                    continue
                ev = json.loads(msg)
                if ev.get("type") == "turn_aborted" and ev.get("turn_id") == 1:
                    got_aborted = True
                    break
                self.assertNotEqual(ev.get("type"), "tts_end")
            self.assertTrue(got_aborted)
            self.assertLess(extra_audio, 5)

            os.environ["VB_TTS_STUB_CHUNKS"] = "1"
            os.environ["VB_TTS_STUB_CHUNK_DELAY_MS"] = "0"
            ws.send_text(json.dumps({"type": "utterance_start", "turn_id": 2, "sample_rate": 16000}))
            hdr2 = struct.pack(vg.WS_AUDIO_HDR_FMT, vg.WS_AUDIO_TYPE_UPLINK,
                               vg.WS_AUDIO_FLAG_FIRST | vg.WS_AUDIO_FLAG_LAST, 2, 0, 160)
            ws.send_binary(hdr2 + b"\x00" * 160)
            ws.send_text(json.dumps({"type": "utterance_end", "turn_id": 2, "sample_count": 320}))

            turn2_events = []
            while True:
                msg = ws.recv_message()
                if isinstance(msg, bytes):
                    continue
                ev = json.loads(msg)
                if ev.get("turn_id") == 2:
                    turn2_events.append(ev["type"])
                    if ev["type"] == "tts_end":
                        break
            self.assertEqual(turn2_events, ["asr_final", "llm_final", "tts_start", "tts_end"])
        finally:
            ws.close()

    def test_memory_http_admin_and_chat_persistence(self):
        code, _, _ = _http_req(self.port, "GET", "/v1/memory/kid-mem-1")
        self.assertEqual(code, 404)

        code, _, _ = _http_req(
            self.port, "POST", "/v1/chat",
            body=json.dumps({"version": 1, "type": "chat", "device_id": "kid-mem-1",
                             "session_id": "s1", "seq": 1, "text": "我叫豆豆，我喜欢太空"}),
            headers={"Authorization": "Bearer dev-tok", "Content-Type": "application/json"},
        )
        self.assertEqual(code, 200)

        adm = {"Authorization": "Bearer adm-tok", "Content-Type": "application/json"}
        code, body, _ = _http_req(self.port, "GET", "/v1/memory/kid-mem-1", headers=adm)
        self.assertEqual(code, 200)
        data = json.loads(body.decode("utf-8"))
        self.assertEqual(data["profile"]["child_name"], "豆豆")
        self.assertIn("太空", data["profile"]["preferences"])
        self.assertEqual(len(data["recent_turns"]), 2)

        code, _, _ = _http_req(self.port, "DELETE", "/v1/memory/kid-mem-1", headers=adm)
        self.assertEqual(code, 200)
        code, body, _ = _http_req(self.port, "GET", "/v1/memory/kid-mem-1", headers=adm)
        self.assertEqual(json.loads(body.decode("utf-8"))["recent_turns"], [])

    def test_kids_voice_mail_end_to_end_with_wecom_push_and_reply(self):
        adm = {"Authorization": "Bearer adm-tok", "Content-Type": "application/json"}
        code, _, _ = _http_req(
            self.port, "POST", "/v1/mail/family",
            body=json.dumps({
                "device_id": "kid-mail-1", "member_id": "mom",
                "display_name": "妈妈", "wecom_userid": "mom_wx",
            }),
            headers=adm,
        )
        self.assertEqual(code, 200)

        wecom_calls = []

        class _FakeResp:
            def __init__(self, payload, content_type="application/json"):
                self._payload = payload
                self.headers = {"Content-Type": content_type}

            def read(self, _n=-1):
                return self._payload

            def __enter__(self):
                return self

            def __exit__(self, *args):
                pass

        def fake_http(req, timeout=12.0):
            url = req.full_url
            wecom_calls.append(url)
            if "/gettoken" in url:
                return _FakeResp(json.dumps({"errcode": 0, "access_token": "tok123", "expires_in": 7200}).encode())
            if "/media/upload" in url:
                return _FakeResp(json.dumps({"errcode": 0, "media_id": "MEDIA_KID_1"}).encode())
            if "/message/send" in url:
                return _FakeResp(json.dumps({"errcode": 0}).encode())
            if "/media/get" in url:
                return _FakeResp(b"FAKE_AMR_PARENT_VOICE", content_type="audio/amr")
            raise AssertionError("unexpected url: " + url)

        parent_pcm = _sine_pcm16(16000, 1000, freq=660.0)
        vg._WECOM_ADAPTER_OVERRIDE = WeComAdapter(
            corp_id="corp1", corp_secret="sec1", agent_id="1000001",
            callback_token="wecom-cb-tok",
            http_open=fake_http,
            pcm_to_amr=lambda pcm, sr: b"#!AMR\n" + pcm[:32],
            audio_to_pcm=lambda raw, sr: parent_pcm,
        )

        ws = self._ws_connect("kid-mail-1")
        try:
            kid_adpcm, _ = ima_adpcm_encode(_sine_pcm16(16000, 1000))
            ws.send_text(json.dumps({
                "type": "utterance_start", "turn_id": 1, "sample_rate": 16000,
                "channel": "mail", "target": "mom",
            }))
            hdr = struct.pack(vg.WS_AUDIO_HDR_FMT, vg.WS_AUDIO_TYPE_UPLINK,
                              vg.WS_AUDIO_FLAG_FIRST | vg.WS_AUDIO_FLAG_LAST, 1, 0, len(kid_adpcm))
            ws.send_binary(hdr + kid_adpcm)
            ws.send_text(json.dumps({"type": "utterance_end", "turn_id": 1, "sample_count": 16000}))

            ev = json.loads(ws.recv_message())
            self.assertEqual(ev["type"], "mail_sent")
            self.assertTrue(ev["pushed"])
            self.assertTrue(any("/media/upload" in u for u in wecom_calls))

            ts, nonce, echo = "1700000000", "abc", "hello-wecom"
            sig = hashlib.sha1("".join(sorted(["wecom-cb-tok", ts, nonce, echo])).encode()).hexdigest()
            qs = urllib.parse.urlencode({"msg_signature": sig, "timestamp": ts, "nonce": nonce, "echostr": echo})
            code, body, _ = _http_req(self.port, "GET", "/v1/wechat/wecom/callback?" + qs)
            self.assertEqual(code, 200)
            self.assertEqual(body.decode("utf-8"), echo)

            sig_post = hashlib.sha1("".join(sorted(["wecom-cb-tok", ts, nonce])).encode()).hexdigest()
            qs_post = urllib.parse.urlencode({"msg_signature": sig_post, "timestamp": ts, "nonce": nonce})
            xml = (
                "<xml><ToUserName>corp1</ToUserName><FromUserName>mom_wx</FromUserName><MsgType>voice</MsgType>"
                "<MediaId>PARENT_MEDIA_1</MediaId><Recognition>宝贝真棒，妈妈晚上带草莓</Recognition></xml>"
            )
            code, body, _ = _http_req(self.port, "POST", "/v1/wechat/wecom/callback?" + qs_post, body=xml)
            self.assertEqual(code, 200)
            saved_msg_id = json.loads(body.decode("utf-8"))["msg"]["msg_id"]

            # Cross-device audio/ack access must be rejected with 403
            code, _, _ = _http_req(
                self.port, "GET", "/v1/mail/%s/audio" % saved_msg_id,
                headers={"Authorization": "Bearer dev-tok", "X-VB-Device-Id": "other-kid"},
            )
            self.assertEqual(code, 403)
            code, _, _ = _http_req(
                self.port, "POST", "/v1/mail/%s/ack" % saved_msg_id,
                body="{}",
                headers={"Authorization": "Bearer dev-tok", "X-VB-Device-Id": "other-kid"},
            )
            self.assertEqual(code, 403)
            code, audio_body, _ = _http_req(
                self.port, "GET", "/v1/mail/%s/audio" % saved_msg_id,
                headers={"Authorization": "Bearer dev-tok", "X-VB-Device-Id": "kid-mail-1"},
            )
            self.assertEqual(code, 200)
            self.assertEqual(len(audio_body), 8000)

            notify = json.loads(ws.recv_message())
            self.assertEqual(notify["type"], "mail_notify")
            self.assertEqual(notify["unread_count"], 1)
            self.assertEqual(notify["sender"], "妈妈")

            stranger_xml = "<xml><ToUserName>corp1</ToUserName><FromUserName>evil_user</FromUserName><MsgType>text</MsgType><Content>hi</Content></xml>"
            code, _, _ = _http_req(self.port, "POST", "/v1/wechat/wecom/callback?" + qs_post, body=stranger_xml)
            self.assertEqual(code, 403)

            wrong_corp_xml = "<xml><ToUserName>other_corp</ToUserName><FromUserName>mom_wx</FromUserName><MsgType>text</MsgType><Content>hi</Content></xml>"
            code, _, _ = _http_req(self.port, "POST", "/v1/wechat/wecom/callback?" + qs_post, body=wrong_corp_xml)
            self.assertEqual(code, 403)

            enc_xml = "<xml><ToUserName>corp1</ToUserName><Encrypt>BASE64CIPHERTEXT</Encrypt></xml>"
            code, enc_body, _ = _http_req(self.port, "POST", "/v1/wechat/wecom/callback?" + qs_post, body=enc_xml)
            self.assertEqual(code, 400)
            self.assertIn("encrypted_mode_not_supported", enc_body.decode("utf-8"))

            ws.send_text(json.dumps({"type": "mail_play", "turn_id": 2}))
            play_events = []
            audio_bytes = 0
            while True:
                msg = ws.recv_message()
                if isinstance(msg, bytes):
                    audio_bytes += len(msg) - vg.WS_AUDIO_HDR_LEN
                    continue
                ev = json.loads(msg)
                play_events.append(ev["type"])
                if ev["type"] == "tts_end":
                    break
            self.assertEqual(play_events, ["tts_start", "tts_end"])
            self.assertEqual(audio_bytes, 8000)

            code, body, _ = _http_req(
                self.port, "GET", "/v1/mail/unread",
                headers={"Authorization": "Bearer dev-tok", "X-VB-Device-Id": "kid-mail-1"},
            )
            self.assertEqual(code, 200)
            self.assertEqual(json.loads(body.decode("utf-8"))["unread_count"], 0)
        finally:
            ws.close()

    def test_security_and_guardrail_regressions(self):
        # 1. WeCom POST fails closed when callback_token is empty
        vg._WECOM_ADAPTER_OVERRIDE = WeComAdapter(corp_id="corp1", callback_token="")
        code, _, _ = _http_req(
            self.port, "POST", "/v1/wechat/wecom/callback",
            body="<xml><ToUserName>corp1</ToUserName><FromUserName>mom_wx</FromUserName><MsgType>text</MsgType><Content>hi</Content></xml>",
        )
        self.assertEqual(code, 503)

        # 2. PUT /v1/memory/<id> rejects non-list preferences
        adm = {"Authorization": "Bearer adm-tok", "Content-Type": "application/json"}
        code, _, _ = _http_req(
            self.port, "PUT", "/v1/memory/kid-pref-1",
            body=json.dumps({"preferences": "恐龙"}),
            headers=adm,
        )
        self.assertEqual(code, 400)

        # 3. POST /v1/mail/family validates member_id & wecom_userid
        code, _, _ = _http_req(
            self.port, "POST", "/v1/mail/family",
            body=json.dumps({"device_id": "kid-1", "member_id": "bad member!"}),
            headers=adm,
        )
        self.assertEqual(code, 400)

        # 4. WS uplink rejects audio exceeding chat profile max_bytes
        ws = self._ws_connect("kid-limit-1")
        try:
            ws.send_text(json.dumps({"type": "utterance_start", "turn_id": 7, "sample_rate": 16000}))
            big = b"\x00" * 50000
            hdr1 = struct.pack(vg.WS_AUDIO_HDR_FMT, vg.WS_AUDIO_TYPE_UPLINK, vg.WS_AUDIO_FLAG_FIRST, 7, 0, len(big))
            hdr2 = struct.pack(vg.WS_AUDIO_HDR_FMT, vg.WS_AUDIO_TYPE_UPLINK, vg.WS_AUDIO_FLAG_LAST, 7, 1, len(big))
            ws.send_binary(hdr1 + big)
            ws.send_binary(hdr2 + big)
            ev = json.loads(ws.recv_message())
            self.assertEqual(ev["type"], "error")
            self.assertEqual(ev["error"], "audio_too_large")
        finally:
            ws.close()

        # 5. SQLite failure in memory store degrades gracefully instead of 500
        mem = vg.get_memory_store()
        orig_record = mem.record_turn
        def _boom(*args, **kwargs):
            raise RuntimeError("simulated sqlite readonly")
        mem.record_turn = _boom
        try:
            code, _, _ = _http_req(
                self.port, "POST", "/v1/chat",
                body=json.dumps({"version": 1, "type": "chat", "device_id": "kid-err-1",
                                 "session_id": "s1", "seq": 1, "text": "你好"}),
                headers={"Authorization": "Bearer dev-tok", "Content-Type": "application/json"},
            )
            self.assertEqual(code, 200)
        finally:
            mem.record_turn = orig_record


if __name__ == "__main__":
    unittest.main()
