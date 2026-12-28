#!/usr/bin/env python3
"""voice-buddy VPS gateway (P0).

Endpoints, as seen behind Caddy's ``/voice-buddy/*`` prefix strip:

  GET  /healthz   process liveness only (never checks upstreams)
  GET  /metrics   Prometheus text; only with ``Authorization: Bearer $VB_ADMIN_TOKEN``
  POST /v1/chat   completed ASR text -> short answer (QEMU regression, fallback channel)
  POST /v1/audio  IMA ADPCM utterance -> remote ASR -> short answer (voice_result)

The device contract (docs/voice-buddy-p0-audio-protocol.md and
docs/vps-audio-asr-requirements.md) never exposes provider fields: ASR and model
providers are selected by environment and adapted behind small functions.
Configuration is read from the environment at request time (``gateway.env`` via
the systemd unit); secrets never appear in responses or ordinary logs.

Standard library only, Python >= 3.8: HTTP server, a headerless IMA ADPCM
decoder and a minimal RFC 6455 WebSocket client for the streaming ASR upstream.
Streaming audio to the device, TTS and long-term memory are separate milestones
(docs/voice-buddy-cloud-gateway-design.md).
"""
import base64
import hashlib
import hmac
import json
import logging
import os
import re
import socket
import ssl
import struct
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

_THIS_DIR = os.path.dirname(os.path.abspath(__file__))
if _THIS_DIR not in sys.path:
    sys.path.insert(0, _THIS_DIR)

from ai_adapter import (
    DEFAULT_SYSTEM_PROMPT,
    TtsError,
    TurnCanceled,
    build_ai_adapter,
    build_tts_adapter,
    ima_adpcm_encode,
    pcm16_to_adpcm_chunks,
)
from mailbox import MailboxError, MailboxStore
from memory_store import MemoryStore
from wechat_wecom_adapter import WeComAdapter, WeComError, verify_wecom_signature

LOG = logging.getLogger("voice-buddy-gateway")
SERVER_VERSION = "voice-buddy-gateway/0.3"
PROTO_VERSION = 1
MAX_BODY = 4096   # /v1/chat JSON envelope
MAX_TEXT = 192    # bytes of user text accepted by /v1/chat
MAX_TRANSCRIPT = 512
MAX_DRAIN = 1024 * 1024   # largest unrejected body we read-and-drop before answering an error

# /v1/audio limits from the P0 contract: profile -> (sample_rate, max payload bytes).
AUDIO_PROFILES = {"low_cost": (8000, 49152), "standard": (16000, 81920)}
AUDIO_MAX_DURATION_MS = 8000
AUDIO_ID_RE = re.compile(r"^[A-Za-z0-9._:-]{1,64}$")
WECOM_USERID_RE = re.compile(r"^[A-Za-z0-9._@:-]{1,64}$")
WS_URL_DEFAULT = "wss://dashscope.aliyuncs.com/api-ws/v1/inference"


# --------------------------------------------------------------------------- helpers
class ApiError(Exception):
    """Carries the HTTP status, the stable ``error`` code and a safe ``detail``."""

    def __init__(self, status, error, detail=""):
        super().__init__(detail)
        self.status = status
        self.error = error
        self.detail = detail


class AsrError(Exception):
    """ASR adapter failure (provider, configuration or transport)."""


class AsrTimeout(AsrError):
    """ASR exceeded VB_ASR_TIMEOUT."""


class AsrEmpty(AsrError):
    """Provider returned no usable transcript; the model must not be called."""


def env_flag(name):
    return os.environ.get(name, "").strip().lower() in ("1", "true", "yes", "on")


def env_float(name, default):
    try:
        return float(os.environ.get(name, "") or default)
    except ValueError:
        return float(default)


def millis(seconds):
    return int(round(seconds * 1000))


def clean_text(text, limit):
    """Collapse whitespace, drop non-printables and cap the length (defence in depth)."""
    text = "".join(ch for ch in str(text) if ch.isprintable())
    return " ".join(text.split())[:limit]


def bearer_matches(presented, expected):
    """Constant-time check of ``Authorization`` against ``Bearer <expected>``."""
    return bool(expected) and hmac.compare_digest(presented.encode("utf-8"), ("Bearer " + expected).encode("utf-8"))


class Metrics:
    """In-process counters and summary sums, rendered as Prometheus text.

    One instance per process; safe to use from the server's request threads.
    Values reset on restart, which is acceptable for a single-process P0 gateway.
    """

    def __init__(self):
        self._lock = threading.Lock()
        self._counters = {}
        self._sums = {}

    @staticmethod
    def _key(labels):
        return tuple(sorted((k, str(v)) for k, v in labels.items()))

    def add(self, name, value, **labels):
        key = (name, self._key(labels))
        with self._lock:
            self._counters[key] = self._counters.get(key, 0) + value

    def inc(self, name, **labels):
        self.add(name, 1, **labels)

    def observe(self, name, value, **labels):
        key = (name, self._key(labels))
        with self._lock:
            total, count = self._sums.get(key, (0.0, 0))
            self._sums[key] = (total + float(value), count + 1)

    def render(self):
        lines = []
        with self._lock:
            for (name, labels), value in sorted(self._counters.items()):
                lines.append(self._line(name, labels, value))
            for (name, labels), (total, count) in sorted(self._sums.items()):
                lines.append(self._line(name + "_sum", labels, total))
                lines.append(self._line(name + "_count", labels, count))
        return "\n".join(lines) + "\n" if lines else ""

    @staticmethod
    def _line(name, labels, value):
        rendered = ",".join('%s="%s"' % (k, v) for k, v in labels)
        return "%s%s %s" % (name, "{" + rendered + "}" if rendered else "", value)


METRICS = Metrics()

# Per-device audio quota for the current UTC day: {(device_id, yyyymmdd): seconds}.
_QUOTA_LOCK = threading.Lock()
_QUOTA = {}


def quota_exceeded(device_id, duration_ms):
    """Reserve ``duration_ms`` against VB_DEVICE_QUOTA_AUDIO_SECONDS_PER_DAY (0 = unlimited)."""
    limit = env_float("VB_DEVICE_QUOTA_AUDIO_SECONDS_PER_DAY", 0.0)
    if limit <= 0:
        return False
    today = time.strftime("%Y%m%d", time.gmtime())
    with _QUOTA_LOCK:
        for key in [key for key in _QUOTA if key[1] != today]:
            del _QUOTA[key]
        key = (device_id, today)
        used = _QUOTA.get(key, 0.0)
        if used + duration_ms / 1000.0 > limit:
            return True
        _QUOTA[key] = used + duration_ms / 1000.0
        return False


# --------------------------------------------------------------------------- audio
# Classic IMA (Intel/DVI) ADPCM tables: 89 step sizes and the per-code index delta.
_IMA_STEPS = (7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
              50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253,
              279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166,
              1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
              4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289,
              16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767)
_IMA_INDEX = (-1, -1, -1, -1, 2, 4, 6, 8)   # indexed by the low three bits of the code


def ima_adpcm_decode(data, state=(0, 0)):
    """Decode a headerless continuous IMA ADPCM stream to mono PCM16 (little endian).

    Wire format (the G6 contract, docs/voice-buddy-p0-audio-protocol.md): classic
    Intel/IMA algorithm, 4 bits per sample, no block headers, initial predictor 0 and
    step index 0, and the first sample of every byte in bits 7..4 (high nibble first).
    This is byte-for-byte the stream ``audioop.lin2adpcm(pcm, 2, None)`` produces, so
    device encoders can be checked against the Python standard library. ``state`` is
    ``(predictor, step_index)``. Returns ``(pcm16_bytes, state)``.
    """
    predictor, index = state
    out = bytearray(len(data) * 4)
    pos = 0
    for byte in data:
        for code in (byte >> 4, byte & 0x0F):
            step = _IMA_STEPS[index]
            diff = step >> 3
            if code & 4:
                diff += step
            if code & 2:
                diff += step >> 1
            if code & 1:
                diff += step >> 2
            predictor += -diff if code & 8 else diff
            predictor = -32768 if predictor < -32768 else (32767 if predictor > 32767 else predictor)
            index += _IMA_INDEX[code & 0x07]
            index = 0 if index < 0 else (88 if index > 88 else index)
            struct.pack_into("<h", out, pos, predictor)
            pos += 2
    return bytes(out), (predictor, index)


# --------------------------------------------------------------------------- websocket
class WsError(Exception):
    """WebSocket transport or handshake failure."""


