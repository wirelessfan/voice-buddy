#!/usr/bin/env python3
"""Minimal mock AI gateway for the xr-buddy QEMU network self-test.

Listens on 127.0.0.1:18080 (reachable from the guest as 10.0.2.2:18080
through QEMU's user-mode/slirp network) and answers POST /v1/chat with a
small HTTP 200 JSON body containing "pong".  Used by run-qtest.sh/.bat;
run it standalone to attach a real gateway instead:

    python mock_ai.py [port] [--once] [--timeout SECONDS]
"""
import argparse
import time
from http.server import BaseHTTPRequestHandler, HTTPServer


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0") or 0)
        body = self.rfile.read(length) if length else b""
        if self.path.rstrip("/") == "/v1/chat":
            reply = b'{"id":"mock","choices":[{"message":{"role":"assistant","content":"pong"}}]}'
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(reply)))
            self.end_headers()
            self.wfile.write(reply)
            print("[mock_ai] POST /v1/chat %d bytes -> 200 pong" % len(body), flush=True)
        else:
            self.send_error(404, "not found")

    def log_message(self, fmt, *args):
        pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port", nargs="?", type=int, default=18080)
    ap.add_argument("--once", action="store_true", help="serve one request then exit")
    ap.add_argument("--timeout", type=float, default=30.0,
                    help="seconds to wait for the request with --once")
    args = ap.parse_args()

    srv = HTTPServer(("127.0.0.1", args.port), Handler)
    print("[mock_ai] listening on 127.0.0.1:%d" % args.port, flush=True)
    if args.once:
        srv.timeout = args.timeout
        srv.handle_request()
        time.sleep(0.2)
    else:
        srv.serve_forever()


if __name__ == "__main__":
    main()
