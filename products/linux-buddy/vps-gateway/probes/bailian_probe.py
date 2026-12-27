#!/usr/bin/env python3
"""Live probes against Alibaba Bailian via the generic dashscope domain.

Verified 2026-12-27 with a pay-as-you-grade key (sk-ws-...), zero account balance:
LLM streaming, duplex streaming ASR, one-shot ASR and duplex streaming TTS all
succeed. The workspace-specific domain (ws-<id>.cn-beijing.maas.aliyuncs.com)
returned 403 Endpoint.AccessDenied for every model call, so everything here
goes through dashscope.aliyuncs.com.

Usage:
    pip install websocket-client
    python -I bailian_probe.py <key-file> [llm|tts|asr|all]

The key is read from the first line of <key-file> (keep it outside the repo) and
is never printed. Only free-quota models are called.
"""
import json
import os
import re
import ssl
import sys
import tempfile
import time
import urllib.error
import urllib.request
import uuid

import websocket

KEY_FILE = sys.argv[1]
WHAT = sys.argv[2] if len(sys.argv) > 2 else "all"
KEY = open(KEY_FILE, encoding="utf-8").read().strip().splitlines()[0].strip()
AUTH = {"Authorization": "Bearer " + KEY}
BASE = "https://dashscope.aliyuncs.com/compatible-mode/v1"
WS_URL = "wss://dashscope.aliyuncs.com/api-ws/v1/inference"
RATE = 16000
TEXT = "你好呀，我是你的小伙伴。今天想聊点什么？"
PCM_PATH = os.path.join(tempfile.gettempdir(), "vb_probe_tts.pcm")
CTX = ssl.create_default_context()
MASK = re.compile(r"sk-[A-Za-z0-9._-]{6,}")

sys.stdout.reconfigure(encoding="utf-8", errors="replace")


def P(*parts):
    print(MASK.sub(lambda m: m.group(0)[:9] + "****", " ".join(str(p) for p in parts)), flush=True)


def J(obj):
    return MASK.sub(lambda m: m.group(0)[:9] + "****", json.dumps(obj, ensure_ascii=False))


# ---------- LLM (OpenAI-compatible, SSE) ----------
def chat_stream(model, tools=None, prompt="给我讲一个两句的小笑话", thinking=False):
    body = {"model": model,
            "messages": [{"role": "system", "content": "你是6岁孩子的语音伙伴，用一句话回答。"},
                         {"role": "user", "content": prompt}],
            "stream": True, "stream_options": {"include_usage": True}, "max_tokens": 80,
            "enable_thinking": thinking}
    if tools:
        body["tools"] = tools
        body["tool_choice"] = "auto"
    req = urllib.request.Request(BASE + "/chat/completions", data=json.dumps(body).encode("utf-8"),
                                 headers=dict(AUTH, **{"Content-Type": "application/json"}))
    t0 = time.time()
    first = None
    text = ""
    reasoning = 0
    tool_names = []
    usage = None
    try:
        with urllib.request.urlopen(req, timeout=40) as r:
            for raw in r:
                line = raw.decode("utf-8", "replace").strip()
                if not line.startswith("data:") or line[5:].strip() == "[DONE]":
                    continue
                try:
                    ev = json.loads(line[5:].strip())
                except ValueError:
                    continue
                if ev.get("usage"):
                    usage = ev["usage"]
                for ch in ev.get("choices") or []:
                    delta = ch.get("delta") or {}
                    if delta.get("reasoning_content"):
                        reasoning += 1
                    if delta.get("content"):
                        if first is None:
                            first = time.time() - t0
                        text += delta["content"]
                    for tc in delta.get("tool_calls") or []:
                        name = (tc.get("function") or {}).get("name")
                        if name:
                            tool_names.append(name)
        return {"status": 200, "ttft_ms": None if first is None else int(first * 1000),
                "total_ms": int((time.time() - t0) * 1000), "text": text[:60],
                "reasoning_deltas": reasoning, "tool_calls": tool_names, "usage": usage}
    except urllib.error.HTTPError as e:
        return {"status": e.code, "error": e.read()[:300].decode("utf-8", "replace")}


def probe_llm():
    P("=== LLM stream ===")
    P("qwen3.8-flash thinking=false:", J(chat_stream("qwen3.8-flash")))
    tools = [{"type": "function", "function": {"name": "get_weather", "description": "查询城市当前天气",
              "parameters": {"type": "object", "properties": {"city": {"type": "string"}}, "required": ["city"]}}}]
    P("qwen3.8-flash tools:", J(chat_stream("qwen3.8-flash", tools, "北京今天天气怎么样？")))
    P("qwen3.8-flash thinking=true :", J(chat_stream("qwen3.8-flash", thinking=True)))


