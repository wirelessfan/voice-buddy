#!/usr/bin/env bash
# Install the gateway files on the VPS. Secrets are created separately.
set -euo pipefail
umask 077

ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
INSTALL_ROOT=${INSTALL_ROOT:-/opt/voice-buddy-gateway}
ENV_DIR=${ENV_DIR:-/etc/voice-buddy}

if [[ $(id -u) -ne 0 ]]; then
    printf 'Run as root on the VPS.\n' >&2
    exit 1
fi

id voicebuddy >/dev/null 2>&1 || useradd --system --home-dir "$INSTALL_ROOT" \
    --shell /usr/sbin/nologin voicebuddy
install -d -m 755 "$INSTALL_ROOT" "$ENV_DIR" /var/log/voice-buddy
install -m 755 "$ROOT/voice_gateway.py" "$INSTALL_ROOT/voice_gateway.py"
install -m 644 "$ROOT/voice-buddy-gateway.service" \
    /etc/systemd/system/voice-buddy-gateway.service
if [[ ! -f "$ENV_DIR/gateway.env" ]]; then
    install -m 600 "$ROOT/gateway.env.example" "$ENV_DIR/gateway.env"
fi
chown -R voicebuddy:voicebuddy "$INSTALL_ROOT" /var/log/voice-buddy
chmod 600 "$ENV_DIR/gateway.env"
systemctl daemon-reload
systemctl enable --now voice-buddy-gateway.service
systemctl --no-pager --full status voice-buddy-gateway.service