class WsClient:
    """Minimal RFC 6455 client: handshake, masked text/binary frames, ping/pong, close.

    No extensions, no compression. ``recv_message()`` returns str for text frames,
    bytes for binary frames and None once the peer sends a close frame. Blocking;
    the socket timeout applies to every send and receive.
    """

    GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
    MAX_FRAME = 16 * 1024 * 1024

    def __init__(self, url, headers=None, timeout=15.0):
        parts = urllib.parse.urlsplit(url)
        if parts.scheme not in ("ws", "wss") or not parts.hostname:
            raise WsError("unsupported WebSocket URL")
        self.secure = parts.scheme == "wss"
        self.host = parts.hostname
        self.port = parts.port or (443 if self.secure else 80)
        self.path = parts.path or "/"
        if parts.query:
            self.path += "?" + parts.query
        self.headers = dict(headers or {})
        self.timeout = timeout
        self.sock = None

    @classmethod
    def accept_key(cls, key):
        digest = hashlib.sha1((key + cls.GUID).encode("ascii")).digest()
        return base64.b64encode(digest).decode("ascii")

    @staticmethod
    def _xor_mask(data, mask):
        """RFC 6455 masking: byte i is XORed with mask[i % 4]."""
        if not data:
            return b""
        length = len(data)
        padded = ((length + 3) // 4) * 4
        # Zero-pad at the end so data byte i meets mask byte i % 4 (padding at the front
        # would rotate the mask by length % 4 and corrupt frames whose size is not a multiple of 4).
        value = int.from_bytes(data + b"\x00" * (padded - length), "big") ^ int.from_bytes(mask * (padded // 4), "big")
        return value.to_bytes(padded, "big")[:length]

    @classmethod
    def encode_frame(cls, opcode, payload):
        """Client frames are always masked: header + 4-byte mask + masked payload."""
        mask = os.urandom(4)
        length = len(payload)
        header = bytes([0x80 | opcode])
        if length < 126:
            header += bytes([0x80 | length])
        elif length < 65536:
            header += bytes([0x80 | 126]) + struct.pack(">H", length)
        else:
            header += bytes([0x80 | 127]) + struct.pack(">Q", length)
        return header + mask + cls._xor_mask(payload, mask)

    @classmethod
    def read_frame(cls, read_exact):
        """Parse one frame using ``read_exact(n)``; returns (fin, opcode, payload)."""
        first, second = read_exact(2)
        fin, opcode, masked, length = bool(first & 0x80), first & 0x0F, bool(second & 0x80), second & 0x7F
        if length == 126:
            length = struct.unpack(">H", read_exact(2))[0]
        elif length == 127:
            length = struct.unpack(">Q", read_exact(8))[0]
        if length > cls.MAX_FRAME:
            raise WsError("frame too large: %d bytes" % length)
        mask = read_exact(4) if masked else None
        payload = read_exact(length)
        return fin, opcode, cls._xor_mask(payload, mask) if mask else payload

    def connect(self):
        try:
            sock = socket.create_connection((self.host, self.port), timeout=self.timeout)
            if self.secure:
                sock = ssl.create_default_context().wrap_socket(sock, server_hostname=self.host)
            key = base64.b64encode(os.urandom(16)).decode("ascii")
            host_header = self.host if self.port in (80, 443) else "%s:%d" % (self.host, self.port)
            lines = ["GET %s HTTP/1.1" % self.path, "Host: %s" % host_header, "Upgrade: websocket",
                     "Connection: Upgrade", "Sec-WebSocket-Key: %s" % key, "Sec-WebSocket-Version: 13"]
            lines += ["%s: %s" % (name, value) for name, value in self.headers.items()]
            sock.sendall(("\r\n".join(lines) + "\r\n\r\n").encode("ascii"))
            buf = self._read_until(sock, b"\r\n\r\n")
            head, _, rest = buf.partition(b"\r\n\r\n")
            status = head.split(b"\r\n", 1)[0]
            if b" 101 " not in status:
                raise WsError("handshake rejected: %s %s" % (
                    status.decode("latin-1"), rest[:200].decode("utf-8", "replace")))
            response = {}
            for line in head.split(b"\r\n")[1:]:
                name, _, value = line.partition(b":")
                response[name.strip().lower()] = value.strip()
            if response.get(b"sec-websocket-accept") != self.accept_key(key).encode("ascii"):
                raise WsError("handshake rejected: bad Sec-WebSocket-Accept")
            self.sock = sock
        except WsError:
            raise
        except (OSError, ssl.SSLError) as exc:
            raise WsError("handshake failed: %s" % exc)

    @staticmethod
    def _read_until(sock, separator):
        buf = b""
        while separator not in buf:
            chunk = sock.recv(4096)
            if not chunk:
                raise WsError("connection closed during handshake")
            buf += chunk
            if len(buf) > 65536:
                raise WsError("handshake response too large")
        return buf

    def send_frame(self, opcode, payload):
        self.sock.sendall(self.encode_frame(opcode, payload))

    def send_text(self, text):
        self.send_frame(0x1, text.encode("utf-8"))

    def send_binary(self, data):
        self.send_frame(0x2, data)

    def _read_exact(self, count):
        buf = b""
        while len(buf) < count:
            chunk = self.sock.recv(min(65536, count - len(buf)))
            if not chunk:
                raise WsError("connection closed")
            buf += chunk
        return buf

    def recv_message(self):
        first_opcode, parts = None, []
        while True:
            fin, opcode, payload = self.read_frame(self._read_exact)
            if opcode == 0x8:
                return None
            if opcode == 0x9:
                self.send_frame(0xA, payload)
                continue
            if opcode == 0xA:
                continue
            if opcode != 0x0:
                first_opcode = opcode
            parts.append(payload)
            if fin:
                data = b"".join(parts)
                return data.decode("utf-8") if first_opcode == 0x1 else data

    def close(self):
        if self.sock is None:
            return
        try:
            self.send_frame(0x8, b"")
        except OSError:
            pass
        try:
            self.sock.close()
        finally:
            self.sock = None


def sample_duration_ms(sample_count, sample_rate):
    return (sample_count * 1000 + sample_rate - 1) // sample_rate


def decode_ima_adpcm(payload, sample_count):
    """Strict counted view of the deployed high-nibble-first P0 decoder.

    The optional sample count extends the deployed whole-byte envelope without
    changing the existing uncounted firmware/ASR path. Odd padding is discarded.
    """
    if sample_count < 1 or len(payload) != (sample_count + 1) // 2:
        raise ValueError("ADPCM byte count does not match sample count")
    if sample_count & 1 and payload[-1] & 0x0F:
        raise ValueError("nonzero ADPCM padding nibble")
    pcm16, _ = ima_adpcm_decode(payload)
    return list(struct.unpack("<%dh" % sample_count, pcm16[:sample_count * 2]))


# --------------------------------------------------------------------------- ASR adapters
def asr_mode():
    return os.environ.get("VB_ASR_MODE", "stub").strip().lower() or "stub"


def transcribe(audio_pcm16, sample_rate, channels, request_context):
    """Internal ASR contract (vps-audio-asr-requirements.md §5).

    Returns ``(transcript, provider_request_id, duration_ms)``; raises AsrError,
    AsrTimeout or AsrEmpty. The adapter owns provider auth, timeouts and retries.
    """
    mode = asr_mode()
    if mode == "bailian":
        return asr_bailian(audio_pcm16, sample_rate, channels, request_context)
    if mode == "stub":
        return asr_stub(audio_pcm16, sample_rate, channels, request_context)
    raise AsrError("VB_ASR_MODE %r is not supported" % mode)


def audio_duration_ms(pcm16, sample_rate, channels):
    return int(len(pcm16) * 1000 / (2 * channels * sample_rate))


def asr_stub(pcm16, sample_rate, channels, request_context):
    """Fixed transcript, no network: acceptance item 1 and the unit tests use it."""
    timeout = env_float("VB_ASR_TIMEOUT", 12.0)
    delay = env_float("VB_ASR_STUB_DELAY", 0.0)
    if delay > 0:
        time.sleep(min(delay, timeout))
        if delay > timeout:
            raise AsrTimeout("stub delay exceeds VB_ASR_TIMEOUT")
    if env_flag("VB_ASR_STUB_FAIL"):
        raise AsrError("stub failure")
    if env_flag("VB_ASR_STUB_EMPTY"):
        raise AsrEmpty("stub empty transcript")
    transcript = os.environ.get("VB_ASR_STUB_TEXT", "今天的天气怎么样")
    return transcript, "stub-" + uuid.uuid4().hex[:12], audio_duration_ms(pcm16, sample_rate, channels)


def asr_bailian(pcm16, sample_rate, channels, request_context):
    """One-shot recognition through the DashScope WebSocket task protocol.

    run-task -> task-started -> binary PCM frames -> finish-task -> result-generated* -> task-finished.
    Provider payloads stay inside this function; only the final transcript leaves it.
    """
    key = os.environ.get("VB_ASR_API_KEY") or os.environ.get("VB_MODEL_API_KEY", "")
    if not key:
        raise AsrError("VB_ASR_API_KEY is not configured")
    url = os.environ.get("VB_ASR_WS_URL", WS_URL_DEFAULT)
    model = os.environ.get("VB_ASR_MESSAGE_MODEL", "qwen-audio-3.1-asr-flash-message")
    timeout = env_float("VB_ASR_TIMEOUT", 12.0)
    task_id = uuid.uuid4().hex
    deadline = time.monotonic() + timeout
    ws = WsClient(url, {"Authorization": "Bearer " + key, "user-agent": SERVER_VERSION}, timeout)
    try:
        ws.connect()
        ws.send_text(json.dumps({
            "header": {"action": "run-task", "task_id": task_id, "streaming": "duplex"},
            "payload": {"task_group": "audio", "task": "asr", "function": "recognition", "model": model,
                        "parameters": {"format": "pcm", "sample_rate": sample_rate, "channels": channels},
                        "input": {}}}))
        event = _ws_event(ws, deadline)
        if _event_name(event) != "task-started":
            raise AsrError(_event_error(event))
        frame = sample_rate * channels * 2 // 10   # 100 ms of PCM16 per binary frame
        for offset in range(0, len(pcm16), frame):
            ws.send_binary(pcm16[offset:offset + frame])
        ws.send_text(json.dumps({"header": {"action": "finish-task", "task_id": task_id, "streaming": "duplex"},
                                 "payload": {"input": {}}}))
        sentences, request_id = {}, None
        while True:
            event = _ws_event(ws, deadline)
            name = _event_name(event)
            if name == "task-failed":
                raise AsrError(_event_error(event))
            if name == "task-finished":
                break
            if name != "result-generated":
                continue
            output = (event.get("payload") or {}).get("output") or {}
            request_id = output.get("request_id") or request_id
            sentence = output.get("sentence") or {}
            if sentence.get("sentence_end") and not sentence.get("heartbeat"):
                sentences[sentence.get("sentence_id")] = sentence.get("text") or ""
        transcript = "".join(text for _, text in sorted(sentences.items(), key=lambda kv: (kv[0] is None, kv[0] or 0)))
        if not transcript.strip():
            raise AsrEmpty("provider returned no transcript")
        return transcript, request_id or task_id, audio_duration_ms(pcm16, sample_rate, channels)
    except WsError as exc:
        raise AsrError("websocket: %s" % exc)
    except (socket.timeout, TimeoutError):
        raise AsrTimeout("asr upstream timed out")
    finally:
        ws.close()


def _ws_event(ws, deadline):
    if time.monotonic() > deadline:
        raise AsrTimeout("asr upstream timed out")
    message = ws.recv_message()
    if message is None:
        raise AsrError("asr upstream closed the connection")
    try:
        return json.loads(message)
    except ValueError:
        raise AsrError("asr upstream sent a non-JSON event")


def _event_name(event):
    return (event.get("header") or {}).get("event") or event.get("type") or ""


def _event_error(event):
    header = event.get("header") or {}
    return "%s: %s" % (header.get("error_code", "task_not_started"), header.get("error_message", ""))[:200]


# --------------------------------------------------------------------------- stores (memory & mailbox)
_STORE_LOCK = threading.Lock()
_MEMORY_CACHE = (None, None)   # (db_path, MemoryStore)
_MAILBOX_CACHE = (None, None)  # (cache_key, MailboxStore)
_WECOM_ADAPTER_OVERRIDE = None


def get_memory_store():
    """Return SQLite MemoryStore when VB_MEMORY_DB_PATH is set, else None."""
    global _MEMORY_CACHE
    path = os.environ.get("VB_MEMORY_DB_PATH", "").strip()
    if not path:
        return None
    with _STORE_LOCK:
        cached_path, store = _MEMORY_CACHE
        if store is not None and cached_path == path:
            return store
        if store is not None:
            try:
                store.close()
            except Exception:
                pass
        store = MemoryStore(path)
        _MEMORY_CACHE = (path, store)
        return store


def get_mailbox_store():
    """Return SQLite MailboxStore when VB_MAILBOX_DB_PATH is set, else None."""
    global _MAILBOX_CACHE
    path = os.environ.get("VB_MAILBOX_DB_PATH", "").strip()
    if not path:
        return None
    audio_dir = os.environ.get("VB_MAILBOX_AUDIO_DIR", "").strip() or None
    min_ms = int(env_float("VB_MAIL_MIN_DURATION_MS", 800))
    max_ms = int(env_float("VB_MAIL_MAX_DURATION_MS", 60000))
    rate_pm = int(env_float("VB_MAIL_RATE_LIMIT_PER_MIN", 12))
    cache_key = (path, audio_dir, min_ms, max_ms, rate_pm)
    with _STORE_LOCK:
        cached_key, store = _MAILBOX_CACHE
        if store is not None and cached_key == cache_key:
            return store
        if store is not None:
            try:
                store.close()
            except Exception:
                pass
        store = MailboxStore(
            path, audio_dir=audio_dir,
            min_duration_ms=min_ms, max_duration_ms=max_ms,
            rate_limit_per_min=rate_pm,
        )
        _MAILBOX_CACHE = (cache_key, store)
        return store


def get_wecom_adapter():
    if _WECOM_ADAPTER_OVERRIDE is not None:
        return _WECOM_ADAPTER_OVERRIDE
    return WeComAdapter.from_env()


def reset_runtime_stores():
    """Close cached SQLite stores (used by unit tests between cases)."""
    global _MEMORY_CACHE, _MAILBOX_CACHE, _WECOM_ADAPTER_OVERRIDE
    with _STORE_LOCK:
        if _MEMORY_CACHE[1] is not None:
            try:
                _MEMORY_CACHE[1].close()
            except Exception:
                pass
        if _MAILBOX_CACHE[1] is not None:
            try:
                _MAILBOX_CACHE[1].close()
            except Exception:
                pass
        _MEMORY_CACHE = (None, None)
        _MAILBOX_CACHE = (None, None)
        _WECOM_ADAPTER_OVERRIDE = None


# --------------------------------------------------------------------------- model adapter
def short_text(text):
    text = " ".join(str(text).split())
    limit = int(os.environ.get("VB_ANSWER_MAX_CHARS", "96"))
    text = text[:max(16, min(limit, 192))]
    return text.encode("utf-8")[:384].decode("utf-8", errors="ignore")


def _build_messages(question, device_id=None):
    base_prompt = os.environ.get("VB_SYSTEM_PROMPT", DEFAULT_SYSTEM_PROMPT)
    try:
        mem = get_memory_store() if device_id else None
        if mem is not None:
            history_limit = int(env_float("VB_MEMORY_HISTORY_TURNS", 6))
            return mem.build_context_messages(device_id, question, base_prompt, history_limit=history_limit)
    except Exception as exc:
        LOG.warning("memory read failed, falling back to stateless: %s", exc)
    return [
        {"role": "system", "content": base_prompt},
        {"role": "user", "content": question},
    ]


def model_answer(question, device_id=None, session_id=None, cancel_event=None):
    """Short answer from the configured model adapter; raises on any failure."""
    adapter = build_ai_adapter(stream=False)
    messages = _build_messages(question, device_id=device_id)
    answer = short_text(adapter.complete(messages, cancel_event=cancel_event))
    if device_id and (cancel_event is None or not cancel_event.is_set()):
        try:
            mem = get_memory_store()
            if mem is not None:
                max_turns = int(env_float("VB_MEMORY_MAX_TURNS", 40))
                mem.record_turn(device_id, session_id or "", question, answer, max_turns=max_turns)
        except Exception as exc:
            LOG.warning("memory write failed: %s", exc)
    return answer


# --------------------------------------------------------------------------- HTTP
def json_response(handler, status, payload):
    data = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    handler.send_response(status)
    handler.send_header("Content-Type", "application/json; charset=utf-8")
    handler.send_header("Cache-Control", "no-store")
    handler.send_header("Content-Length", str(len(data)))
    handler.end_headers()
    handler.wfile.write(data)


def device_auth_problem(headers):
    """None when the request may use device endpoints, else a safe reason for 401.

    With VB_DEVICE_TOKEN set, every request must present it. Without a configured
    token the gateway stays anonymous unless VB_REQUIRE_DEVICE_TOKEN is set, which
    the P0 contract requires for production (the default keeps the public smoke
    test working; gateway.env.example turns the flag on).
    """
    if bearer_matches(headers.get("Authorization", ""), os.environ.get("VB_DEVICE_TOKEN", "")):
        return None
    if os.environ.get("VB_DEVICE_TOKEN", ""):
        return "invalid token"
    return "device token not configured" if env_flag("VB_REQUIRE_DEVICE_TOKEN") else None


def parse_int(value):
    try:
        number = int(str(value).strip())
    except (TypeError, ValueError):
        return None
    return number if 0 <= number <= 2147483647 else None


def drain_body(handler):
    """Read and discard a small pending body so the client can still read our error reply."""
    length = handler.headers.get("Content-Length", "")
    if not length.isdigit() or int(length) > MAX_DRAIN:
        return
    handler.connection.settimeout(2.0)
    try:
        handler.rfile.read(int(length))
    except OSError:
        pass


def handle_audio(handler):
    """POST /v1/audio: validate, bounded read, decode ADPCM, ASR, model, voice_result."""
    info = {"device_id": "-", "session_id": "-", "seq": "-", "profile": "-", "duration_ms": "-"}
    timings = {}
    status = 500
    error = ""
    body_consumed = False
    try:
        problem = device_auth_problem(handler.headers)
        if problem:
            raise ApiError(401, "unauthorized", problem)
        headers = handler.headers
        if headers.get("X-VB-Version") != str(PROTO_VERSION):
            raise ApiError(400, "bad_audio_request", "X-VB-Version must be %d" % PROTO_VERSION)
        if headers.get("X-VB-Codec") != "ima_adpcm":
            raise ApiError(400, "bad_audio_request", "X-VB-Codec must be ima_adpcm")
        profile = headers.get("X-VB-Profile", "")
        if profile not in AUDIO_PROFILES:
            raise ApiError(400, "bad_audio_request", "X-VB-Profile must be low_cost or standard")
        sample_rate, max_bytes = AUDIO_PROFILES[profile]
        if headers.get("X-VB-Sample-Rate") != str(sample_rate):
            raise ApiError(400, "bad_audio_request", "X-VB-Sample-Rate does not match X-VB-Profile")
        if headers.get("X-VB-Channels") != "1":
            raise ApiError(400, "bad_audio_request", "X-VB-Channels must be 1")
        for name, field in (("X-VB-Device-Id", "device_id"), ("X-VB-Session-Id", "session_id")):
            value = headers.get(name, "")
            if not AUDIO_ID_RE.match(value):
                raise ApiError(400, "bad_audio_request", "%s must be 1-64 chars of [A-Za-z0-9._:-]" % name)
            info[field] = value
        seq = parse_int(headers.get("X-VB-Seq"))
        if seq is None:
            raise ApiError(400, "bad_audio_request", "X-VB-Seq must be a non-negative integer")
        info["seq"] = seq
        duration_ms = parse_int(headers.get("X-VB-Duration-Ms"))
        if duration_ms is None or duration_ms == 0:
            raise ApiError(400, "bad_audio_request", "X-VB-Duration-Ms must be a positive integer")
        if duration_ms > AUDIO_MAX_DURATION_MS:
            raise ApiError(413, "audio_too_large", "X-VB-Duration-Ms exceeds %d ms" % AUDIO_MAX_DURATION_MS)
        info["profile"] = profile
        info["duration_ms"] = duration_ms
        if "chunked" in headers.get("Transfer-Encoding", "").lower():
            raise ApiError(400, "bad_audio_request", "chunked upload is not supported; send Content-Length")
        if not headers.get("Content-Length", "").strip().isdigit():
            raise ApiError(400, "bad_audio_request", "Content-Length is required")
        length = int(headers["Content-Length"])
        if length <= 0:
            raise ApiError(400, "bad_audio_request", "audio payload is empty")
        if length > max_bytes:
            raise ApiError(413, "audio_too_large", "payload exceeds %d bytes for %s" % (max_bytes, profile))
        sample_count = None
        if headers.get("X-VB-Sample-Count") is not None:
            sample_count = parse_int(headers.get("X-VB-Sample-Count"))
            if (sample_count is None or sample_count < 1 or sample_count > sample_rate * 8 or
                    length != (sample_count + 1) // 2 or
                    duration_ms != sample_duration_ms(sample_count, sample_rate)):
                raise ApiError(400, "bad_audio_request", "invalid X-VB-Sample-Count, length or duration")
        else:
            # Compatibility with deployed P0 firmware: whole-byte audio without
            # the counted extension retains its original duration check.
            expected = sample_rate * duration_ms // 2000
            if abs(length - expected) > max(256, expected // 4):
                raise ApiError(400, "bad_audio_request", "Content-Length does not match X-VB-Duration-Ms")
        if quota_exceeded(info["device_id"], duration_ms):
            raise ApiError(429, "quota_exceeded", "daily audio quota exceeded")

        handler.connection.settimeout(env_float("VB_AUDIO_READ_TIMEOUT", 10.0))
        try:
            body = handler.rfile.read(length)
        except (socket.timeout, TimeoutError):
            raise ApiError(408, "audio_timeout", "request body was not received in time")
        body_consumed = True
        if len(body) != length:
            raise ApiError(400, "bad_audio_request", "audio payload was truncated")

        mark = time.time()
        if sample_count is not None and sample_count & 1 and body[-1] & 0x0F:
            raise ApiError(400, "bad_audio_request", "nonzero ADPCM padding nibble")
        pcm16, _ = ima_adpcm_decode(body)
        if sample_count is not None:
            pcm16 = pcm16[:sample_count * 2]
        timings["decode_ms"] = millis(time.time() - mark)

        mark = time.time()
        try:
            transcript, _, _ = transcribe(pcm16, sample_rate, 1, dict(info))
            transcript = clean_text(transcript, MAX_TRANSCRIPT)
            transcript = transcript.encode("utf-8")[:384].decode("utf-8", errors="ignore")
            if not transcript:
                raise AsrEmpty("empty transcript")
        except AsrTimeout as exc:
            raise ApiError(408, "audio_timeout", str(exc))
        except AsrEmpty as exc:
            raise ApiError(502, "asr_unavailable", "asr_empty: %s" % exc)
        except AsrError as exc:
            raise ApiError(502, "asr_unavailable", str(exc))
        finally:
            timings["asr_ms"] = millis(time.time() - mark)

        mark = time.time()
        try:
            answer = model_answer(transcript, device_id=info["device_id"], session_id=info["session_id"])
        except (urllib.error.URLError, TimeoutError, socket.timeout, RuntimeError,
                ValueError, KeyError, AttributeError, TypeError, IndexError) as exc:
            raise ApiError(502, "model_unavailable", "model request failed: %s" % type(exc).__name__)
        finally:
            timings["model_ms"] = millis(time.time() - mark)

        status = 200
        METRICS.inc("vb_requests_total", path="/v1/audio", status="200")
        METRICS.inc("vb_asr_total", result="ok")
        METRICS.observe("vb_asr_latency_seconds", timings["asr_ms"] / 1000.0)
        METRICS.observe("vb_model_latency_seconds", timings["model_ms"] / 1000.0)
        METRICS.add("vb_audio_seconds_total", duration_ms / 1000.0, profile=profile)
        json_response(handler, 200, {
            "version": PROTO_VERSION, "type": "voice_result",
            "session_id": info["session_id"], "seq": seq,
            "transcript": transcript, "answer": short_text(answer),
        })
    except ApiError as exc:
        status = exc.status
        error = exc.error
        METRICS.inc("vb_requests_total", path="/v1/audio", status=str(status))
        METRICS.inc("vb_failures_total", profile=info["profile"], error=error)
        if not body_consumed:
            drain_body(handler)
        json_response(handler, status, {"error": error, "detail": exc.detail})
    LOG.info("audio device=%s session=%s seq=%s profile=%s duration_ms=%s decode_ms=%s asr_ms=%s model_ms=%s status=%s error=%s",
             info["device_id"], info["session_id"], info["seq"], info["profile"], info["duration_ms"],
             timings.get("decode_ms", "-"), timings.get("asr_ms", "-"), timings.get("model_ms", "-"), status, error)


def handle_chat(handler):
    """POST /v1/chat: completed ASR text -> short answer (kept for QEMU regression and fallback)."""
    try:
        problem = device_auth_problem(handler.headers)
        if problem:
            raise ApiError(401, "unauthorized", problem)
        length = handler.headers.get("Content-Length", "0")
        if not length.isdigit() or int(length) <= 0 or int(length) > MAX_BODY:
            raise ApiError(400, "bad_request", "invalid body length")
        payload = json.loads(handler.rfile.read(int(length)).decode("utf-8"))
        seq = payload.get("seq")
        valid = (payload.get("version") == PROTO_VERSION and payload.get("type") == "chat"
                 and isinstance(payload.get("device_id"), str) and bool(AUDIO_ID_RE.match(payload["device_id"]))
                 and isinstance(payload.get("session_id"), str)
                 and isinstance(seq, int) and not isinstance(seq, bool) and seq >= 0
                 and isinstance(payload.get("text"), str)
                 and bool(payload["text"].strip()) and len(payload["text"].encode("utf-8")) <= MAX_TEXT)
        if not valid:
            raise ApiError(400, "bad_request", "invalid chat envelope")
        answer = model_answer(payload["text"], device_id=payload["device_id"], session_id=payload["session_id"])
        METRICS.inc("vb_requests_total", path="/v1/chat", status="200")
        json_response(handler, 200, {
            "version": PROTO_VERSION, "type": "chat_result",
            "session_id": payload["session_id"], "seq": seq, "answer": short_text(answer),
        })
    except ApiError as exc:
        METRICS.inc("vb_requests_total", path="/v1/chat", status=str(exc.status))
        json_response(handler, exc.status, {"error": exc.error, "detail": exc.detail})
    except (ValueError, UnicodeError, AttributeError, TypeError) as exc:
        METRICS.inc("vb_requests_total", path="/v1/chat", status="400")
        json_response(handler, 400, {"error": "bad_request", "detail": "invalid chat envelope"})
        LOG.info("chat rejected: %s", type(exc).__name__)
    except (urllib.error.URLError, TimeoutError, socket.timeout, RuntimeError) as exc:
        LOG.warning("model request failed: %s", exc)
        METRICS.inc("vb_requests_total", path="/v1/chat", status="502")
        json_response(handler, 502, {"error": "model_unavailable"})



# --------------------------------------------------------------------------- /v1/ws server
WS_AUDIO_HDR_FMT = "<BBHHH"
WS_AUDIO_HDR_LEN = 8
WS_AUDIO_TYPE_UPLINK = 0x01
WS_AUDIO_TYPE_DOWNLINK = 0x02
WS_AUDIO_FLAG_FIRST = 0x01
WS_AUDIO_FLAG_LAST = 0x02

_WS_REG_LOCK = threading.Lock()
_WS_DEVICES = {}  # device_id -> (sock, send_lock)


def ws_encode_server_frame(opcode, payload):
    """RFC 6455 server->client frame (unmasked)."""
    length = len(payload)
    header = bytes([0x80 | opcode])
    if length < 126:
        header += bytes([length])
    elif length < 65536:
        header += bytes([126]) + struct.pack(">H", length)
    else:
        header += bytes([127]) + struct.pack(">Q", length)
    return header + payload


def ws_send_json(sock, obj, send_lock=None):
    frame = ws_encode_server_frame(0x1, json.dumps(obj, ensure_ascii=False).encode("utf-8"))
    if send_lock is not None:
        with send_lock:
            sock.sendall(frame)
    else:
        sock.sendall(frame)


def ws_send_audio(sock, frame_type, flags, turn_id, seq, data, send_lock=None):
    hdr = struct.pack(WS_AUDIO_HDR_FMT, frame_type, flags, turn_id & 0xFFFF, seq & 0xFFFF, len(data))
    frame = ws_encode_server_frame(0x2, hdr + data)
    if send_lock is not None:
        with send_lock:
            sock.sendall(frame)
    else:
        sock.sendall(frame)


def notify_ws_device(device_id, payload):
    """Push a JSON notification (e.g. mail_notify) to a connected WS device."""
    with _WS_REG_LOCK:
        entry = _WS_DEVICES.get(device_id)
    if entry is None:
        return False
    sock, send_lock = entry
    try:
        ws_send_json(sock, payload, send_lock=send_lock)
        return True
    except OSError:
        return False


def _stream_adpcm_downlink(sock, send_lock, turn_id, adpcm_chunks, cancel_event):
    """Send a sequence of ADPCM chunks as WS binary frames, honoring cancel_event."""
    chunks = []
    seq = 0
    for chunk in adpcm_chunks:
        if cancel_event.is_set():
            raise TurnCanceled("downlink canceled")
        if not chunk:
            continue
        chunks.append(chunk)
        if len(chunks) == 2:
            flags = WS_AUDIO_FLAG_FIRST if seq == 0 else 0
            ws_send_audio(sock, WS_AUDIO_TYPE_DOWNLINK, flags, turn_id, seq, chunks.pop(0), send_lock=send_lock)
            seq += 1
    if cancel_event.is_set():
        raise TurnCanceled("downlink canceled")
    if chunks:
        flags = (WS_AUDIO_FLAG_FIRST if seq == 0 else 0) | WS_AUDIO_FLAG_LAST
        ws_send_audio(sock, WS_AUDIO_TYPE_DOWNLINK, flags, turn_id, seq, chunks[0], send_lock=send_lock)
        seq += 1
    return seq


def handle_ws(handler):
    """GET /v1/ws: RFC 6455 bidirectional streaming voice & mail endpoint."""
    problem = device_auth_problem(handler.headers)
    if problem:
        METRICS.inc("vb_requests_total", path="/v1/ws", status="401")
        json_response(handler, 401, {"error": "unauthorized", "detail": problem})
        return
    upgrade = handler.headers.get("Upgrade", "").lower()
    connection = handler.headers.get("Connection", "").lower()
    key = handler.headers.get("Sec-WebSocket-Key", "").strip()
    if upgrade != "websocket" or "upgrade" not in connection or not key:
        METRICS.inc("vb_requests_total", path="/v1/ws", status="400")
        json_response(handler, 400, {"error": "bad_ws_request", "detail": "missing WebSocket upgrade headers"})
        return

    accept = WsClient.accept_key(key)
    sock = handler.connection
    resp = (
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: %s\r\n\r\n" % accept
    ).encode("ascii")
    sock.sendall(resp)
    handler.close_connection = True
    METRICS.inc("vb_requests_total", path="/v1/ws", status="101")

    sock.settimeout(env_float("VB_WS_IDLE_TIMEOUT", 30.0))
    send_lock = threading.Lock()

    def read_exact(count):
        buf = b""
        while len(buf) < count:
            chunk = sock.recv(min(65536, count - len(buf)))
            if not chunk:
                raise WsError("connection closed")
            buf += chunk
        return buf

    session = {"device_id": "ws-device", "session_id": "ws-session", "sample_rate": 16000, "profile": "standard"}
    registered_device = None
    active_turn = None
    aborted_turns = set()
    running_lock = threading.Lock()
    running_turn = {"turn_id": None, "cancel": None, "thread": None}

    def cancel_running_turn(target_turn_id=None):
        with running_lock:
            rt_id = running_turn["turn_id"]
            ev = running_turn["cancel"]
            if ev is not None and (target_turn_id is None or rt_id == target_turn_id):
                ev.set()

    def run_voice_turn(turn_id, raw_adpcm, sample_count, channel, target, sess_snapshot, cancel_event):
        try:
            pcm16, _ = ima_adpcm_decode(raw_adpcm)
            sr = sess_snapshot["sample_rate"]
            if isinstance(sample_count, int) and 0 < sample_count * 2 <= len(pcm16):
                pcm16 = pcm16[:sample_count * 2]
            actual_samples = len(pcm16) // 2
            duration_ms = sample_duration_ms(actual_samples, sr) if actual_samples > 0 else 0

            if channel == "mail":
                mbox = get_mailbox_store()
                if mbox is None:
                    ws_send_json(sock, {"type": "error", "turn_id": turn_id, "error": "mailbox_disabled",
                                        "detail": "VB_MAILBOX_DB_PATH is not configured"}, send_lock=send_lock)
                    return
                transcript = ""
                if env_flag("VB_MAIL_ASR_ENABLED") or asr_mode() == "bailian":
                    try:
                        t_text, _, _ = transcribe(pcm16, sr, 1, dict(sess_snapshot))
                        transcript = clean_text(t_text, MAX_TRANSCRIPT)
                    except Exception:
                        transcript = ""
                try:
                    meta = mbox.save_outgoing_mail(
                        device_id=sess_snapshot["device_id"],
                        target=target,
                        adpcm_bytes=raw_adpcm,
                        sample_rate=sr,
                        sample_count=actual_samples,
                        duration_ms=duration_ms,
                        transcript=transcript,
                    )
                except MailboxError as exc:
                    ws_send_json(sock, {"type": "error", "turn_id": turn_id, "error": exc.code,
                                        "detail": exc.detail}, send_lock=send_lock)
                    return
                pushed = False
                wecom = get_wecom_adapter()
                if wecom.configured:
                    try:
                        to_users = mbox.resolve_target_wecom_users(sess_snapshot["device_id"], target)
                        mem = get_memory_store()
                        kid_label = mem.get_profile(sess_snapshot["device_id"]).get("child_name", "") if mem else ""
                        res = wecom.push_kid_mail_to_parent(
                            to_users, kid_label or sess_snapshot["device_id"], pcm16,
                            sample_rate=sr, transcript=transcript,
                        )
                        pushed = bool(res.get("pushed"))
                    except Exception as exc:
                        LOG.warning("wecom push failed: %s", exc)
                ws_send_json(sock, {
                    "type": "mail_sent",
                    "turn_id": turn_id,
                    "msg_id": meta["msg_id"],
                    "target": target,
                    "transcript": transcript,
                    "pushed": pushed,
                }, send_lock=send_lock)
                return

            if cancel_event.is_set():
                raise TurnCanceled("canceled before asr")
            try:
                transcript, _, _ = transcribe(pcm16, sr, 1, dict(sess_snapshot))
                transcript = clean_text(transcript, MAX_TRANSCRIPT)
                transcript = transcript.encode("utf-8")[:384].decode("utf-8", errors="ignore")
                if not transcript:
                    raise AsrEmpty("empty transcript")
            except (AsrError, AsrEmpty, AsrTimeout) as exc:
                if not cancel_event.is_set():
                    ws_send_json(sock, {"type": "error", "turn_id": turn_id, "error": "asr_unavailable",
                                        "detail": str(exc)}, send_lock=send_lock)
                return

            if cancel_event.is_set():
                raise TurnCanceled("canceled after asr")
            ws_send_json(sock, {"type": "asr_final", "turn_id": turn_id, "text": transcript}, send_lock=send_lock)

            try:
                adapter = build_ai_adapter()
                messages = _build_messages(transcript, device_id=sess_snapshot["device_id"])
                emit_deltas = env_flag("VB_WS_EMIT_LLM_DELTA")
                parts = []
                for delta in adapter.stream_reply(messages, cancel_event=cancel_event):
                    if cancel_event.is_set():
                        raise TurnCanceled("canceled during llm")
                    parts.append(delta)
                    if emit_deltas:
                        ws_send_json(sock, {"type": "llm_delta", "turn_id": turn_id, "text": delta},
                                     send_lock=send_lock)
                answer = short_text("".join(parts))
                if not answer:
                    raise RuntimeError("empty model answer")
            except TurnCanceled:
                raise
            except Exception as exc:
                if not cancel_event.is_set():
                    ws_send_json(sock, {"type": "error", "turn_id": turn_id, "error": "model_unavailable",
                                        "detail": type(exc).__name__}, send_lock=send_lock)
                return

            if cancel_event.is_set():
                raise TurnCanceled("canceled after llm")
            ws_send_json(sock, {"type": "llm_final", "turn_id": turn_id, "text": answer}, send_lock=send_lock)

            try:
                mem = get_memory_store()
                if mem is not None:
                    max_turns = int(env_float("VB_MEMORY_MAX_TURNS", 40))
                    mem.record_turn(sess_snapshot["device_id"], sess_snapshot["session_id"],
                                    transcript, answer, max_turns=max_turns)
            except Exception as exc:
                LOG.warning("memory write failed in ws turn: %s", exc)

            if cancel_event.is_set():
                raise TurnCanceled("canceled before tts")
            ws_send_json(sock, {"type": "tts_start", "turn_id": turn_id, "codec": "ima_adpcm",
                                "sample_rate": sr}, send_lock=send_lock)
            try:
                tts = build_tts_adapter(WsClient)
                pcm_stream = tts.synthesize_pcm16_stream(answer, sr, cancel_event=cancel_event)
                adpcm_chunks = pcm16_to_adpcm_chunks(pcm_stream, sr, chunk_ms=200, cancel_event=cancel_event)
                _stream_adpcm_downlink(sock, send_lock, turn_id, adpcm_chunks, cancel_event)
            except TurnCanceled:
                raise
            except (TtsError, WsError, OSError) as exc:
                if not cancel_event.is_set():
                    ws_send_json(sock, {"type": "error", "turn_id": turn_id, "error": "tts_unavailable",
                                        "detail": str(exc)}, send_lock=send_lock)
                return

            if cancel_event.is_set():
                raise TurnCanceled("canceled before tts_end")
            ws_send_json(sock, {"type": "tts_end", "turn_id": turn_id}, send_lock=send_lock)
        except (TurnCanceled, OSError):
            pass
        except Exception as exc:
            LOG.exception("ws voice turn failed (turn_id=%s): %s", turn_id, exc)
            if not cancel_event.is_set():
                try:
                    ws_send_json(sock, {"type": "error", "turn_id": turn_id, "error": "internal_error",
                                        "detail": type(exc).__name__}, send_lock=send_lock)
                except OSError:
                    pass

    def run_mail_play(turn_id, sess_snapshot, cancel_event):
        try:
            mbox = get_mailbox_store()
            if mbox is None:
                ws_send_json(sock, {"type": "error", "turn_id": turn_id, "error": "mailbox_disabled",
                                    "detail": "VB_MAILBOX_DB_PATH is not configured"}, send_lock=send_lock)
                return
            msg_meta = mbox.get_next_unread(sess_snapshot["device_id"])
            if msg_meta is None:
                ws_send_json(sock, {"type": "mail_empty", "turn_id": turn_id}, send_lock=send_lock)
                return
            audio = mbox.read_audio(msg_meta["msg_id"])
            if audio is None or not audio["adpcm"]:
                mbox.mark_read(msg_meta["msg_id"])
                ws_send_json(sock, {"type": "mail_empty", "turn_id": turn_id}, send_lock=send_lock)
                return
            sr = audio["sample_rate"]
            adpcm = audio["adpcm"]
            chunk_bytes = max(160, (sr * 200) // 2000)
            ws_send_json(sock, {
                "type": "tts_start",
                "turn_id": turn_id,
                "codec": "ima_adpcm",
                "sample_rate": sr,
                "channel": "mail",
                "msg_id": msg_meta["msg_id"],
                "sender": msg_meta["sender"],
            }, send_lock=send_lock)
            chunks = [adpcm[i:i + chunk_bytes] for i in range(0, len(adpcm), chunk_bytes)]
            _stream_adpcm_downlink(sock, send_lock, turn_id, chunks, cancel_event)
            if not cancel_event.is_set():
                mbox.mark_read(msg_meta["msg_id"])
                ws_send_json(sock, {"type": "tts_end", "turn_id": turn_id, "msg_id": msg_meta["msg_id"]},
                             send_lock=send_lock)
        except (TurnCanceled, OSError):
            pass
        except Exception as exc:
            LOG.exception("ws mail_play failed (turn_id=%s): %s", turn_id, exc)
            if not cancel_event.is_set():
                try:
                    ws_send_json(sock, {"type": "error", "turn_id": turn_id, "error": "internal_error",
                                        "detail": type(exc).__name__}, send_lock=send_lock)
                except OSError:
                    pass

    try:
        while True:
            fin, opcode, payload = WsClient.read_frame(read_exact)
            if opcode == 0x8:
                try:
                    with send_lock:
                        sock.sendall(ws_encode_server_frame(0x8, b""))
                except OSError:
                    pass
                break
            if opcode == 0x9:
                with send_lock:
                    sock.sendall(ws_encode_server_frame(0xA, payload))
                continue
            if opcode == 0xA:
                continue

            if opcode == 0x1:
                try:
                    msg = json.loads(payload.decode("utf-8"))
                except (UnicodeDecodeError, json.JSONDecodeError):
                    ws_send_json(sock, {"type": "error", "turn_id": 0, "error": "bad_json", "detail": "invalid JSON"},
                                 send_lock=send_lock)
                    continue
                mtype = msg.get("type", "")
                if mtype == "hello":
                    dev_id = str(msg.get("device_id", session["device_id"])).strip()
                    if not AUDIO_ID_RE.match(dev_id):
                        ws_send_json(sock, {"type": "error", "turn_id": 0, "error": "bad_request",
                                            "detail": "invalid device_id"}, send_lock=send_lock)
                        continue
                    session["device_id"] = dev_id
                    session["session_id"] = str(msg.get("session_id", session["session_id"]))[:64]
                    sr = parse_int(str(msg.get("sample_rate", 16000)))
                    if sr in (8000, 16000):
                        session["sample_rate"] = sr
                    session["profile"] = "low_cost" if session["sample_rate"] == 8000 else "standard"
                    with _WS_REG_LOCK:
                        if registered_device and registered_device != session["device_id"]:
                            _WS_DEVICES.pop(registered_device, None)
                        registered_device = session["device_id"]
                        _WS_DEVICES[registered_device] = (sock, send_lock)
                    ws_send_json(sock, {"type": "hello_ack", "version": PROTO_VERSION,
                                        "session_id": session["session_id"]}, send_lock=send_lock)
                    mbox = get_mailbox_store()
                    if mbox is not None:
                        unread = mbox.list_unread(session["device_id"])
                        if unread:
                            ws_send_json(sock, {
                                "type": "mail_notify",
                                "unread_count": len(unread),
                                "msg_id": unread[0]["msg_id"],
                                "sender": unread[0]["sender"],
                                "transcript": unread[0]["transcript"],
                            }, send_lock=send_lock)
                elif mtype == "utterance_start":
                    cancel_running_turn()
                    turn_id = int(msg.get("turn_id", 0)) & 0xFFFF
                    sr = parse_int(str(msg.get("sample_rate", session["sample_rate"])))
                    if sr in (8000, 16000):
                        session["sample_rate"] = sr
                        session["profile"] = "low_cost" if sr == 8000 else "standard"
                    channel = str(msg.get("channel", "chat")).strip().lower() or "chat"
                    target = str(msg.get("target", "family")).strip()[:32] or "family"
                    if channel == "mail":
                        max_ms = int(env_float("VB_MAIL_MAX_DURATION_MS", 60000))
                        max_bytes = (session["sample_rate"] * max_ms) // 2000 + 2048
                    else:
                        max_bytes = AUDIO_PROFILES[session["profile"]][1]
                    active_turn = {
                        "turn_id": turn_id,
                        "adpcm": bytearray(),
                        "chunks": 0,
                        "channel": channel,
                        "target": target,
                        "max_bytes": max_bytes,
                    }
                elif mtype == "barge_in":
                    turn_id = int(msg.get("turn_id", 0)) & 0xFFFF
                    aborted_turns.add(turn_id)
                    if active_turn is not None and active_turn["turn_id"] == turn_id:
                        active_turn = None
                    cancel_running_turn(turn_id if turn_id != 0 else None)
                    ws_send_json(sock, {"type": "turn_aborted", "turn_id": turn_id}, send_lock=send_lock)
                elif mtype == "utterance_end":
                    turn_id = int(msg.get("turn_id", 0)) & 0xFFFF
                    if turn_id in aborted_turns:
                        ws_send_json(sock, {"type": "turn_aborted", "turn_id": turn_id}, send_lock=send_lock)
                        continue
                    if active_turn is None or active_turn["turn_id"] != turn_id:
                        ws_send_json(sock, {"type": "error", "turn_id": turn_id, "error": "bad_turn",
                                            "detail": "no active turn"}, send_lock=send_lock)
                        continue
                    raw_adpcm = bytes(active_turn["adpcm"])
                    channel = active_turn["channel"]
                    target = active_turn["target"]
                    active_turn = None
                    if not raw_adpcm:
                        ws_send_json(sock, {"type": "error", "turn_id": turn_id, "error": "empty_audio",
                                            "detail": "no audio chunks received"}, send_lock=send_lock)
                        continue
                    cancel_running_turn()
                    cancel_ev = threading.Event()
                    worker = threading.Thread(
                        target=run_voice_turn,
                        args=(turn_id, raw_adpcm, msg.get("sample_count"), channel, target, dict(session), cancel_ev),
                        daemon=True,
                    )
                    with running_lock:
                        running_turn["turn_id"] = turn_id
                        running_turn["cancel"] = cancel_ev
                        running_turn["thread"] = worker
                    worker.start()
                elif mtype == "mail_play":
                    turn_id = int(msg.get("turn_id", 0)) & 0xFFFF
                    cancel_running_turn()
                    cancel_ev = threading.Event()
                    worker = threading.Thread(
                        target=run_mail_play,
                        args=(turn_id, dict(session), cancel_ev),
                        daemon=True,
                    )
                    with running_lock:
                        running_turn["turn_id"] = turn_id
                        running_turn["cancel"] = cancel_ev
                        running_turn["thread"] = worker
                    worker.start()
                else:
                    ws_send_json(sock, {"type": "error", "turn_id": 0, "error": "unknown_type",
                                        "detail": str(mtype)}, send_lock=send_lock)
            elif opcode == 0x2:
                if len(payload) < WS_AUDIO_HDR_LEN:
                    ws_send_json(sock, {"type": "error", "turn_id": 0, "error": "bad_binary",
                                        "detail": "short audio header"}, send_lock=send_lock)
                    continue
                frame_type, flags, turn_id, seq, payload_len = struct.unpack(WS_AUDIO_HDR_FMT, payload[:WS_AUDIO_HDR_LEN])
                if frame_type != WS_AUDIO_TYPE_UPLINK or WS_AUDIO_HDR_LEN + payload_len > len(payload):
                    ws_send_json(sock, {"type": "error", "turn_id": turn_id, "error": "bad_binary",
                                        "detail": "invalid audio frame"}, send_lock=send_lock)
                    continue
                if turn_id in aborted_turns:
                    continue
                if active_turn is not None and active_turn["turn_id"] == turn_id:
                    if len(active_turn["adpcm"]) + payload_len > active_turn["max_bytes"]:
                        aborted_turns.add(turn_id)
                        active_turn = None
                        ws_send_json(sock, {"type": "error", "turn_id": turn_id, "error": "audio_too_large",
                                            "detail": "uplink audio exceeds limit"}, send_lock=send_lock)
                        continue
                    active_turn["adpcm"].extend(payload[WS_AUDIO_HDR_LEN:WS_AUDIO_HDR_LEN + payload_len])
                    active_turn["chunks"] += 1
    except (WsError, OSError, TimeoutError, socket.timeout):
        pass
    finally:
        cancel_running_turn()
        with running_lock:
            th = running_turn["thread"]
        if th is not None and th.is_alive():
            th.join(timeout=1.0)
        if registered_device:
            with _WS_REG_LOCK:
                if _WS_DEVICES.get(registered_device, (None, None))[0] is sock:
                    _WS_DEVICES.pop(registered_device, None)


# --------------------------------------------------------------------------- Memory & Mail HTTP
def _admin_authorized(headers):
    return bearer_matches(headers.get("Authorization", ""), os.environ.get("VB_ADMIN_TOKEN", ""))


def _read_json_body(handler, max_bytes=16384):
    length = handler.headers.get("Content-Length", "0").strip()
    if not length.isdigit() or int(length) <= 0 or int(length) > max_bytes:
        raise ApiError(400, "bad_request", "invalid body length")
    try:
        return json.loads(handler.rfile.read(int(length)).decode("utf-8"))
    except (ValueError, UnicodeError):
        raise ApiError(400, "bad_request", "invalid JSON")


def handle_memory_get(handler, device_id):
    if not _admin_authorized(handler.headers):
        json_response(handler, 404, {"error": "not_found"})
        return
    mem = get_memory_store()
    if mem is None:
        json_response(handler, 503, {"error": "memory_disabled"})
        return
    json_response(handler, 200, mem.get_memory(device_id))


def handle_memory_put(handler, device_id):
    if not _admin_authorized(handler.headers):
        json_response(handler, 404, {"error": "not_found"})
        return
    mem = get_memory_store()
    if mem is None:
        json_response(handler, 503, {"error": "memory_disabled"})
        return
    try:
        payload = _read_json_body(handler)
        prof = mem.update_profile(
            device_id,
            child_name=payload.get("child_name"),
            preferences=payload.get("preferences"),
            summary=payload.get("summary"),
        )
        json_response(handler, 200, {"profile": prof})
    except ValueError as exc:
        json_response(handler, 400, {"error": "bad_request", "detail": str(exc)})
    except ApiError as exc:
        json_response(handler, exc.status, {"error": exc.error, "detail": exc.detail})


def handle_memory_delete(handler, device_id):
    if not _admin_authorized(handler.headers):
        json_response(handler, 404, {"error": "not_found"})
        return
    mem = get_memory_store()
    if mem is None:
        json_response(handler, 503, {"error": "memory_disabled"})
        return
    mem.clear_memory(device_id)
    json_response(handler, 200, {"cleared": True, "device_id": device_id})


def handle_mail_family_post(handler):
    if not _admin_authorized(handler.headers):
        json_response(handler, 404, {"error": "not_found"})
        return
    mbox = get_mailbox_store()
    if mbox is None:
        json_response(handler, 503, {"error": "mailbox_disabled"})
        return
    try:
        payload = _read_json_body(handler)
        device_id = str(payload.get("device_id", "")).strip()
        member_id = str(payload.get("member_id", "")).strip()
        wecom_userid = str(payload.get("wecom_userid", "")).strip()
        if not AUDIO_ID_RE.match(device_id) or not AUDIO_ID_RE.match(member_id):
            raise ApiError(400, "bad_request", "device_id and member_id must be 1-64 chars of [A-Za-z0-9._:-]")
        if wecom_userid and not WECOM_USERID_RE.match(wecom_userid):
            raise ApiError(400, "bad_request", "wecom_userid must be 1-64 chars of [A-Za-z0-9._@:-]")
        members = mbox.bind_family_member(
            device_id=device_id,
            member_id=member_id,
            role=str(payload.get("role", "parent")),
            display_name=str(payload.get("display_name", member_id)),
            wecom_userid=wecom_userid,
            allowed=bool(payload.get("allowed", True)),
        )
        json_response(handler, 200, {"device_id": device_id, "members": members})
    except ApiError as exc:
        json_response(handler, exc.status, {"error": exc.error, "detail": exc.detail})


def handle_mail_unread(handler):
    problem = device_auth_problem(handler.headers)
    if problem:
        json_response(handler, 401, {"error": "unauthorized", "detail": problem})
        return
    mbox = get_mailbox_store()
    if mbox is None:
        json_response(handler, 503, {"error": "mailbox_disabled"})
        return
    device_id = handler.headers.get("X-VB-Device-Id", "").strip()
    if not AUDIO_ID_RE.match(device_id):
        json_response(handler, 400, {"error": "bad_request", "detail": "X-VB-Device-Id is required"})
        return
    unread = mbox.list_unread(device_id)
    json_response(handler, 200, {
        "version": PROTO_VERSION,
        "type": "mail_unread",
        "unread_count": len(unread),
        "messages": unread,
    })


def handle_mail_audio_get(handler, msg_id):
    problem = device_auth_problem(handler.headers)
    if problem:
        json_response(handler, 401, {"error": "unauthorized", "detail": problem})
        return
    mbox = get_mailbox_store()
    if mbox is None:
        json_response(handler, 503, {"error": "mailbox_disabled"})
        return
    device_id = handler.headers.get("X-VB-Device-Id", "").strip()
    if not AUDIO_ID_RE.match(device_id):
        json_response(handler, 400, {"error": "bad_request", "detail": "X-VB-Device-Id is required"})
        return
    meta = mbox.get_message_meta(msg_id)
    if meta is None:
        json_response(handler, 404, {"error": "not_found"})
        return
    if meta["device_id"] != device_id:
        json_response(handler, 403, {"error": "forbidden"})
        return
    audio = mbox.read_audio(msg_id)
    if audio is None:
        json_response(handler, 404, {"error": "not_found"})
        return
    data = audio["adpcm"]
    handler.send_response(200)
    handler.send_header("Content-Type", "application/octet-stream")
    handler.send_header("X-VB-Codec", "ima_adpcm")
    handler.send_header("X-VB-Sample-Rate", str(audio["sample_rate"]))
    handler.send_header("X-VB-Sample-Count", str(audio["sample_count"]))
    handler.send_header("X-VB-Duration-Ms", str(audio["duration_ms"]))
    handler.send_header("Content-Length", str(len(data)))
    handler.end_headers()
    handler.wfile.write(data)


def handle_mail_ack(handler, msg_id):
    problem = device_auth_problem(handler.headers)
    if problem:
        json_response(handler, 401, {"error": "unauthorized", "detail": problem})
        return
    mbox = get_mailbox_store()
    if mbox is None:
        json_response(handler, 503, {"error": "mailbox_disabled"})
        return
    device_id = handler.headers.get("X-VB-Device-Id", "").strip()
    if not AUDIO_ID_RE.match(device_id):
        json_response(handler, 400, {"error": "bad_request", "detail": "X-VB-Device-Id is required"})
        return
    meta = mbox.get_message_meta(msg_id)
    if meta is None:
        json_response(handler, 404, {"error": "not_found"})
        return
    if meta["device_id"] != device_id:
        json_response(handler, 403, {"error": "forbidden"})
        return
    ok = mbox.mark_read(msg_id)
    if not ok:
        json_response(handler, 404, {"error": "not_found"})
        return
    json_response(handler, 200, {"ok": True, "msg_id": msg_id})


def handle_wecom_get(handler):
    qs = urllib.parse.parse_qs(urllib.parse.urlsplit(handler.path).query)
    wecom = get_wecom_adapter()
    sig = (qs.get("msg_signature") or [""])[0]
    ts = (qs.get("timestamp") or [""])[0]
    nonce = (qs.get("nonce") or [""])[0]
    echostr = (qs.get("echostr") or [""])[0]
    if not verify_wecom_signature(wecom.callback_token, ts, nonce, sig, echostr):
        json_response(handler, 403, {"error": "invalid_signature"})
        return
    data = echostr.encode("utf-8")
    handler.send_response(200)
    handler.send_header("Content-Type", "text/plain; charset=utf-8")
    handler.send_header("Content-Length", str(len(data)))
    handler.end_headers()
    handler.wfile.write(data)


def handle_wecom_post(handler):
    mbox = get_mailbox_store()
    if mbox is None:
        json_response(handler, 503, {"error": "mailbox_disabled"})
        return
    wecom = get_wecom_adapter()
    if not wecom.callback_token:
        json_response(handler, 503, {"error": "wecom_not_configured", "detail": "VB_WECOM_CALLBACK_TOKEN is not set"})
        return
    qs = urllib.parse.parse_qs(urllib.parse.urlsplit(handler.path).query)
    sig = (qs.get("msg_signature") or [""])[0]
    ts = (qs.get("timestamp") or [""])[0]
    nonce = (qs.get("nonce") or [""])[0]
    if not verify_wecom_signature(wecom.callback_token, ts, nonce, sig):
        json_response(handler, 403, {"error": "invalid_signature"})
        return
    length = handler.headers.get("Content-Length", "0").strip()
    if not length.isdigit() or int(length) <= 0 or int(length) > 65536:
        json_response(handler, 400, {"error": "bad_request", "detail": "invalid xml body length"})
        return
    xml_bytes = handler.rfile.read(int(length))
    try:
        tts = build_tts_adapter(WsClient)
        result = wecom.handle_callback_xml(
            xml_bytes,
            mailbox_store=mbox,
            tts_adapter=tts,
            notify_device=notify_ws_device,
        )
        json_response(handler, 200, result)
    except WeComError as exc:
        code = 403 if str(exc) in ("unauthorized_sender", "invalid_corp_id") else 400
        json_response(handler, code, {"error": "wecom_error", "detail": str(exc)})


class Handler(BaseHTTPRequestHandler):
    server_version = SERVER_VERSION
    sys_version = ""

    def do_GET(self):
        path = self.path.split("?", 1)[0]
        if path == "/healthz":
            json_response(self, 200, {"ok": True, "service": "voice-buddy-gateway"})
        elif path == "/metrics":
            self.serve_metrics()
        elif path == "/v1/ws":
            handle_ws(self)
        elif path.startswith("/v1/memory/"):
            handle_memory_get(self, path[len("/v1/memory/"):].strip("/"))
        elif path == "/v1/mail/unread":
            handle_mail_unread(self)
        elif path.startswith("/v1/mail/") and path.endswith("/audio"):
            msg_id = path[len("/v1/mail/"):-len("/audio")].strip("/")
            handle_mail_audio_get(self, msg_id)
        elif path == "/v1/wechat/wecom/callback":
            handle_wecom_get(self)
        else:
            json_response(self, 404, {"error": "not_found"})

    def serve_metrics(self):
        # The public reverse proxy forwards every /voice-buddy/* path here, so
        # metrics stay hidden unless the admin token is configured and presented.
        if not bearer_matches(self.headers.get("Authorization", ""), os.environ.get("VB_ADMIN_TOKEN", "")):
            json_response(self, 404, {"error": "not_found"})
            return
        data = METRICS.render().encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/plain; version=0.0.4; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_POST(self):
        path = self.path.split("?", 1)[0].rstrip("/")
        if path == "/v1/chat":
            handle_chat(self)
        elif path == "/v1/audio":
            handle_audio(self)
        elif path == "/v1/mail/family":
            handle_mail_family_post(self)
        elif path.startswith("/v1/mail/") and path.endswith("/ack"):
            msg_id = path[len("/v1/mail/"):-len("/ack")].strip("/")
            handle_mail_ack(self, msg_id)
        elif path == "/v1/wechat/wecom/callback":
            handle_wecom_post(self)
        else:
            json_response(self, 404, {"error": "not_found"})

    def do_PUT(self):
        path = self.path.split("?", 1)[0].rstrip("/")
        if path.startswith("/v1/memory/"):
            handle_memory_put(self, path[len("/v1/memory/"):].strip("/"))
        else:
            json_response(self, 404, {"error": "not_found"})

    def do_DELETE(self):
        path = self.path.split("?", 1)[0].rstrip("/")
        if path.startswith("/v1/memory/"):
            handle_memory_delete(self, path[len("/v1/memory/"):].strip("/"))
        else:
            json_response(self, 404, {"error": "not_found"})

    def log_message(self, fmt, *args):
        LOG.debug("%s %s", self.address_string(), fmt % args)


def main():
    logging.basicConfig(level=os.environ.get("VB_LOG_LEVEL", "INFO"), format="%(asctime)s %(levelname)s %(message)s")
    host = os.environ.get("VB_GATEWAY_HOST", "127.0.0.1")
    port = int(os.environ.get("VB_GATEWAY_PORT", "18082"))
    mode = asr_mode()
    if mode == "stub":
        LOG.warning("VB_ASR_MODE is stub: /v1/audio returns a fixed transcript (set VB_ASR_MODE=bailian for real ASR)")
    if not os.environ.get("VB_DEVICE_TOKEN"):
        LOG.warning("VB_DEVICE_TOKEN is not set: device endpoints are %s",
                    "closed (VB_REQUIRE_DEVICE_TOKEN)" if env_flag("VB_REQUIRE_DEVICE_TOKEN") else "ANONYMOUS")
    server = ThreadingHTTPServer((host, port), Handler)
    # The public endpoint is provided by the reverse proxy; keep the gateway on
    # loopback so the device has one stable public URL while the application
    # port is not exposed as a second public interface.
    LOG.info("listening on %s:%d model_mode=%s asr_mode=%s tts_mode=%s", host, port,
             os.environ.get("VB_MODEL_MODE", "echo"), mode, os.environ.get("VB_TTS_MODE", "stub"))
    try:
        server.serve_forever()
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
