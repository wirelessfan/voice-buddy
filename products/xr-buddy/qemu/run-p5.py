#!/usr/bin/env python3
"""Run the P5 guest self-test (VB_APP=p5) on the QEMU xr872 machine.

Builds the 8 MiB flash fixture (qemu/tools/make_ota_fixture.py) and passes it
as the flash controller image so the guest's Flash/NV/OTA self-test runs on a
real NOR-like model:

    run-p5.py --qemu <qemu-system-arm> --rom <xr872_rom.bin> \
              --firmware <vb_p5.axf> [--timeout 120] [--log /tmp/p5.log]

Success: QEMU exits 0 and the log has "[p5] result=0".
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

FLASH_SIZE = 8 * 1024 * 1024
HERE = Path(__file__).resolve().parent


def build_fixture(dest: Path) -> None:
    script = HERE / "tools" / "make_ota_fixture.py"
    subprocess.run([sys.executable, str(script), str(dest), "--size", str(FLASH_SIZE)],
                   check=True, stdout=subprocess.DEVNULL)


def command(args, fixture):
    cmd = [str(Path(args.qemu).resolve()), "-M", "xr872", "-nographic",
           "-monitor", "none", "-semihosting", "-accel", "tcg,tb-size=64",
           "-audiodev", "none,id=a", "-global",
           "xr872-soc.rom-file=" + str(Path(args.rom).resolve()),
           "-kernel", str(Path(args.firmware).resolve()),
           "-global", "xr872-flashc.flash-file=" + str(fixture),
           "-global", "xr872-flashc.flash-size=%d" % FLASH_SIZE,
           "-netdev", "user,id=net0",
           "-device", "xr872-wific,id=vbwifi,netdev=net0"]
    return cmd


class _DummyArgs:
    pass


def run(args):
    for field in ("qemu", "rom", "firmware"):
        value = getattr(args, field)
        if not value or not Path(value).is_file():
            raise ValueError("--%s must name an existing file" % field)
    if args.timeout <= 0:
        raise ValueError("--timeout must be positive")
    workdir = Path(tempfile.mkdtemp(prefix="vb-p5-"))
    fixture = Path(args.fixture).resolve() if args.fixture else workdir / "fixture.img"
    log = Path(args.log)
    log.parent.mkdir(parents=True, exist_ok=True)
    try:
        build_fixture(fixture)
        cmd = command(args, fixture)
        if args.dry_run:
            print(json.dumps(cmd, ensure_ascii=False))
            return 0
        with log.open("wb") as output:
            try:
                proc = subprocess.run(cmd, stdout=output, stderr=subprocess.STDOUT,
                                      timeout=args.timeout)
                result = proc.returncode
            except subprocess.TimeoutExpired:
                raise TimeoutError("QEMU exceeded %d seconds" % args.timeout)
        contents = log.read_text(encoding="utf-8", errors="replace")
        for line in contents.splitlines():
            if line.startswith("[p5]"):
                print(line)
        if result != 0 or "[p5] result=0" not in contents:
            raise RuntimeError("p5 guest failed (QEMU exit=%s); see %s" % (result, log))
        return 0
    finally:
        if not args.fixture:
            shutil.rmtree(workdir, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--rom", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--fixture", default="")
    ap.add_argument("--log", default="/tmp/p5-run.log")
    ap.add_argument("--timeout", type=int, default=120)
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()
    try:
        return run(args)
    except (ValueError, RuntimeError, TimeoutError, subprocess.CalledProcessError) as exc:
        print("p5 runner: %s" % exc, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
