#!/usr/bin/env python3
"""Run the xr-buddy QEMU voice firmware (VB_APP=voice) and check its log.

The guest is the real xradio SDK firmware built from this repository
(products/xr-buddy/qemu/fw/gcc, VB_APP=voice): it boots the virtual WIFIC +
lwIP, captures the QEMU virtual microphone (mic-file / raw PCM16 or WAV),
runs vb_pipe (VAD + IMA ADPCM), uploads /v1/audio through the shared
vb_cloud_http + xr872_tls transport and prints one [voice] line per event.

    run-voice.py --qemu <qemu-system-arm> --rom <xr872_rom.bin> \\
                 --firmware <vb_voice.axf> [--mic-file <pcm>] [--timeout 420]
                 [--down-after 5 --restore-after 8]

Success: QEMU exits 0 and the log contains "[voice] result=0" and the number of
"[voice] answer" lines printed in its "[voice] config ... rounds=N" line
(rounds=0 = run until --timeout; then at least one answer is required).
"""
import argparse
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import time


def command(args, qmp_port):
    cmd = [str(Path(args.qemu).resolve()), "-M", "xr872", "-nographic",
           "-monitor", "none", "-semihosting", "-accel", "tcg,tb-size=64",
           "-audiodev", "none,id=a", "-global",
           "xr872-soc.rom-file=" + str(Path(args.rom).resolve()),
           "-kernel", str(Path(args.firmware).resolve()),
           "-netdev", "user,id=net0",
           "-device", "xr872-wific,id=vbwifi,netdev=net0",
           "-qmp", "tcp:127.0.0.1:%d,server=on,wait=off" % qmp_port]
    if args.mic_file:
        cmd += ["-global", "xr872-codec.mic-file=" + str(Path(args.mic_file).resolve())]
    if args.mic_tone:
        cmd += ["-global", "xr872-codec.mic-tone=%d" % args.mic_tone]
    return cmd


class QMP:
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
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        port = reservation.getsockname()[1]
    cmd = command(args, port)
    if args.dry_run:
        print(json.dumps(cmd, ensure_ascii=False))
        return 0
    log = Path(args.log)
    log.parent.mkdir(parents=True, exist_ok=True)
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
            if line.startswith("[voice]") or line.startswith("[wific]"):
                print(line)
        if args.down_after is not None and not down:
            raise RuntimeError("guest exited before the requested link-down injection")
        if args.restore_after is not None and not restored:
            raise RuntimeError("guest exited before the requested link restoration")
        if down and restored and args.require_reconnect:
            if "[voice] wifi disconnected" not in contents:
                raise RuntimeError("guest did not observe QMP carrier loss; see %s" % log)
            if "[voice] wifi connected" not in contents.split("[voice] wifi online", 1)[-1]:
                raise RuntimeError("guest did not reconnect after link restore; see %s" % log)
        if result != 0 or "[voice] result=0" not in contents:
            raise RuntimeError("voice guest failed (QEMU exit=%s); see %s" % (result, log))
        m = re.search(r"\[voice\] config .* rounds=(\d+)", contents)
        rounds = int(m.group(1)) if m else 0
        answers = len(re.findall(r"^\[voice\] answer ", contents, re.M))
        errors = len(re.findall(r"^\[voice\] error ", contents, re.M))
        print("answers=%d errors=%d" % (answers, errors))
        if rounds > 0 and answers < rounds:
            raise RuntimeError("expected %d answers, got %d; see %s" % (rounds, answers, log))
        if rounds == 0 and answers < 1:
            raise RuntimeError("no voice answer received; see %s" % log)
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
    p.add_argument("--mic-file", default=os.environ.get("VB_VOICE_MIC"))
    p.add_argument("--mic-tone", type=int, default=0, help="virtual mic sine in Hz instead of a file")
    p.add_argument("--timeout", type=float, default=420)
    p.add_argument("--log", default=str(Path(__file__).with_name("run") / "voice.log"))
    p.add_argument("--down-after", type=float)
    p.add_argument("--restore-after", type=float)
    p.add_argument("--require-reconnect", action="store_true", default=True,
                   help="with --down-after/--restore-after: assert the Wi-Fi reconnect lines")
    p.add_argument("--dry-run", action="store_true")
    args = p.parse_args()
    try:
        return run(args)
    except (OSError, ValueError, RuntimeError, TimeoutError) as exc:
        print("FAIL: %s" % exc, file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
