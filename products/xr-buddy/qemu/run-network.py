#!/usr/bin/env python3
"""Launch real XR872 guest networking on Windows/Linux/macOS, without mock_ai.

User/NAT uses the host's actual network connection. Other network backends are
passed to QEMU explicitly and never silently fall back. A compatible XR872 QEMU
binary, vendor ROM and freshly built guest ELF/AXF must be supplied by the user.
"""
import argparse
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import time


def command(args, qmp_port):
    options = args.net_options.strip(",")
    if any(part.startswith("id=") for part in options.split(",")):
        raise ValueError("--net-options must not override the netdev id")
    netdev = args.network + ",id=net0" + ("," + options if options else "")
    return [str(Path(args.qemu).resolve()), "-M", "xr872", "-nographic",
            "-monitor", "none", "-semihosting", "-accel", "tcg,tb-size=64",
            "-audiodev", "none,id=a", "-global",
            "xr872-soc.rom-file=" + str(Path(args.rom).resolve()),
            "-kernel", str(Path(args.firmware).resolve()),
            "-netdev", netdev,
            "-device", "xr872-wific,id=vbwifi,netdev=net0",
            "-qmp", "tcp:127.0.0.1:%d,server=on,wait=off" % qmp_port]


class QMP:
    """Small synchronous QMP client; events cannot be mistaken for replies."""
    def __init__(self, port):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=2)
        self.file = self.sock.makefile("rwb")
        self.serial = 0
        try:
            greeting = json.loads(self.file.readline())
            if "QMP" not in greeting:
                raise RuntimeError("invalid QMP greeting")
            self.execute("qmp_capabilities")
        except BaseException:
            self.close()
            raise

    def execute(self, name, arguments=None):
        self.serial += 1
        ident = self.serial
        request = {"execute": name, "id": ident}
        if arguments is not None:
            request["arguments"] = arguments
        self.file.write(json.dumps(request).encode() + b"\r\n")
        self.file.flush()
        while True:
            line = self.file.readline()
            if not line:
                raise RuntimeError("QEMU closed QMP")
            result = json.loads(line)
            if result.get("id") != ident:
                continue
            if "error" in result:
                raise RuntimeError(str(result["error"]))
            return result.get("return")

    def link(self, up):
        return self.execute("set_link", {"name": "vbwifi", "up": up})

    def close(self):
        self.file.close()
        self.sock.close()


def run(args):
    for field in ("qemu", "rom", "firmware"):
        value = getattr(args, field)
        if not value or not Path(value).is_file():
            raise ValueError("--%s must name an existing file" % field)
    if args.timeout <= 0:
        raise ValueError("--timeout must be positive")
    if args.restore_after is not None and (
            args.down_after is None or args.restore_after <= args.down_after):
        raise ValueError("--restore-after must be later than --down-after")
    if args.down_after is not None and args.down_after < 0:
        raise ValueError("--down-after must be nonnegative")
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        port = reservation.getsockname()[1]
    cmd = command(args, port)
    if args.dry_run:
        print(json.dumps(cmd, ensure_ascii=False))
        return 0
    log = Path(args.log)
    log.parent.mkdir(parents=True, exist_ok=True)
    print("XR872 %s networking; QMP=127.0.0.1:%d; log=%s" %
          (args.network, port, log), flush=True)
    qmp = None
    process = None
    started = time.monotonic()
    down = restored = False
    try:
        with log.open("wb") as output:
            process = subprocess.Popen(cmd, stdout=output, stderr=subprocess.STDOUT)
            while process.poll() is None:
                elapsed = time.monotonic() - started
                if elapsed >= args.timeout:
                    raise TimeoutError("QEMU exceeded %.1f seconds" % args.timeout)
                if qmp is None:
                    try:
                        qmp = QMP(port)
                    except OSError:
                        time.sleep(0.05)
                        continue
                if not down and args.down_after is not None and elapsed >= args.down_after:
                    qmp.link(False)
                    down = True
                    print("QMP: link down", flush=True)
                if down and not restored and args.restore_after is not None and elapsed >= args.restore_after:
                    qmp.link(True)
                    restored = True
                    print("QMP: link restored (guest must explicitly reconnect)", flush=True)
                time.sleep(0.05)
            result = process.returncode
        contents = log.read_text(encoding="utf-8", errors="replace")
        for line in contents.splitlines():
            if line.startswith(("[network]", "[wific]")):
                print(line)
        if args.down_after is not None and not down:
            raise RuntimeError("guest exited before the requested link-down injection")
        if args.restore_after is not None and not restored:
            raise RuntimeError("guest exited before the requested link restoration")
        if down and restored:
            if "[network] Wi-Fi disconnected" not in contents:
                raise RuntimeError("guest did not observe QMP carrier loss; see %s" % log)
            if "[network] recovered direct HTTP health probe" not in contents:
                raise RuntimeError("guest did not reconnect and probe after link restore; see %s" % log)
        if result != 0 or "[network] result=0" not in contents:
            raise RuntimeError("guest network probe failed (QEMU exit=%s); see %s" % (result, log))
        return 0
    finally:
        if qmp is not None:
            qmp.close()
        if process is not None and process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=3)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--qemu", default=os.environ.get("QEMU_EXE"))
    p.add_argument("--rom", default=os.environ.get("ROM_FILE"))
    p.add_argument("--firmware", default=os.environ.get("FW_AXF"))
    p.add_argument("--network", choices=("user", "tap", "bridge", "vmnet-shared"), default="user")
    p.add_argument("--net-options", default="", help="QEMU netdev options; excludes id=")
    p.add_argument("--timeout", type=float, default=30)
    p.add_argument("--log", default=str(Path(__file__).with_name("run") / "network.log"))
    p.add_argument("--down-after", type=float, help="seconds after launch; requires a long-running guest")
    p.add_argument("--restore-after", type=float)
    p.add_argument("--dry-run", action="store_true")
    args = p.parse_args()
    try:
        return run(args)
    except (OSError, ValueError, RuntimeError, TimeoutError) as exc:
        print("FAIL: %s" % exc, file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
