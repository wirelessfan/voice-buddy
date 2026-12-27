#!/usr/bin/env python3
"""P0 gateway stand-in for the xr-buddy QEMU network self-test.

Listens on 127.0.0.1:18080, which the guest reaches as 10.0.2.2:18080 through
QEMU's user-mode/slirp network, and answers the P0 contract that fw/qtest_net.c
sends (docs/voice-buddy-p0-audio-protocol.md):

    POST /v1/chat   -> 200 chat_result  {session_id, seq, answer}
    POST /v1/audio  -> 200 voice_result {session_id, seq, transcript, answer}
                       400 bad_audio_request when X-VB-Codec is not ima_adpcm

With --upstream URL every request is relayed to a real gateway and its status,
content type and body are returned unchanged, so the same QEMU run exercises a
deployment (a local voice_gateway.py, or the VPS gateway behind its public route):

    python mock_ai.py 18080
    python mock_ai.py 18080 --upstream http://127.0.0.1:18082 [--token TOKEN]
    python mock_ai.py 18080 --upstream http://<vps-public-host>/voice-buddy

Used by run-qtest.sh/.bat; --once serves a single request and exits.
"""
import argparse
import json
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, HTTPServer

# headers that belong to this connection or are set by the relay itself
HOP_BY_HOP = ("connection", "content-length", "host", "keep-alive", "transfer-encoding",
              "proxy-connection", "te", "trailer", "upgrade", "authorization")
OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))   # never via http_proxy


def envelope(request):
    """session_id / seq of a P0 request, from the JSON body or the X-VB-* headers."""
    values = {"session_id": "mock-session", "seq": 0}
    try:
        body = json.loads(request.body.decode("utf-8"))
        if isinstance(body, dict):
            values["session_id"] = body.get("session_id") or values["session_id"]
            values["seq"] = body.get("seq", values["seq"])
    except ValueError:
        values["session_id"] = request.headers.get("X-VB-Session-Id") or values["session_id"]
        try:
            values["seq"] = int(request.headers.get("X-VB-Seq", "0"))
        except ValueError:
            pass
    return values


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"
    upstream = None    # set in main()
    token = ""

    def do_POST(self):
        self.body = b""
        length = int(self.headers.get("Content-Length", "0") or 0)
        if length:
            self.body = self.rfile.read(length)
        path = self.path.rstrip("/")
        if self.upstream:
            self.relay()
        elif path == "/v1/chat":
            self.reply_json(200, dict(envelope(self), version=1, type="chat_result",
                                      answer="我是 mock 网关，收到你的消息了。"))
        elif path == "/v1/audio":
            self.audio()
        else:
            self.send_error(404, "not found")

    def audio(self):
        if self.headers.get("X-VB-Codec") != "ima_adpcm":
            self.reply_json(400, {"error": "bad_audio_request", "detail": "X-VB-Codec must be ima_adpcm"})
            return
        self.reply_json(200, dict(envelope(self), version=1, type="voice_result",
                                  transcript="这是 mock 网关的转写", answer="mock 网关收到了这段语音。"))

    def relay(self):
        headers = {name: value for name, value in self.headers.items() if name.lower() not in HOP_BY_HOP}
        if self.token:
            headers["Authorization"] = "Bearer " + self.token
        request = urllib.request.Request(self.upstream.rstrip("/") + self.path, data=self.body,
                                         method="POST", headers=headers)
        try:
            with OPENER.open(request, timeout=60) as response:
                status, content_type, payload = response.status, response.headers.get("Content-Type"), response.read()
        except urllib.error.HTTPError as error:   # the gateway's 4xx/5xx are the answer, relay them too
            status, content_type, payload = error.code, error.headers.get("Content-Type"), error.read()
        except OSError as error:
            status, content_type, payload = 502, "application/json", \
                json.dumps({"error": "model_unavailable", "detail": "relay: %s" % error}).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", content_type or "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)
        print("[mock_ai] relay POST %s (%d bytes) -> %d" % (self.path, len(self.body), status), flush=True)

    def reply_json(self, status, payload):
        data = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)
        print("[mock_ai] POST %s (%d bytes) -> %d %s" % (self.path, len(self.body), status, payload.get("type")
                                                         or payload.get("error")), flush=True)

    def log_message(self, fmt, *args):
        pass


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("port", nargs="?", type=int, default=18080)
    parser.add_argument("--upstream", help="base URL of a real gateway; every request is relayed to it")
    parser.add_argument("--token", default="", help="device token sent to the upstream (never logged)")
    parser.add_argument("--once", action="store_true", help="serve one request then exit")
    parser.add_argument("--timeout", type=float, default=30.0,
                        help="seconds to wait for the request with --once")
    args = parser.parse_args()

    Handler.upstream = args.upstream
    Handler.token = args.token
    server = HTTPServer(("127.0.0.1", args.port), Handler)
    print("[mock_ai] listening on 127.0.0.1:%d%s" % (args.port, ", relaying to " + args.upstream if args.upstream else ""),
          flush=True)
    if args.once:
        server.timeout = args.timeout
        server.handle_request()
        time.sleep(0.2)
    else:
        server.serve_forever()


if __name__ == "__main__":
    main()
