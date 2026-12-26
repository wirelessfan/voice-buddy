#!/usr/bin/env bash
# Run the xr-buddy QEMU self-test: audio playback/capture, TIMER/WDG/GPIO/
# I2C/ADC/RTC, SPI/PWM/I2S and SD block read/write, then verify the raw DAC
# output contains the 1 kHz test tone. A 2 MiB raw SD image is created under
# $OUT_DIR on first run and passed with -drive if=sd.
#
# Usage:
#   bash run-qtest.sh
# Environment overrides:
#   QEMU_EXE, ROM_FILE, FW_AXF, OUT_DIR, RUN_TIMEOUT, EXTRA_QEMU_ARGS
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

python - "$SPK" <<'PY'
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