# ---------- speech (DashScope WebSocket task protocol) ----------
def ws_task(model, task, function, parameters, plan):
    """run-task -> task-started -> plan -> finish-task -> collect until task-finished/failed.

    plan: list of ("text", str) sent as continue-task, or ("bin", bytes) sent as binary frames.
    Returns timings, event counts, sentence payloads, usage and the joined binary payload.
    """
    tid = uuid.uuid4().hex
    t0 = time.time()
    ws = websocket.create_connection(WS_URL, header=["Authorization: Bearer " + KEY, "user-agent: vb-probe/0.1"],
                                     sslopt={"context": CTX}, timeout=45)
    conn_ms = int((time.time() - t0) * 1000)

    def act(action, payload):
        return json.dumps({"header": {"action": action, "task_id": tid, "streaming": "duplex"},
                           "payload": payload})

    ws.send(act("run-task", {"task_group": "audio", "task": task, "function": function, "model": model,
                             "parameters": parameters, "input": {}}))
    name = None
    ev = None
    while name not in ("task-started", "task-failed", "error"):
        msg = ws.recv()
        if isinstance(msg, (bytes, bytearray)):
            continue
        ev = json.loads(msg)
        name = ev.get("header", {}).get("event", ev.get("type"))
    started_ms = int((time.time() - t0) * 1000)
    if name != "task-started":
        ws.close()
        return {"model": model, "conn_ms": conn_ms, "failed": ev.get("header") or ev}

    t1 = time.time()
    first_bin = None
    for kind, data in plan:
        if kind == "text":
            ws.send(act("continue-task", {"input": {"text": data}}))
        else:
            ws.send_binary(data)
            time.sleep(0.02)
    ws.send(act("finish-task", {"input": {}}))
    kinds = {}
    outputs = []
    binary = []
    usage = None
    failed = None
    while True:
        try:
            msg = ws.recv()
        except websocket.WebSocketTimeoutException:
            kinds["timeout"] = 1
            break
        if isinstance(msg, (bytes, bytearray)):
            if first_bin is None:
                first_bin = time.time() - t1
            binary.append(bytes(msg))
            continue
        ev = json.loads(msg)
        header = ev.get("header", {})
        name = header.get("event", ev.get("type"))
        kinds[name] = kinds.get(name, 0) + 1
        if name == "result-generated":
            outputs.append((ev.get("payload") or {}).get("output", {}))
        elif name == "task-finished":
            usage = (ev.get("payload") or {}).get("usage")
            break
        elif name == "task-failed":
            failed = header
            break
    ws.close()
    return {"model": model, "conn_ms": conn_ms, "started_ms": started_ms,
            "first_binary_ms": None if first_bin is None else int(first_bin * 1000),
            "binary_bytes": sum(len(b) for b in binary), "events": kinds, "outputs": outputs,
            "usage": usage, "failed": failed, "binary": b"".join(binary)}


def probe_tts():
    P("=== TTS (duplex) ===")
    r = ws_task("qwen-audio-3.1-tts-flash", "tts", "SpeechSynthesizer",
                {"text_type": "PlainText", "voice": "longanhuan_v3.1", "format": "pcm", "sample_rate": RATE,
                 "volume": 50, "rate": 1, "pitch": 1}, [("text", TEXT)])
    audio = r.pop("binary", b"")
    r["outputs"] = [{"type": o.get("type"), "text": (o.get("original_text") or "")[:20]} for o in r.pop("outputs")]
    r["seconds_at_%d_hz" % RATE] = round(len(audio) / 2 / RATE, 2)
    P(J(r))
    if audio:
        with open(PCM_PATH, "wb") as f:
            f.write(audio)
        P("saved pcm ->", PCM_PATH, len(audio), "bytes")


def probe_asr():
    if not (os.path.exists(PCM_PATH) and os.path.getsize(PCM_PATH) > RATE):
        P("(skipped ASR: run tts first)")
        return
    with open(PCM_PATH, "rb") as f:
        pcm = f.read()
    data = pcm + b"\x00" * (RATE * 2)  # 1 s trailing silence
    plan = [("bin", data[i:i + 3200]) for i in range(0, len(data), 3200)]  # 100 ms frames
    for label, model in (("streaming", "qwen-audio-3.1-asr-flash-streaming"), ("one-shot", "qwen-audio-3.1-asr-flash-message")):
        P("=== ASR (%s) ===" % label)
        r = ws_task(model, "asr", "recognition", {"format": "pcm", "sample_rate": RATE}, plan)
        r.pop("binary", None)
        sents = [(o.get("sentence") or {}).get("text") for o in r.pop("outputs")]
        r["final_text"] = next((t for t in reversed(sents) if t), "")
        P(J(r))


if __name__ == "__main__":
    steps = {"llm": probe_llm, "tts": probe_tts, "asr": probe_asr}
    for step in (steps if WHAT == "all" else [WHAT]):
        try:
            steps[step]()
        except Exception as exc:  # noqa: BLE001 - a probe must report, not crash
            P("step %s crashed: %s: %s" % (step, type(exc).__name__, exc))
