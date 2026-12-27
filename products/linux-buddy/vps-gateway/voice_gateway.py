#!/usr/bin/env python3
"""Small voice-buddy VPS text gateway.

The service intentionally keeps the device contract independent from the model
provider. It accepts a completed ASR question and returns one short answer.
Audio streaming, TTS and long-term memory are separate milestones.
"""
import json
import logging
import os
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

LOG = logging.getLogger("voice-buddy-gateway")
MAX_BODY = 4096
MAX_TEXT = 192
PROTO_VERSION = 1


def json_response(handler, status, payload):
    data = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    handler.send_response(status)
    handler.send_header("Content-Type", "application/json; charset=utf-8")
    handler.send_header("Content-Length", str(len(data)))
    handler.end_headers()
    handler.wfile.write(data)


def short_text(text):
    text = " ".join(str(text).split())
    limit = int(os.environ.get("VB_ANSWER_MAX_CHARS", "96"))
    return text[:max(16, min(limit, 192))]


def model_answer(question):
    mode = os.environ.get("VB_MODEL_MODE", "echo").lower()
    if mode == "echo":
        return "我收到啦。"

    url = os.environ.get(
        "VB_MODEL_URL",
        "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions",
    )
    key = os.environ.get("VB_MODEL_API_KEY", "")
    model = os.environ.get("VB_MODEL_NAME", "qwen-turbo")
    if not key:
        raise RuntimeError("VB_MODEL_API_KEY is not configured")
    body = json.dumps({
        "model": model,
        "messages": [
            {"role": "system", "content": "你是 voice-buddy。请用中文简短回答，最多两句话。"},
            {"role": "user", "content": question},
        ],
        "temperature": 0.3,
        "max_tokens": 96,
    }, ensure_ascii=False).encode("utf-8")
    request = urllib.request.Request(
        url, data=body, method="POST",
        headers={"Content-Type": "application/json", "Authorization": "Bearer " + key},
    )
    timeout = float(os.environ.get("VB_MODEL_TIMEOUT", "12"))
    with urllib.request.urlopen(request, timeout=timeout) as response:
        result = json.loads(response.read(MAX_BODY).decode("utf-8"))
    answer = result.get("choices", [{}])[0].get("message", {}).get("content")
    if not isinstance(answer, str) or not answer.strip():
        raise RuntimeError("model response has no choices[0].message.content")
    return short_text(answer)


class Handler(BaseHTTPRequestHandler):
    server_version = "voice-buddy-gateway/0.1"

    def do_GET(self):
        if self.path == "/healthz":
            json_response(self, 200, {"ok": True, "service": "voice-buddy-gateway"})
            return
        json_response(self, 404, {"error": "not_found"})

    def do_POST(self):
        if self.path.rstrip("/") != "/v1/chat":
            json_response(self, 404, {"error": "not_found"})
            return
        expected = os.environ.get("VB_DEVICE_TOKEN", "")
        if expected and self.headers.get("Authorization", "") != "Bearer " + expected:
            json_response(self, 401, {"error": "unauthorized"})
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if length <= 0 or length > MAX_BODY:
                raise ValueError("invalid body length")
            payload = json.loads(self.rfile.read(length).decode("utf-8"))
            if (payload.get("version") != PROTO_VERSION or payload.get("type") != "chat" or
                    not isinstance(payload.get("device_id"), str) or
                    not isinstance(payload.get("session_id"), str) or
                    not isinstance(payload.get("seq"), int) or isinstance(payload.get("seq"), bool) or
                    not isinstance(payload.get("text"), str) or
                    not payload["text"].strip() or len(payload["text"].encode("utf-8")) > MAX_TEXT):
                raise ValueError("invalid chat envelope")
            answer = model_answer(payload["text"])
            json_response(self, 200, {
                "version": PROTO_VERSION, "type": "chat_result",
                "session_id": payload["session_id"], "seq": payload["seq"],
                "answer": short_text(answer),
            })
        except (ValueError, UnicodeError, json.JSONDecodeError) as exc:
            json_response(self, 400, {"error": "bad_request", "detail": str(exc)})
        except (urllib.error.URLError, TimeoutError, RuntimeError) as exc:
            LOG.warning("model request failed: %s", exc)
            json_response(self, 502, {"error": "model_unavailable"})

    def log_message(self, fmt, *args):
        LOG.info("%s %s", self.address_string(), fmt % args)


def main():
    logging.basicConfig(level=os.environ.get("VB_LOG_LEVEL", "INFO"),
                        format="%(asctime)s %(levelname)s %(message)s")
    # The public endpoint is provided by the VPS reverse proxy. Keep the
    # gateway itself on loopback so the device has one stable public URL while
    # the application port is not exposed as a second public interface.
    host = os.environ.get("VB_GATEWAY_HOST", "127.0.0.1")
    port = int(os.environ.get("VB_GATEWAY_PORT", "18082"))
    server = ThreadingHTTPServer((host, port), Handler)
    LOG.info("listening on %s:%d mode=%s", host, port,
             os.environ.get("VB_MODEL_MODE", "echo"))
    try:
        server.serve_forever()
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
