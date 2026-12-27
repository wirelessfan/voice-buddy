#!/usr/bin/env bash
# Device-firmware regression against the gateway running on this host.
#
# Boots the xr-buddy QEMU firmware under the custom qemu-system-arm (machine
# "xr872") so that its network self-test reaches the gateway on its loopback
# port (QEMU user-mode networking exposes the host to the guest as 10.0.2.2).
# Every qtest check must pass: audio, peripherals, and the P0 contract over
# HTTP (/v1/chat, /v1/audio, a rejected codec). deploy.sh runs it after every
# gateway or firmware change; run it by hand after installing a kit (qemu-kit.sh).
#
#   qemu_check.sh          exit 0 when the firmware passed, or no kit is installed
#
# The last line of the output is the verdict; run-qtest.sh's output is kept
# under $OUT_DIR/qemu-check.log.
set -euo pipefail

HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
REPO_DIR=${REPO_DIR:-$(cd -- "$HERE/../../../.." && pwd)}
KIT=${QEMU_KIT:-/opt/voice-buddy-qemu}
OUT_DIR=${OUT_DIR:-/var/lib/voice-buddy-deploy/qemu}
ENV_FILE=${ENV_FILE:-/etc/voice-buddy/gateway.env}
RUN_TIMEOUT=${RUN_TIMEOUT:-120}

log() { printf '[qemu-check] %s\n' "$*"; }

if [ ! -x "$KIT/bin/qemu-system-arm" ] || [ ! -r "$KIT/rom/xr872_rom.bin" ] ||
   [ ! -r "$KIT/fw/vb_qemu-gw.axf" ]; then
    log "no QEMU kit under $KIT; firmware regression skipped"
    exit 0
fi
port=$(sed -n 's/^VB_GATEWAY_PORT=//p' "$ENV_FILE" 2>/dev/null | tr -d "\"'" | tail -n 1)
port=${port:-18082}
kit_port=$(sed -n 's/^VB_NET_PORT=//p' "$KIT/kit.env" 2>/dev/null | tail -n 1)
if [ -n "$kit_port" ] && [ "$kit_port" != "$port" ]; then
    log "firmware regression FAILED: the kit's firmware talks to port $kit_port, the gateway listens on $port (rebuild the kit with VB_NET_PORT=$port)"
    exit 1
fi
if ! curl -fsS -m 5 "http://127.0.0.1:$port/healthz" >/dev/null 2>&1; then
    log "firmware regression FAILED: gateway not answering on 127.0.0.1:$port"
    exit 1
fi
log "kit $(sed -n 's/^VB_QEMU_COMMIT=//p' "$KIT/kit.env" 2>/dev/null | cut -c1-7)/$(sed -n 's/^VB_FW_COMMIT=//p' "$KIT/kit.env" 2>/dev/null | cut -c1-7), gateway 127.0.0.1:$port"

install -d -m 755 "$OUT_DIR"
if QEMU_EXE="$KIT/bin/qemu-system-arm" ROM_FILE="$KIT/rom/xr872_rom.bin" FW_AXF="$KIT/fw/vb_qemu-gw.axf" \
   OUT_DIR="$OUT_DIR" RUN_TIMEOUT="$RUN_TIMEOUT" PYTHON=python3 VB_QEMU_MOCK=0 \
   bash "$REPO_DIR/products/xr-buddy/qemu/run-qtest.sh" > "$OUT_DIR/qemu-check.log" 2>&1; then
    log "firmware regression passed: $(grep -a '\[qtest\] net passed' "$OUT_DIR/qemu-check.log" | tail -n 1)"
else
    log "firmware regression FAILED (see $OUT_DIR/qemu-check.log):"
    grep -a -E '\[qtest\].*(FAILED|failed|want|no response|link down)|FAIL|not found' "$OUT_DIR/qemu-check.log" | tail -n 6 | sed 's/^/[qemu-check]   /'
    exit 1
fi
