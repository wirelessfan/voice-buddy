#!/usr/bin/env python3
"""Minimal SNTP (NTPv3/v4 server mode) responder for the QEMU HTTPS
regression. The guest's SDK SNTP client sends a 48-byte request to
10.0.2.2:123 (the QEMU host alias); this stub answers with the host's UTC
time so certificate validity checks use a plausible clock.

    sntp_stub.py [port=123]

Bound to 127.0.0.1 only. No authentication, no state.
"""
import socket
import struct
import sys
import time

NTP_EPOCH = 2208988800  # 1900 -> 1970 seconds


def response(request):
    if len(request) < 48:
        return None
    tx_sec = int(time.time()) + NTP_EPOCH
    frac = int((time.time() % 1) * (1 << 32))
    # LI=0 VN=3 Mode=4 (server), stratum 1, poll 6, precision -20
    head = struct.pack(">BBBB", 0x1C, 1, 6, 0xEC)
    # root delay/dispersion 0, ref id "GPS\0"
    root = struct.pack(">III", 0, 0, 0x47505300)
    ref = struct.pack(">II", tx_sec - 1, 0)
    # originate = client's transmit timestamp (request bytes 40..47)
    orig = request[40:48]
    rx = struct.pack(">II", tx_sec, frac)
    tx = struct.pack(">II", tx_sec, frac)
    return head + root + ref + orig + rx + tx


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 123
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("127.0.0.1", port))
    print("sntp_stub: listening on 127.0.0.1:%d" % port, flush=True)
    while True:
        data, addr = sock.recvfrom(512)
        reply = response(data)
        if reply is not None:
            sock.sendto(reply, addr)
            print("sntp_stub: replied to %s:%d" % addr, flush=True)


if __name__ == "__main__":
    main()
