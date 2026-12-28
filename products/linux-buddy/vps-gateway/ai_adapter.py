#!/usr/bin/env python3
"""Pluggable AI (LLM) and streaming TTS adapters + IMA-ADPCM encoder (stdlib only).

Keeps provider-specific details (Alibaba Bailian / Doubao / WorkBuddy / OpenAI-compatible
chat completions, DashScope CosyVoice streaming TTS) behind small adapter classes that
honor a ``threading.Event`` cancel signal for true barge-in upstream cancellation.
"""
import json
import os
import socket
import struct
import time
import urllib.error
import urllib.request
import uuid

# Classic Intel/DVI IMA ADPCM tables (identical to voice_gateway.py and sdk/common/src/vb_adpcm.c).
_IMA_STEPS = (
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253,
    279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166,
    1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
    4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289,
    16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
)
_IMA_INDEX = (-1, -1, -1, -1, 2, 4, 6, 8)

DEFAULT_SYSTEM_PROMPT = "你是 voice-buddy，小朋友的温暖语音伙伴。请用中文简短回答，最多两句话。"

# OpenAI-compatible provider presets (env VB_MODEL_URL / VB_MODEL_NAME always override).
PROVIDER_PRESETS = {
    "bailian": (
        "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions",
        "qwen3.8-flash",
    ),
    "doubao": (
        "https://ark.cn-beijing.volces.com/api/v3/chat/completions",
        "doubao-1-5-lite-32k-250115",
    ),
    "workbuddy": (
        "https://api.workbuddy.cn/v1/chat/completions",
        "workbuddy-chat",
    ),
}

DEFAULT_TTS_WS_URL = "wss://dashscope.aliyuncs.com/api-ws/v1/inference"
DEFAULT_TTS_MODEL = "cosyvoice-v1"
DEFAULT_TTS_VOICE = "longxiaochun"


class TurnCanceled(Exception):
    """Raised when a turn's cancel_event fires (barge-in or client disconnect)."""


class TtsError(Exception):
    """TTS adapter failure (configuration, transport or provider error)."""


