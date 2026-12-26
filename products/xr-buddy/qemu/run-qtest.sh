#!/usr/bin/env bash
# Run the xr-buddy QEMU audio bring-up self-test (playback + capture) and
# verify the raw DAC output contains the 1 kHz test tone.
#
# Usage:
#   bash run-qtest.sh
# Environment overrides:
#   QEMU_EXE, ROM_FILE, FW_AXF, OUT_DIR, RUN_TIMEOUT
set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
QEMU_EXE="${QEMU_EXE:-/d/bw/qemu-riscv-ext/build-mingw-xr872/qemu-system-arm.exe}"
ROM_FILE="${ROM_FILE:-$TEMP/vb-rom/xr872_rom.bin}"
FW_AXF="${FW_AXF:-$HERE/fw/gcc/vb_qemu.axf}"
OUT_DIR="${OUT_DIR:-$HERE/run}"
RUN_TIMEOUT="${RUN_TIMEOUT:-40}"

export PATH="/d/bw/msys64/mingw64/bin:$PATH"

if [ ! -x "$QEMU_EXE" ]; then echo "QEMU not found: $QEMU_EXE" >&2; exit 2; fi
if [ ! -r "$ROM_FILE" ]; then echo "ROM image not found: $ROM_FILE" >&2; exit 2; fi
if [ ! -r "$FW_AXF" ];  then echo "Firmware not found: $FW_AXF" >&2; exit 2; fi

mkdir -p "$OUT_DIR" || exit 2
SPK="$OUT_DIR/spk.pcm"
LOG="$OUT_DIR/qtest.log"
: > "$SPK"

# Optionally add -icount shift=1,align=off,sleep=off for fully deterministic
# instruction-driven timing; wall-clock mode is faster and passes reliably.
timeout "$RUN_TIMEOUT" "$QEMU_EXE" \
    -M xr872 -nographic -semihosting \
    -audiodev none,id=a \
    -global "xr872-soc.rom-file=$ROM_FILE" \
    -kernel "$FW_AXF" \
    -global xr872-codec.mic-tone=1000 \
    -global "xr872-codec.spk-file=$SPK" \
    > "$LOG" 2>&1
rc=$?
tr -d '\r' < "$LOG" | grep -E '\[qtest\]|EXITCODE|underrun' | tail -20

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
