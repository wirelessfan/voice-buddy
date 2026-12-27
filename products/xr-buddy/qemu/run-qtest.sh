#!/usr/bin/env bash
# Run the xr-buddy QEMU self-test: audio playback/capture, TIMER/WDG/GPIO/
# I2C/ADC/RTC, SPI/PWM/I2S, SD block read/write and virtual WIFIC networking
# (DHCP + HTTP round trips to the P0 gateway contract: /v1/chat and /v1/audio),
# then verify the raw DAC output contains the 1 kHz test tone. A 2 MiB raw SD
# image is created under $OUT_DIR on first run and passed with -drive if=sd.
#
# Usage:
#   bash run-qtest.sh
# Environment overrides:
#   QEMU_EXE, ROM_FILE, FW_AXF, OUT_DIR, RUN_TIMEOUT, EXTRA_QEMU_ARGS
#   PYTHON         interpreter for the mock and the tone check (python3 on Linux)
#   VB_QEMU_MOCK   1 (default): start mock_ai.py on 127.0.0.1:$MOCK_PORT, which the
#                  guest reaches as 10.0.2.2; 0: the firmware talks to a gateway
#                  on the host directly (firmware built with VB_NET_SERVER_PORT)
#   MOCK_PORT      default 18080
#   MOCK_ARGS      extra arguments for mock_ai.py, e.g. "--upstream http://host:18082"
set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
if [ -z "${QEMU_EXE:-}" ]; then
    if [ -x "$HERE/bin/qemu-system-arm.exe" ]; then
        QEMU_EXE="$HERE/bin/qemu-system-arm.exe"
    else
        QEMU_EXE="/d/bw/qemu-riscv-ext/build-mingw-xr872/qemu-system-arm.exe"
    fi
fi
if [ -z "${ROM_FILE:-}" ]; then
    if [ -r "$HERE/rom/xr872_rom.bin" ]; then
        ROM_FILE="$HERE/rom/xr872_rom.bin"
    else
        ROM_FILE="${TEMP:-/tmp}/vb-rom/xr872_rom.bin"
    fi
fi
FW_AXF="${FW_AXF:-$HERE/fw/gcc/vb_qemu.axf}"
if [ ! -r "$FW_AXF" ] && [ -r "$HERE/fw/vb_qemu.axf" ]; then
    FW_AXF="$HERE/fw/vb_qemu.axf"
fi
OUT_DIR="${OUT_DIR:-$HERE/run}"
RUN_TIMEOUT="${RUN_TIMEOUT:-40}"
VB_QEMU_MOCK="${VB_QEMU_MOCK:-1}"
MOCK_PORT="${MOCK_PORT:-18080}"
MOCK_ARGS="${MOCK_ARGS:-}"
PYTHON="${PYTHON:-python}"

if [ -d /d/bw/msys64/mingw64/bin ] && [[ "$QEMU_EXE" != "$HERE/bin/"* ]]; then
    export PATH="/d/bw/msys64/mingw64/bin:$PATH"
fi

if [ ! -x "$QEMU_EXE" ]; then echo "QEMU not found: $QEMU_EXE" >&2; exit 2; fi
if [ ! -r "$ROM_FILE" ]; then echo "ROM image not found: $ROM_FILE" >&2; exit 2; fi
if [ ! -r "$FW_AXF" ];  then echo "Firmware not found: $FW_AXF" >&2; exit 2; fi

mkdir -p "$OUT_DIR" || exit 2
SPK="$OUT_DIR/spk.pcm"
LOG="$OUT_DIR/qtest.log"
SD_IMG="$OUT_DIR/sd.img"
: > "$SPK"
if [ ! -f "$SD_IMG" ]; then
    dd if=/dev/zero of="$SD_IMG" bs=1024 count=2048 2>/dev/null || exit 2
fi

# Start the mock AI HTTP gateway (guest reaches it as 10.0.2.2:18080).
PYTHON="${PYTHON:-python}"
MOCK_PID=""
cleanup() {
    if [ -n "$MOCK_PID" ]; then
        kill "$MOCK_PID" 2>/dev/null
        wait "$MOCK_PID" 2>/dev/null
    fi
}
trap cleanup EXIT
if [ "$VB_QEMU_MOCK" = 1 ]; then
    if command -v "$PYTHON" >/dev/null 2>&1 && [ -r "$HERE/mock_ai.py" ]; then
        # MOCK_ARGS is a word list on purpose
        "$PYTHON" "$HERE/mock_ai.py" "$MOCK_PORT" $MOCK_ARGS > "$OUT_DIR/mock_ai.log" 2>&1 &
        MOCK_PID=$!
        for _ in 1 2 3 4 5 6 7 8 9 10; do
            "$PYTHON" -c "import socket,sys; s=socket.socket(); s.settimeout(0.2); sys.exit(0 if s.connect_ex(('127.0.0.1',int(sys.argv[1])))==0 else 1)" "$MOCK_PORT" && break
            sleep 0.1
        done
    else
        echo "WARN: python or mock_ai.py not found; network test will fail" >&2
    fi
fi

# Optionally add -icount shift=1,align=off,sleep=off for fully deterministic
# instruction-driven timing; wall-clock mode is faster and passes reliably.
timeout "$RUN_TIMEOUT" "$QEMU_EXE" \
    -M xr872 -nographic -semihosting \
    -audiodev none,id=a \
    -global "xr872-soc.rom-file=$ROM_FILE" \
    -kernel "$FW_AXF" \
    -drive "if=sd,file=$SD_IMG,format=raw" \
    -global xr872-codec.mic-tone=1000 \
    -global "xr872-codec.spk-file=$SPK" \
    -netdev user,id=net0 \
    ${EXTRA_QEMU_ARGS:-} \
    > "$LOG" 2>&1
rc=$?
tr -d '\r' < "$LOG" | grep -E '\[qtest\]|EXITCODE|underrun' | tail -32

if ! grep -q '\[qtest\] passed (result 0x0)' "$LOG"; then
    echo "FAIL: qtest did not pass (qemu rc=$rc)" >&2
    exit 1
fi
if ! grep -q 'EXITCODE=0' "$LOG"; then
    echo "FAIL: guest did not exit cleanly" >&2
    exit 1
fi

"$PYTHON" - "$SPK" <<'PY'
import struct, sys
data = open(sys.argv[1], 'rb').read()
n = len(data) // 2
s = struct.unpack('<%dh' % n, data[:n * 2])
nz = next((i for i, v in enumerate(s) if v != 0), None)
if nz is None:
    raise SystemExit('FAIL: DAC output is silent')
seg = s[nz:nz + 16000]
peak = max(abs(v) for v in seg)
cross = sum(1 for i in range(1, len(seg)) if seg[i - 1] < 0 <= seg[i])
if not (970 <= cross <= 1030 and peak >= 7000):
    raise SystemExit('FAIL: unexpected tone (hz=%d, peak=%d)' % (cross, peak))
print('PASS: playback tone ~%d Hz, peak %d, %d PCM frames' % (cross, peak, n))
PY
