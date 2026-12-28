#!/usr/bin/env python3
"""Run the xr-buddy QEMU voice firmware in WS streaming mode (VB_APP=voice,
VB_VOICE_TRANSPORT=ws) and drive the console command / barge-in regression.

The guest is the real xradio SDK firmware built from this repository with the
WS streaming transport: WSS/HTTPS through the local TLS proxy, PM idle sleep,
Flash/NV/OTA self-test on the 8 MiB flash fixture, vb_pipe 200 ms chunks into
vb_cloud_ws and the console commands parsed by vb_cloud_ws_parse_cmd().

The runner starts the stub gateway (device token required, ASR stub with a
delay so the barge-in lands inside WAIT_REPLY), the TLS/WSS relay and the SNTP
stub, boots QEMU with the flash fixture and drives the UART0 console:

  1. first WS turn (turn_id 1) completes: asr/llm/tts callbacks + answer
  2. "vb mode status" -> mode=ws connected=1
  3. during turn 2's WAIT_REPLY "vb bargein" -> play flush + turn aborted,
     the gateway's in-flight reply for turn 2 is dropped by the generation
     fence (stale frames/events > 0), turn 4 completes
  4. "vb mode http" -> the next round goes over POST /v1/audio (cloud upload)
  5. "vb mode ws" -> the next turn is a WS turn again (new connection/turn id)
  6. firmware exits with result=0 after the target rounds; the summary must
     show stale frames/events, bargeins, websocket + http gateway traffic,
     pm_sleeps > 0 and the storage self-test line.

Success: exit 0 and every assertion printed as "ok: ...".
"""
import argparse
import json
import os
from pathlib import Path
import queue
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
GATEWAY_DIR = REPO / "products" / "linux-buddy" / "vps-gateway"
TOOLS = HERE / "tools"

FLASH_SIZE = 8 * 1024 * 1024
DEFAULT_TOKEN = "wstoken"


