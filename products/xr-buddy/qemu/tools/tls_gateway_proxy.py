#!/usr/bin/env python3
"""TLS front for the local voice regression: terminates HTTPS/WSS with a test
certificate and relays requests to the plain-HTTP gateway on loopback, the
same way Caddy's handle_path /voice-buddy/* does on the VPS (prefix stripped).

    tls_gateway_proxy.py <listen_port> <upstream_port> <cert> <key> [--prefix /voice-buddy]

The device connects to 10.0.2.2:<listen_port> under QEMU user networking.
Plain HTTP requests are relayed one-per-connection until the gateway closes
(Connection: close). WebSocket upgrades (GET /v1/ws) are detected from the
Upgrade header, the 101 response is relayed back, and the TLS stream is then
piped bidirectionally to the gateway connection for the lifetime of the
session (so VB_WS_IDLE_TIMEOUT / barge-in / repeated turns all work).
"""
import argparse
import socket
import ssl
import threading


def read_request(conn):
    """Read one HTTP request (headers + Content-Length body). Returns None on EOF."""
    data = b""
    while b"\r\n\r\n" not in data:
        chunk = conn.recv(4096)
        if not chunk:
            return None
        data += chunk
    head, rest = data.split(b"\r\n\r\n", 1)
    length = 0
    for line in head.split(b"\r\n")[1:]:
        name, _, value = line.partition(b":")
        if name.strip().lower() == b"content-length":
            length = int(value.strip() or b"0")
    if is_ws_upgrade(head):
        return head, rest
    while len(rest) < length:
        chunk = conn.recv(4096)
        if not chunk:
            break
        rest += chunk
    return head, rest[:length]


def rewrite_head(head, prefix):
    lines = head.split(b"\r\n")
    method, path, version = lines[0].split(b" ", 2)
    if prefix:
        p = prefix.encode()
        if path == p:
            path = b"/"
        elif path.startswith(p + b"/"):
            path = path[len(p):]
    lines[0] = b" ".join([method, path, version])
    return b"\r\n".join(lines)


def is_ws_upgrade(head):
    low = head.lower()
    return b"upgrade: websocket" in low or (b"upgrade:" in low and b"websocket" in low)


def relay_ws(conn, up, stats):
    """Bidirectional byte relay after a 101 Switching Protocols response."""
    conn.settimeout(None)
    up.settimeout(None)
    done = threading.Event()

    def pump(src, dst, label):
        try:
            while True:
                chunk = src.recv(4096)
                if not chunk:
                    break
                dst.sendall(chunk)
        except (OSError, ValueError):
            pass
        finally:
            try:
                dst.shutdown(socket.SHUT_WR)
            except OSError:
                pass
            done.set()

    t1 = threading.Thread(target=pump, args=(conn, up, "c2u"), daemon=True)
    t2 = threading.Thread(target=pump, args=(up, conn, "u2c"), daemon=True)
    t1.start()
    t2.start()
    done.wait()
    stats["ws_sessions"] += 1
    t1.join(timeout=2)
    t2.join(timeout=2)
    print("tls_gateway_proxy: ws relay finished", flush=True)


def relay(client, upstream_port, prefix, stats):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.load_cert_chain(cert, key)
    client.settimeout(10)
    try:
        conn = ctx.wrap_socket(client, server_side=True)
    except (ssl.SSLError, OSError) as err:
        stats["tls_errors"] += 1
        print("tls_gateway_proxy: TLS handshake failed: %s" % err, flush=True)
        client.close()
        return
    try:
        req = read_request(conn)
        if req is None:
            return
        head, body = req
        head = rewrite_head(head, prefix)
        up = socket.create_connection(("127.0.0.1", upstream_port), timeout=30)
        if is_ws_upgrade(head):
            try:
                up.sendall(head + b"\r\n\r\n" + body)
                reply = b""
                while b"\r\n\r\n" not in reply:
                    chunk = up.recv(4096)
                    if not chunk:
                        break
                    reply += chunk
                conn.sendall(reply)
                first = reply.split(b"\r\n", 1)[0].decode("latin-1")
                print("tls_gateway_proxy: %s -> %s (websocket)"
                      % (head.split(b"\r\n", 1)[0].decode("latin-1"), first), flush=True)
                if b" 101 " in reply.split(b"\r\n", 1)[0] + b" ":
                    relay_ws(conn, up, stats)
            finally:
                up.close()
            return
        try:
            up.sendall(head + b"\r\n\r\n" + body)
            reply = b""
            while True:
                chunk = up.recv(4096)
                if not chunk:
                    break
                reply += chunk
        finally:
            up.close()
        conn.sendall(reply)
        stats["requests"] += 1
        first = reply.split(b"\r\n", 1)[0].decode("latin-1")
        print("tls_gateway_proxy: %s -> %s" % (head.split(b"\r\n", 1)[0].decode("latin-1"), first),
              flush=True)
    except (OSError, ValueError) as err:
        stats["relay_errors"] += 1
        print("tls_gateway_proxy: relay error: %s" % err, flush=True)
    finally:
        try:
            conn.close()
        except OSError:
            pass


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("listen_port", type=int)
    p.add_argument("upstream_port", type=int)
    p.add_argument("cert")
    p.add_argument("key")
    p.add_argument("--prefix", default="/voice-buddy")
    args = p.parse_args()
    global cert, key
    cert, key = args.cert, args.key
    stats = {"requests": 0, "tls_errors": 0, "relay_errors": 0, "ws_sessions": 0}
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", args.listen_port))
    srv.listen(8)
    print("tls_gateway_proxy: https on 127.0.0.1:%d -> http://127.0.0.1:%d (prefix %r)"
          % (args.listen_port, args.upstream_port, args.prefix), flush=True)
    try:
        while True:
            client, _ = srv.accept()
            t = threading.Thread(target=relay, args=(client, args.upstream_port, args.prefix, stats),
                                 daemon=True)
            t.start()
    finally:
        srv.close()


cert = ""
key = ""

if __name__ == "__main__":
    main()