def ima_adpcm_encode(pcm16_bytes, state=(0, 0)):
    """Encode mono PCM16 (LE) to headerless high-nibble-first IMA ADPCM.

    Byte-for-byte compatible with ``audioop.lin2adpcm(pcm, 2, None)`` and
    ``sdk/common/src/vb_adpcm.c``. Preserves ``(predictor, step_index)`` across
    streaming chunks. If sample count is odd, pads the low nibble with 0.
    """
    n_samples = len(pcm16_bytes) // 2
    if n_samples == 0:
        return b"", state
    predictor, index = state
    out = bytearray((n_samples + 1) // 2)
    out_pos = 0
    high = True
    cur_byte = 0

    for (sample,) in struct.iter_unpack("<h", pcm16_bytes[:n_samples * 2]):
        step = _IMA_STEPS[index]
        diff = sample - predictor
        if diff < 0:
            code = 8
            diff = -diff
        else:
            code = 0
        vpdiff = step >> 3
        if diff >= step:
            code |= 4
            diff -= step
            vpdiff += step
        step >>= 1
        if diff >= step:
            code |= 2
            diff -= step
            vpdiff += step
        step >>= 1
        if diff >= step:
            code |= 1
            vpdiff += step

        predictor += -vpdiff if (code & 8) else vpdiff
        if predictor > 32767:
            predictor = 32767
        elif predictor < -32768:
            predictor = -32768

        index += _IMA_INDEX[code & 7]
        if index < 0:
            index = 0
        elif index > 88:
            index = 88

        if high:
            cur_byte = (code & 0x0F) << 4
            high = False
        else:
            out[out_pos] = cur_byte | (code & 0x0F)
            out_pos += 1
            high = True

    if not high:
        out[out_pos] = cur_byte
    return bytes(out), (predictor, index)


def pcm16_to_adpcm_chunks(pcm16_iter, sample_rate, chunk_ms=200, cancel_event=None):
    """Encode a stream of PCM16 byte chunks into fixed-duration IMA-ADPCM chunks.

    Maintains continuous ADPCM predictor/step state across chunks. Checks
    ``cancel_event`` before every chunk so barge-in stops immediately.
    """
    samples_per_chunk = max(160, (int(sample_rate) * int(chunk_ms)) // 1000)
    if samples_per_chunk & 1:
        samples_per_chunk += 1
    pcm_chunk_bytes = samples_per_chunk * 2
    buf = bytearray()
    state = (0, 0)

    for pcm in pcm16_iter:
        if cancel_event is not None and cancel_event.is_set():
            raise TurnCanceled("tts stream canceled")
        if not pcm:
            continue
        buf.extend(pcm)
        while len(buf) >= pcm_chunk_bytes:
            if cancel_event is not None and cancel_event.is_set():
                raise TurnCanceled("tts stream canceled")
            piece = bytes(buf[:pcm_chunk_bytes])
            del buf[:pcm_chunk_bytes]
            adpcm, state = ima_adpcm_encode(piece, state)
            yield adpcm

    if buf:
        if cancel_event is not None and cancel_event.is_set():
            raise TurnCanceled("tts stream canceled")
        if len(buf) & 1:
            buf.append(0)
        adpcm, state = ima_adpcm_encode(bytes(buf), state)
        if adpcm:
            yield adpcm


# --------------------------------------------------------------------------- AI (LLM) Adapters
class BaseAiAdapter:
    """Plugin interface for LLM providers (Bailian, Doubao, WorkBuddy, Echo)."""

    name = "base"

    def stream_reply(self, messages, cancel_event=None):
        """Yield incremental text deltas. Must stop promptly when cancel_event is set."""
        raise NotImplementedError

    def complete(self, messages, cancel_event=None):
        parts = []
        for delta in self.stream_reply(messages, cancel_event=cancel_event):
            if cancel_event is not None and cancel_event.is_set():
                raise TurnCanceled("llm canceled")
            parts.append(delta)
        return "".join(parts)


class EchoAiAdapter(BaseAiAdapter):
    name = "echo"

    def stream_reply(self, messages, cancel_event=None):
        delay = float(os.environ.get("VB_MODEL_ECHO_DELAY", "0") or 0.0)
        if delay > 0:
            deadline = time.monotonic() + delay
            while time.monotonic() < deadline:
                if cancel_event is not None and cancel_event.is_set():
                    raise TurnCanceled("echo canceled")
                time.sleep(min(0.02, max(0.0, deadline - time.monotonic())))
        if cancel_event is not None and cancel_event.is_set():
            raise TurnCanceled("echo canceled")
        yield os.environ.get("VB_MODEL_ECHO_TEXT", "我收到啦。")


class OpenAICompatibleAdapter(BaseAiAdapter):
    """Streaming + non-streaming OpenAI-compatible chat/completions adapter."""

    name = "openai_compatible"

    def __init__(self, url, api_key, model, timeout=12.0, stream=True,
                 enable_thinking=False):
        self.url = url
        self.api_key = api_key
        self.model = model
        self.timeout = float(timeout)
        self.stream = bool(stream)
        self.enable_thinking = bool(enable_thinking)

    def _build_request(self, messages, stream):
        payload = {
            "model": self.model,
            "messages": messages,
            "temperature": 0.3,
            "max_tokens": 128,
            "enable_thinking": self.enable_thinking,
        }
        if stream:
            payload["stream"] = True
        body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        return urllib.request.Request(
            self.url,
            data=body,
            method="POST",
            headers={
                "Content-Type": "application/json",
                "Authorization": "Bearer " + self.api_key,
            },
        )

    def stream_reply(self, messages, cancel_event=None):
        if not self.api_key:
            raise RuntimeError("VB_MODEL_API_KEY is not configured")
        if cancel_event is not None and cancel_event.is_set():
            raise TurnCanceled("llm canceled before request")

        req = self._build_request(messages, stream=self.stream)
        resp = urllib.request.urlopen(req, timeout=self.timeout)
        try:
            if not self.stream:
                raw = resp.read(65536).decode("utf-8")
                if cancel_event is not None and cancel_event.is_set():
                    raise TurnCanceled("llm canceled")
                result = json.loads(raw)
                answer = result.get("choices", [{}])[0].get("message", {}).get("content")
                if not isinstance(answer, str) or not answer.strip():
                    raise RuntimeError("model response has no choices[0].message.content")
                yield answer
                return

            yielded = False
            content_type = (resp.headers.get("Content-Type") or "").lower()
            if "application/json" in content_type and "event-stream" not in content_type:
                result = json.loads(resp.read(65536).decode("utf-8"))
                answer = result.get("choices", [{}])[0].get("message", {}).get("content")
                if not isinstance(answer, str) or not answer.strip():
                    raise RuntimeError("model response has no choices[0].message.content")
                yield answer
                return

            while True:
                if cancel_event is not None and cancel_event.is_set():
                    raise TurnCanceled("llm stream canceled")
                line = resp.readline()
                if not line:
                    break
                text = line.decode("utf-8", errors="replace").strip()
                if not text or not text.startswith("data:"):
                    continue
                data_str = text[5:].strip()
                if data_str == "[DONE]":
                    break
                try:
                    chunk = json.loads(data_str)
                except ValueError:
                    continue
                choices = chunk.get("choices") or []
                if not choices:
                    continue
                delta = choices[0].get("delta") or choices[0].get("message") or {}
                piece = delta.get("content")
                if isinstance(piece, str) and piece:
                    yielded = True
                    yield piece
            if not yielded:
                raise RuntimeError("streaming model returned no content")
        finally:
            try:
                resp.close()
            except Exception:
                pass


def build_ai_adapter(stream=None):
    """Instantiate the configured AI adapter from environment variables."""
    mode = os.environ.get("VB_MODEL_MODE", "echo").strip().lower() or "echo"
    if mode == "echo":
        return EchoAiAdapter()
    if mode in ("openai_compatible", "bailian", "doubao", "workbuddy"):
        provider = os.environ.get("VB_MODEL_PROVIDER", "bailian" if mode == "openai_compatible" else mode).strip().lower()
        default_url, default_model = PROVIDER_PRESETS.get(provider, PROVIDER_PRESETS["bailian"])
        url = os.environ.get("VB_MODEL_URL") or default_url
        model = os.environ.get("VB_MODEL_NAME") or default_model
        key = os.environ.get("VB_MODEL_API_KEY", "")
        timeout = float(os.environ.get("VB_MODEL_TIMEOUT", "12") or 12.0)
        if stream is None:
            stream_env = os.environ.get("VB_MODEL_STREAM", "1").strip().lower()
            stream = stream_env in ("1", "true", "yes", "on")
        return OpenAICompatibleAdapter(url=url, api_key=key, model=model, timeout=timeout, stream=stream)
    raise RuntimeError("VB_MODEL_MODE %r is not supported" % mode)


# --------------------------------------------------------------------------- TTS Adapters
class BaseTtsAdapter:
    """Plugin interface for streaming TTS providers returning raw mono PCM16."""

    name = "base"

    def synthesize_pcm16_stream(self, text, sample_rate, cancel_event=None):
        raise NotImplementedError


class StubTtsAdapter(BaseTtsAdapter):
    """Deterministic silent PCM16 generator for offline tests and stub mode."""

    name = "stub"

    def synthesize_pcm16_stream(self, text, sample_rate, cancel_event=None):
        chunks = int(os.environ.get("VB_TTS_STUB_CHUNKS", "1") or 1)
        delay_ms = float(os.environ.get("VB_TTS_STUB_CHUNK_DELAY_MS", "0") or 0.0)
        samples_per_chunk = int(os.environ.get("VB_TTS_STUB_SAMPLES", "320") or 320)
        pcm_chunk = b"\x00" * (samples_per_chunk * 2)
        for idx in range(max(1, chunks)):
            if cancel_event is not None and cancel_event.is_set():
                raise TurnCanceled("stub tts canceled")
            if delay_ms > 0 and idx > 0:
                deadline = time.monotonic() + delay_ms / 1000.0
                while time.monotonic() < deadline:
                    if cancel_event is not None and cancel_event.is_set():
                        raise TurnCanceled("stub tts canceled")
                    time.sleep(min(0.01, max(0.0, deadline - time.monotonic())))
            yield pcm_chunk


class BailianTtsAdapter(BaseTtsAdapter):
    """Alibaba DashScope CosyVoice WebSocket streaming TTS (PCM16 output)."""

    name = "bailian"

    def __init__(self, ws_client_cls, api_key=None, ws_url=None, model=None, voice=None, timeout=15.0):
        self.ws_client_cls = ws_client_cls
        self.api_key = api_key if api_key is not None else (
            os.environ.get("VB_TTS_API_KEY") or os.environ.get("VB_MODEL_API_KEY", "")
        )
        self.ws_url = ws_url or os.environ.get("VB_TTS_WS_URL", DEFAULT_TTS_WS_URL)
        self.model = model or os.environ.get("VB_TTS_MODEL", DEFAULT_TTS_MODEL)
        self.voice = voice or os.environ.get("VB_TTS_VOICE", DEFAULT_TTS_VOICE)
        self.timeout = float(timeout)

    def synthesize_pcm16_stream(self, text, sample_rate, cancel_event=None):
        if not self.api_key:
            raise TtsError("VB_TTS_API_KEY is not configured")
        if cancel_event is not None and cancel_event.is_set():
            raise TurnCanceled("bailian tts canceled before connect")

        task_id = uuid.uuid4().hex
        ws = self.ws_client_cls(
            self.ws_url,
            {"Authorization": "Bearer " + self.api_key},
            timeout=self.timeout,
        )
        try:
            ws.connect()
            if cancel_event is not None and cancel_event.is_set():
                raise TurnCanceled("bailian tts canceled after connect")
            ws.send_text(json.dumps({
                "header": {"action": "run-task", "task_id": task_id, "streaming": "duplex"},
                "payload": {
                    "task_group": "audio",
                    "task": "tts",
                    "function": "SpeechSynthesizer",
                    "model": self.model,
                    "parameters": {
                        "text_type": "PlainText",
                        "voice": self.voice,
                        "format": "pcm",
                        "sample_rate": int(sample_rate),
                    },
                    "input": {},
                },
            }, ensure_ascii=False))

            started = False
            deadline = time.monotonic() + self.timeout
            while not started:
                if cancel_event is not None and cancel_event.is_set():
                    raise TurnCanceled("bailian tts canceled waiting task-started")
                if time.monotonic() > deadline:
                    raise TtsError("tts upstream timed out waiting for task-started")
                msg = ws.recv_message()
                if msg is None:
                    raise TtsError("tts upstream closed before task-started")
                if isinstance(msg, bytes):
                    continue
                ev = json.loads(msg)
                ev_name = (ev.get("header") or {}).get("event") or ""
                if ev_name == "task-failed":
                    hdr = ev.get("header") or {}
                    raise TtsError("%s: %s" % (hdr.get("error_code", "tts_failed"), hdr.get("error_message", "")))
                if ev_name == "task-started":
                    started = True

            ws.send_text(json.dumps({
                "header": {"action": "continue-task", "task_id": task_id, "streaming": "duplex"},
                "payload": {"input": {"text": text}},
            }, ensure_ascii=False))
            ws.send_text(json.dumps({
                "header": {"action": "finish-task", "task_id": task_id, "streaming": "duplex"},
                "payload": {"input": {}},
            }, ensure_ascii=False))

            while True:
                if cancel_event is not None and cancel_event.is_set():
                    raise TurnCanceled("bailian tts canceled mid-stream")
                if time.monotonic() > deadline:
                    raise TtsError("tts upstream timed out")
                msg = ws.recv_message()
                if msg is None:
                    break
                if isinstance(msg, bytes):
                    if msg:
                        yield msg
                    continue
                ev = json.loads(msg)
                ev_name = (ev.get("header") or {}).get("event") or ""
                if ev_name == "task-failed":
                    hdr = ev.get("header") or {}
                    raise TtsError("%s: %s" % (hdr.get("error_code", "tts_failed"), hdr.get("error_message", "")))
                if ev_name == "task-finished":
                    break
        except (socket.timeout, TimeoutError):
            raise TtsError("tts upstream timed out")
        finally:
            ws.close()


def build_tts_adapter(ws_client_cls):
    mode = os.environ.get("VB_TTS_MODE", "stub").strip().lower() or "stub"
    if mode == "stub":
        return StubTtsAdapter()
    if mode == "bailian":
        timeout = float(os.environ.get("VB_TTS_TIMEOUT", "15") or 15.0)
        return BailianTtsAdapter(ws_client_cls=ws_client_cls, timeout=timeout)
    raise TtsError("VB_TTS_MODE %r is not supported" % mode)
