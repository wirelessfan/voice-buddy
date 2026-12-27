#!/usr/bin/env bash
# One-time installation of the gateway continuous deployment kit on the VPS.
#
#   bash products/linux-buddy/vps-gateway/deploy/bootstrap.sh
#
# Run as root from any checkout of the repository. Creates the sparse clone under
# /opt/voice-buddy-deploy/repo (unless it already exists), installs
# voice-buddy-deploy.timer and performs the first deploy. From then on the timer
# keeps the gateway in step with GitHub main (see deploy.sh).
#
# The QEMU kit of the firmware regression is not part of the repository; install it
# with deploy/qemu-kit.sh <archive> once CI has published one (or after packing it).
set -euo pipefail

HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
DEPLOY_ROOT=/opt/voice-buddy-deploy
REPO_DIR=$DEPLOY_ROOT/repo
REPO_URL=${REPO_URL:-https://github.com/wirelessfan/voice-buddy.git}
DEPLOY_DIR=$REPO_DIR/products/linux-buddy/vps-gateway/deploy

if [[ $(id -u) -ne 0 ]]; then
    printf 'Run as root on the VPS.\n' >&2
    exit 1
fi
if [ "$HERE" != "$DEPLOY_DIR" ]; then
    if [ ! -d "$REPO_DIR/.git" ]; then
        install -d -m 755 "$DEPLOY_ROOT"
        # Shallow and sparse. blob:limit keeps every small file of the head commit local,
        # so the checkout in deploy.sh never needs a lazy fetch from GitHub (the link from
        # the VPS to GitHub is unreliable); only blobs above 1 MB are left out.
        git clone -q --filter=blob:limit=1m --sparse --depth 1 "$REPO_URL" "$REPO_DIR"
    fi
    git -C "$REPO_DIR" sparse-checkout set products/linux-buddy/vps-gateway products/xr-buddy/qemu
    git -C "$REPO_DIR" checkout -q main
fi
install -d -m 755 /var/lib/voice-buddy-deploy "$DEPLOY_ROOT/bin"
install -m 644 "$DEPLOY_DIR/voice-buddy-deploy.service" "$DEPLOY_DIR/voice-buddy-deploy.timer" \
    /etc/systemd/system/
# The timer runs this copy, not the file inside the checkout that deploy.sh rewrites.
install -m 755 "$DEPLOY_DIR/deploy.sh" "$DEPLOY_ROOT/bin/deploy.sh"
systemctl daemon-reload
# The first deploy runs before the timer exists, so no timer instance can race it.
bash "$DEPLOY_ROOT/bin/deploy.sh"
status=$?
systemctl enable --now voice-buddy-deploy.timer
exit "$status"
