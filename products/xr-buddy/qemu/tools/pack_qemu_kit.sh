#!/usr/bin/env bash
# Pack a QEMU kit archive for the VPS regression (deploy/qemu-kit.sh installs it).
#
#   pack_qemu_kit.sh <out.tar.gz> <qemu-system-arm> <xr872_rom.bin> <vb_qemu-gw.axf> \
#                   <gateway port> [<qemu-ext commit>] [<voice-buddy commit>]
#
# Run on Linux (WSL is fine): the emulator is a Linux x86_64 binary and
# sha256sum writes the checksums that qemu-kit.sh verifies on the VPS.
set -euo pipefail

if [ $# -lt 5 ] || [ $# -gt 7 ]; then
    echo "usage: pack_qemu_kit.sh <out.tar.gz> <qemu-system-arm> <xr872_rom.bin> <vb_qemu-gw.axf> <gateway port> [<qemu-ext commit>] [<voice-buddy commit>]" >&2
    exit 2
fi
OUT=$(realpath -m "$1")
PORT=$5
QEMU_COMMIT=${6:-unknown}
FW_COMMIT=${7:-unknown}

STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
install -d "$STAGE/bin" "$STAGE/rom" "$STAGE/fw"
install -m 755 "$2" "$STAGE/bin/qemu-system-arm"
install -m 644 "$3" "$STAGE/rom/xr872_rom.bin"
install -m 644 "$4" "$STAGE/fw/vb_qemu-gw.axf"
printf 'VB_NET_PORT=%s\nVB_QEMU_COMMIT=%s\nVB_FW_COMMIT=%s\n' "$PORT" "$QEMU_COMMIT" "$FW_COMMIT" > "$STAGE/kit.env"
(cd "$STAGE" && sha256sum bin/qemu-system-arm rom/xr872_rom.bin fw/vb_qemu-gw.axf > SHA256SUMS)
rm -f "$OUT"
tar -czf "$OUT" -C "$STAGE" bin rom fw kit.env SHA256SUMS
echo "wrote $OUT ($(du -h "$OUT" | cut -f1)): $(tr '\n' ' ' < "$STAGE/kit.env")"