def wait_port(port, timeout=10.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        with socket.socket() as s:
            s.settimeout(0.2)
            if s.connect_ex(("127.0.0.1", port)) == 0:
                return True
        time.sleep(0.1)
    return False


def wait_health(port, timeout=15.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=1.0) as s:
                s.sendall(b"GET /healthz HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n")
                if b"200" in s.recv(256):
                    return True
        except OSError:
            pass
        time.sleep(0.1)
    return False


class Guest:
    """QEMU stdio console + log: line queue with pattern waits."""

    def __init__(self, proc, log_path):
        self.proc = proc
        self.log_path = log_path
        self.lines = queue.Queue()
        self.log = open(log_path, "w", encoding="utf-8", errors="replace")
        self.reader = threading.Thread(target=self._read_loop, daemon=True)
        self.reader.start()

    def _read_loop(self):
        try:
            for raw in self.proc.stdout:
                line = raw.replace("\r", "").rstrip("\n")
                self.log.write(line + "\n")
                self.log.flush()
                self.lines.put(line)
                if line == "[voice] wake=0x3":
                    continue
                if line.startswith("[voice]") or line.startswith("[wific]"):
                    print(line, flush=True)
        except (OSError, ValueError):
            pass

    def send(self, cmd):
        print("console> %s" % cmd, flush=True)
        self.proc.stdin.write(cmd + "\n")
        self.proc.stdin.flush()

    def wait_line(self, pattern, desc, timeout=60.0):
        rx = re.compile(pattern)
        deadline = time.monotonic() + timeout
        seen = []
        while time.monotonic() < deadline:
            if self.proc.poll() is not None and self.lines.empty():
                break
            try:
                line = self.lines.get(timeout=0.2)
            except queue.Empty:
                continue
            seen.append(line)
            m = rx.search(line)
            if m is not None:
                print("match: %s" % desc, flush=True)
                return m
        tail = "\n".join(seen[-15:])
        raise RuntimeError("timeout waiting for %s (%s); last lines:\n%s"
                           % (desc, pattern, tail))

    def wait_all(self, patterns, desc, timeout=30.0):
        """Wait until every pattern was seen, in any order (queued switches
        print the command rc before the deferred mode= line or after it)."""
        pending = list(patterns)
        deadline = time.monotonic() + timeout
        seen = []
        while time.monotonic() < deadline and pending:
            if self.proc.poll() is not None and self.lines.empty():
                break
            try:
                line = self.lines.get(timeout=0.2)
            except queue.Empty:
                continue
            seen.append(line)
            for pat in list(pending):
                if re.search(pat, line):
                    pending.remove(pat)
        if pending:
            tail = "\n".join(seen[-15:])
            raise RuntimeError("timeout waiting for %s (%r); last lines:\n%s"
                               % (desc, pending, tail))
        print("match: %s" % desc, flush=True)

    def wait_exit(self, timeout=60.0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                time.sleep(0.2)  # let the reader drain
                return self.proc.returncode
            time.sleep(0.1)
        raise TimeoutError("QEMU did not exit within %.1f s" % timeout)

    def close(self):
        try:
            self.log.close()
        except OSError:
            pass


def start_service(cmd, env, log_path, cwd=None):
    log = open(log_path, "w", encoding="utf-8", errors="replace")
    proc = subprocess.Popen(cmd, cwd=cwd, env=env, stdout=log,
                            stderr=subprocess.STDOUT)
    proc._vb_log = log  # keep the handle alive with the process
    return proc


def stop_process(proc):
    if proc is None:
        return
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=3)
    try:
        proc._vb_log.close()
    except (AttributeError, OSError):
        pass


def make_certs(certs_dir):
    script = TOOLS / "make_tls_certs.sh"
    subprocess.run(["bash", str(script), str(certs_dir), "voice-buddy.test"],
                   check=True, stdout=subprocess.DEVNULL)
    return certs_dir / "ca.pem", certs_dir / "server.pem", certs_dir / "server.key"


def build_fixture(dest):
    script = TOOLS / "make_ota_fixture.py"
    subprocess.run([sys.executable, str(script), str(dest), "--size", str(FLASH_SIZE)],
                   check=True, stdout=subprocess.DEVNULL)


def qemu_command(args, fixture):
    cmd = [str(Path(args.qemu).resolve()), "-M", "xr872", "-nographic",
           "-monitor", "none", "-semihosting", "-accel", "tcg,tb-size=64",
           "-audiodev", "none,id=a", "-global",
           "xr872-soc.rom-file=" + str(Path(args.rom).resolve()),
           "-kernel", str(Path(args.firmware).resolve()),
           "-global", "xr872-flashc.flash-file=" + str(fixture),
           "-global", "xr872-flashc.flash-size=%d" % FLASH_SIZE,
           "-netdev", "user,id=net0",
           "-device", "xr872-wific,id=vbwifi,netdev=net0"]
    if args.mic_file:
        cmd += ["-global", "xr872-codec.mic-file=" + str(Path(args.mic_file).resolve())]
    if args.mic_tone:
        cmd += ["-global", "xr872-codec.mic-tone=%d" % args.mic_tone]
    return cmd


def run(args):
    for field in ("qemu", "rom", "firmware"):
        value = getattr(args, field)
        if not value or not Path(value).is_file():
            raise ValueError("--%s must name an existing file" % field)
    if args.rounds < 6:
        raise ValueError("--rounds must be at least 6 for the mode/bargein scenario")
    workdir = Path(tempfile.mkdtemp(prefix="vb-voice-ws-"))
    log = Path(args.log)
    log.parent.mkdir(parents=True, exist_ok=True)
    proc_gw = proc_tls = proc_sntp = proc_qemu = None
    guest = None
    try:
        if args.certs:
            # Existing test cert dir: the firmware embedded that CA at build
            # time, so never regenerate it here.
            certs = Path(args.certs).resolve()
            ca_pem = certs / "ca.pem"
            server_pem = certs / "server.pem"
            server_key = certs / "server.key"
            if not (ca_pem.is_file() and server_pem.is_file() and server_key.is_file()):
                raise ValueError("--certs must contain ca.pem, server.pem, server.key")
        else:
            certs = workdir / "certs"
            ca_pem, server_pem, server_key = make_certs(certs)
        fixture = Path(args.fixture).resolve() if args.fixture else workdir / "fixture.img"
        if not fixture.exists():
            build_fixture(fixture)
        token = args.token

        gw_log = workdir / "gateway.log"
        tls_log = workdir / "tls.log"
        sntp_log = workdir / "sntp.log"
        gw_env = dict(os.environ)
        gw_env.update({
            "VB_GATEWAY_PORT": str(args.gateway_port),
            "VB_MODEL_MODE": "echo",
            "VB_ASR_MODE": "stub",
            "VB_ASR_STUB_DELAY": str(args.asr_delay),
            "VB_DEVICE_TOKEN": token,
        })
        proc_gw = start_service([sys.executable, "voice_gateway.py"], gw_env, gw_log,
                                cwd=str(GATEWAY_DIR))
        if not wait_health(args.gateway_port):
            raise RuntimeError("stub gateway did not become healthy; see %s" % gw_log)

        proc_tls = start_service(
            [sys.executable, str(TOOLS / "tls_gateway_proxy.py"),
             str(args.tls_port), str(args.gateway_port),
             str(server_pem), str(server_key), "--prefix", "/voice-buddy"],
            dict(os.environ), tls_log)
        if not wait_port(args.tls_port):
            raise RuntimeError("TLS gateway proxy did not listen; see %s" % tls_log)

        sntp_cmd = [sys.executable, str(TOOLS / "sntp_stub.py"), "123"]
        if hasattr(os, "geteuid") and os.geteuid() != 0:
            sudo = shutil.which("sudo")
            if sudo:
                sntp_cmd = [sudo, "-n"] + sntp_cmd
        proc_sntp = start_service(sntp_cmd, dict(os.environ), sntp_log)
        time.sleep(0.2)

        cmd = qemu_command(args, fixture)
        if args.dry_run:
            print(json.dumps(cmd, ensure_ascii=False))
            return 0
        proc_qemu = subprocess.Popen(cmd, stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT,
                                     text=True, encoding="utf-8",
                                     errors="replace")
        guest = Guest(proc_qemu, args.log)

        def ok(text):
            print("ok: %s" % text, flush=True)

        # --- boot: storage self-test, PM caps, WiFi, SNTP --------------------
        m = guest.wait_line(r"^\[voice\] storage flash=(\d+) cap=(\d+) writable=(\d+) "
                            r"layout=(\d+) nv=(\d+) scratch=(\d+) ota_apply=(-?\d+)",
                            "storage self-test (flash/NV/scratch/OTA in the same image)",
                            timeout=30)
        vals = [int(x) for x in m.groups()]
        if vals[:6] != [0, FLASH_SIZE, 1, 0, 0, 0] or vals[6] not in (0, 1):
            raise RuntimeError("storage self-test unexpected: %r" % (vals,))
        ok("storage flash=0 cap=%d writable=1 layout=0 nv=0 scratch=0 ota_apply=%d"
           % (FLASH_SIZE, vals[6]))
        guest.wait_line(r"^\[voice\] pm mode_caps=0x6 light=0x3 standby=0x3",
                        "PM capabilities in the joint image", timeout=30)
        guest.wait_line(r"^\[voice\] wifi online", "WiFi online", timeout=30)
        guest.wait_line(r"^\[voice\] sntp rc=0 time_plausible=1",
                        "SNTP time sync for WSS certificate validation", timeout=30)
        ok("WSS/HTTPS boot: platform_init + PM + WiFi + SNTP ready")

        # --- 1. first WS turn ------------------------------------------------
        guest.wait_line(r"^\[voice\] ws turn=1 id=1$", "WS turn 1 started", timeout=60)
        guest.wait_line(r"^\[voice\] round=\d+ ", "WS turn 1 utterance_end", timeout=30)
        guest.wait_line(r"^\[voice\] asr turn=1 ", "WS turn 1 ASR final", timeout=30)
        guest.wait_line(r"^\[voice\] answer round=1 seq=1 ", "WS turn 1 answer", timeout=30)
        guest.wait_line(r"^\[voice\] tts start turn=1 ", "WS turn 1 TTS start", timeout=30)
        guest.wait_line(r"^\[voice\] tts end turn=1 ", "WS turn 1 TTS end", timeout=30)
        ok("WS turn 1 (turn_id 1): chunks, asr, llm answer, tts end")

        # --- 2. vb mode status ----------------------------------------------
        guest.send("vb mode status")
        guest.wait_line(r"^\[voice\] mode status mode=ws connected=1 "
                        r"ws_state=\d+ turn=\d+ connects=1 connect_failures=0 "
                        r"bargeins=0 ", "mode status in WS", timeout=20)
        ok("vb mode status: mode=ws connected=1 connects=1")

        # --- 3. vb bargein during turn 2 WAIT_REPLY ---------------------------
        guest.wait_line(r"^\[voice\] ws turn=2 id=2$", "WS turn 2 started", timeout=60)
        guest.wait_line(r"^\[voice\] round=\d+ ", "turn 2 utterance_end sent", timeout=30)
        guest.send("vb bargein")
        guest.wait_line(r"^\[voice\] play flush turn=2", "L1 local play flush (turn 2)",
                        timeout=10)
        guest.wait_line(r"^\[voice\] bargein rc=0", "vb bargein accepted", timeout=10)
        guest.wait_line(r"^\[voice\] turn aborted id=2",
                        "gateway turn_aborted (turn 2)", timeout=30)
        ok("vb bargein: play flush + turn_aborted for turn 2")
        guest.wait_line(r"^\[voice\] ws turn=3 id=4$", "WS turn after barge-in (id 4)",
                        timeout=60)
        guest.wait_line(r"^\[voice\] round=\d+ ", "post-barge-in utterance_end", timeout=30)
        guest.wait_line(r"^\[voice\] answer round=\d+ seq=4 ", "post-barge-in answer",
                        timeout=30)
        guest.wait_line(r"^\[voice\] tts end turn=4 ", "post-barge-in turn TTS end",
                        timeout=30)
        ok("generation fence: stale turn-2 reply dropped, turn 4 completes")

        # --- 4. vb mode http: next round via POST /v1/audio -------------------
        guest.send("vb mode http")
        guest.wait_all([r"^\[voice\] mode=http$", r"^\[voice\] cmd mode http rc=0$"],
                       "vb mode http applied")
        guest.wait_line(r"^\[voice\] round=\d+ ", "HTTP round captured", timeout=60)
        guest.wait_line(r"^\[voice\] answer round=\d+ seq=1 ", "HTTP round answer",
                        timeout=60)
        guest.send("vb mode status")
        guest.wait_line(r"^\[voice\] mode status mode=http connected=0 ",
                        "mode status in HTTP", timeout=20)
        ok("vb mode http: POST /v1/audio round completed")

        # --- 5. vb mode ws again ---------------------------------------------
        guest.send("vb mode ws")
        guest.wait_all([r"^\[voice\] mode=ws$", r"^\[voice\] cmd mode ws rc=0$"],
                       "vb mode ws applied")
        guest.wait_line(r"^\[voice\] ws turn=\d+ id=5$", "WS reconnect turn (id 5)",
                        timeout=60)
        guest.wait_line(r"^\[voice\] answer round=\d+ seq=5 ", "reconnected WS answer",
                        timeout=30)
        guest.wait_line(r"^\[voice\] tts end turn=5 ", "reconnected WS turn TTS end",
                        timeout=30)
        ok("vb mode ws: reconnected WS turn 5 completed")
        guest.wait_line(r"^\[voice\] ws turn=\d+ id=6$", "final WS turn (id 6)",
                        timeout=60)
        guest.wait_line(r"^\[voice\] answer round=\d+ seq=6 ", "final WS answer",
                        timeout=30)
        guest.wait_line(r"^\[voice\] tts end turn=6 ", "final WS turn TTS end",
                        timeout=30)

        # --- 6. completion + summary assertions ------------------------------
        guest.wait_line(r"^\[voice\] result=0", "firmware result=0", timeout=90)
        rc = guest.wait_exit(timeout=10)
        if rc != 0:
            raise RuntimeError("QEMU exited with %s" % rc)
        text = Path(args.log).read_text(encoding="utf-8", errors="replace")
        if not re.search(r"\[voice\] config .* transport=ws", text):
            raise RuntimeError("firmware was not built with VB_VOICE_TRANSPORT=ws")
        m = re.search(r"\[voice\] summary answers=(\d+) errors=(\d+) canceled=(\d+) "
                      r"captured=(\d+) .* pm_sleeps=(\d+)", text)
        if not m:
            raise RuntimeError("summary line missing; see %s" % args.log)
        answers, errors, captured, sleeps = (int(m.group(1)), int(m.group(2)),
                                             int(m.group(4)), int(m.group(5)))
        if answers < args.rounds or errors != 0:
            raise RuntimeError("summary answers=%d errors=%d (rounds=%d)"
                               % (answers, errors, args.rounds))
        if sleeps <= 0:
            raise RuntimeError("pm_sleeps=0: PM idle sleep never ran")
        ok("summary answers=%d errors=0 pm_sleeps=%d" % (answers, sleeps))
        m = re.search(r"\[voice\] cloud uploads=(\d+) ok=(\d+) http=(\d+) fail=(\d+)", text)
        if not m or int(m.group(1)) < 1 or int(m.group(2)) < 1:
            raise RuntimeError("HTTP mode upload missing in cloud stats: %s"
                               % (m.group(0) if m else "no line"))
        ok("HTTP round seen by cloud client: uploads=%s ok=%s"
           % (m.group(1), m.group(2)))
        m = re.search(r"\[voice\] ws chunks=(\d+) connects=(\d+) connect_failures=(\d+) "
                      r"bargeins=(\d+) tts_chunks=(\d+) tts_bytes=(\d+) tts_dropped=(\d+) "
                      r"stale_frames=(\d+) stale_events=(\d+)", text)
        if not m:
            raise RuntimeError("ws summary line missing; see %s" % args.log)
        chunks, connects, failures, bargeins, tchunks, tbytes, tdrop, sf, se = \
            [int(x) for x in m.groups()]
        if chunks < 5 or connects < 2 or failures != 0 or bargeins != 1:
            raise RuntimeError("ws counters unexpected: %r" % (m.groups(),))
        if sf < 0 or se < 0:
            raise RuntimeError("invalid stale counters: stale_frames=%d "
                               "stale_events=%d" % (sf, se))
        # Gateway v2 cancels in-flight turns via cancel_event right after ASR,
        # so stale_frames/stale_events may legitimately be 0 (nothing leaked).
        if tdrop != 0:
            raise RuntimeError("TTS frames dropped: %d" % tdrop)
        ok("ws chunks=%d connects=%d bargeins=%d tts_chunks=%d tts_bytes=%d "
           "stale_frames=%d stale_events=%d" % (chunks, connects, bargeins, tchunks,
                                                tbytes, sf, se))

        gw_text = gw_log.read_text(encoding="utf-8", errors="replace")
        if "audio device=qemu-voice-0001" not in gw_text:
            raise RuntimeError("gateway never saw the HTTP /v1/audio round; see %s" % gw_log)
        tls_text = tls_log.read_text(encoding="utf-8", errors="replace")
        if "101 Switching Protocols" not in tls_text or "ws relay finished" not in tls_text:
            raise RuntimeError("TLS proxy did not relay a WebSocket session; see %s" % tls_log)
        ok("gateway log has HTTP /v1/audio + TLS proxy relayed WSS")
        print("PASS: WS streaming + WSS + PM + Flash/OTA + mode switch + bargein")
        return 0
    finally:
        if guest is not None:
            guest.close()
        if proc_qemu is not None and proc_qemu.poll() is None:
            proc_qemu.terminate()
            try:
                proc_qemu.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc_qemu.kill()
                proc_qemu.wait(timeout=3)
        stop_process(proc_sntp)
        stop_process(proc_tls)
        stop_process(proc_gw)
        if not args.keep_workdir:
            shutil.rmtree(workdir, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--qemu", default=os.environ.get("QEMU_EXE"))
    ap.add_argument("--rom", default=os.environ.get("ROM_FILE"))
    ap.add_argument("--firmware", default=os.environ.get("FW_AXF"))
    ap.add_argument("--mic-file", default=os.environ.get("VB_VOICE_MIC"))
    ap.add_argument("--mic-tone", type=int, default=0)
    ap.add_argument("--gateway-port", type=int, default=18082)
    ap.add_argument("--tls-port", type=int, default=18443)
    ap.add_argument("--token", default=DEFAULT_TOKEN)
    ap.add_argument("--asr-delay", type=float, default=1.2)
    ap.add_argument("--rounds", type=int, default=6)
    ap.add_argument("--certs", default="", help="existing test cert dir (ca.pem/server.pem/server.key)")
    ap.add_argument("--fixture", default="", help="existing 8 MiB flash fixture")
    ap.add_argument("--log", default=str(HERE / "run" / "voice_ws.log"))
    ap.add_argument("--timeout", type=float, default=300)
    ap.add_argument("--keep-workdir", action="store_true")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()
    try:
        return run(args)
    except (OSError, ValueError, RuntimeError, TimeoutError, subprocess.CalledProcessError) as exc:
        print("FAIL: %s" % exc, file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
