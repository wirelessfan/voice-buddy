#!/usr/bin/env bash
# Continuous deployment of the voice-buddy gateway on the VPS (pull model, no secrets).
#
# Started by voice-buddy-deploy.timer. Each run:
#   1. fetch <ref> from GitHub and compare it with the last commit this script deployed;
#   2. do nothing unless the head changed and the change touches this gateway directory;
#   3. wait until every CI check run of that commit succeeded (public GitHub API);
#   4. run the gateway unit tests on the VPS;
#   5. install, restart, wait for /healthz and run selfcheck.py through the public route;
#   6. roll back to the previous installation when a step fails, and do not retry that commit.
#
#   deploy.sh [--force] [--ref <branch>]      --force redeploys the current head
#
# The timer runs the installed copy /opt/voice-buddy-deploy/bin/deploy.sh (bootstrap.sh
# puts it there), which is refreshed from the checkout only after a successful deploy.
# Environment overrides: REPO_SLUG, PUBLIC_BASE, STATE_DIR, INSTALL_ROOT, ENV_FILE.
set -euo pipefail

HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
GATEWAY_PATH=products/linux-buddy/vps-gateway
DEPLOY_ROOT=${DEPLOY_ROOT:-/opt/voice-buddy-deploy}
BIN_DIR=$DEPLOY_ROOT/bin
# The timer starts a copy of this script from BIN_DIR, outside the checkout: step 4
# rewrites the checkout and bash reads scripts lazily, so the running file must not be
# one that changes under it. Started from the checkout (bootstrap, manual runs), the
# locations are derived from this file instead.
if [ "$HERE" = "$BIN_DIR" ]; then
    REPO_DIR=${REPO_DIR:-$DEPLOY_ROOT/repo}
    GATEWAY_DIR=$REPO_DIR/$GATEWAY_PATH
else
    GATEWAY_DIR=$(cd -- "$HERE/.." && pwd)
    REPO_DIR=${REPO_DIR:-$(cd -- "$GATEWAY_DIR/../../.." && pwd)}
fi
REF=main
FORCE=0
while [ $# -gt 0 ]; do
    case "$1" in
        --force) FORCE=1 ;;
        --ref) REF=${2:?--ref needs a branch name}; shift ;;
        *) echo "usage: deploy.sh [--force] [--ref <branch>]" >&2; exit 2 ;;
    esac
    shift
done

REPO_SLUG=${REPO_SLUG:-wirelessfan/voice-buddy}
API=https://api.github.com/repos/$REPO_SLUG
STATE_DIR=${STATE_DIR:-/var/lib/voice-buddy-deploy}
INSTALL_ROOT=${INSTALL_ROOT:-/opt/voice-buddy-gateway}
ENV_FILE=${ENV_FILE:-/etc/voice-buddy/gateway.env}
PUBLIC_BASE=${PUBLIC_BASE:-http://127.0.0.1/voice-buddy}
SERVICE=voice-buddy-gateway.service
# deploy_vps.sh and the rollback replace this directory wholesale: refuse anything unexpected.
case "$INSTALL_ROOT" in
    */voice-buddy-gateway|*/voice-buddy-gateway-staging) ;;
    *) echo "refusing INSTALL_ROOT=$INSTALL_ROOT" >&2; exit 2 ;;
esac

log() { printf '[voice-buddy-deploy] %s\n' "$*"; }
short() { printf '%s' "${1:0:7}"; }

# compare old new: exit 0 when GitHub lists a runtime file of the gateway (code, unit,
# deploy kit). Documentation, tests and probes under the same directory do not restart it.
gateway_changed() {
    local body
    body=$(curl -fsS -m 30 "$API/compare/$1...$2" 2>/dev/null) || return 1
    printf '%s' "$body" | python3 -c '
import json, sys
runtime = ("voice_gateway.py", "deploy_vps.sh", "voice-buddy-gateway.service", "deploy/")
prefix = "'"$GATEWAY_PATH"'/"
try:
    files = [f["filename"] for f in json.load(sys.stdin).get("files", [])]
except ValueError:
    sys.exit(1)
sys.exit(0 if any(name.startswith(prefix + r) for name in files for r in runtime) else 1)
'
}

# commit -> success | pending | failed <details> | unknown (API unreachable or rate limited)
ci_verdict() {
    local body
    body=$(curl -fsS -m 30 "$API/commits/$1/check-runs?per_page=100" 2>/dev/null) || { echo unknown; return; }
    printf '%s' "$body" | python3 -c '
import json, sys
good = ("success", "skipped", "neutral")
try:
    runs = json.load(sys.stdin).get("check_runs", [])
except ValueError:
    print("unknown")
    sys.exit(0)
if not runs or any(r["status"] != "completed" for r in runs):
    print("pending")
elif all(r.get("conclusion") in good for r in runs):
    print("success")
else:
    print("failed " + ", ".join("%s=%s" % (r["name"], r.get("conclusion")) for r in runs if r.get("conclusion") not in good))
'
}

wait_healthy() {
    local port i
    port=$(sed -n 's/^VB_GATEWAY_PORT=//p' "$ENV_FILE" 2>/dev/null | tr -d "\"'" | tail -n 1)
    for i in $(seq 1 40); do
        if curl -fsS -m 2 "http://127.0.0.1:${port:-18082}/healthz" >/dev/null 2>&1; then return 0; fi
        sleep 0.5
    done
    return 1
}

install -d -m 755 "$STATE_DIR"
exec 9>"$STATE_DIR/lock"
flock -n 9 || { log "another deploy is running"; exit 0; }
target=unknown
rollback() {
    log "rolling back to the previous installation"
    if [ -d "$INSTALL_ROOT.prev" ]; then
        rm -rf "$INSTALL_ROOT"
        mv "$INSTALL_ROOT.prev" "$INSTALL_ROOT"
    fi
    systemctl restart "$SERVICE" || true
    echo "$target" > "$STATE_DIR/failed_sha"
}

# 1. head of <ref> on GitHub versus what this host runs. Failing to reach GitHub
#    (cross-border TLS resets happen) is not a deploy failure: the next tick retries.
if ! timeout 60 git -C "$REPO_DIR" fetch -q --depth 1 origin "$REF"; then
    log "could not fetch $REF from GitHub (network); retrying on the next tick"
    exit 0
fi
target=$(git -C "$REPO_DIR" rev-parse FETCH_HEAD)
deployed=$(cat "$STATE_DIR/deployed_sha" 2>/dev/null || true)
failed=$(cat "$STATE_DIR/failed_sha" 2>/dev/null || true)
if [ "$FORCE" -eq 0 ]; then
    [ "$target" = "$deployed" ] && exit 0
    [ "$target" = "$failed" ] && exit 0
fi
log "$(short "$target") on $REF (deployed: $(short "${deployed:-none}"))"

# 2. only changes under the gateway directory cause a restart
if [ "$FORCE" -eq 0 ] && [ -n "$deployed" ] && ! gateway_changed "$deployed" "$target"; then
    log "no gateway files changed; nothing to restart"
    echo "$target" > "$STATE_DIR/deployed_sha"
    exit 0
fi

# 3. CI gate: deploy only commits whose check runs all passed
verdict=$(ci_verdict "$target")
case "$verdict" in
    success) ;;
    pending)
        [ "$(cat "$STATE_DIR/pending_sha" 2>/dev/null || true)" = "$target" ] || \
            log "CI still running for $(short "$target"); will retry"
        echo "$target" > "$STATE_DIR/pending_sha"
        exit 0 ;;
    *)
        log "CI not green for $(short "$target"): $verdict; not deploying"
        exit 0 ;;
esac
rm -f "$STATE_DIR/pending_sha"

# 4. the tests run here, on the VPS, with the code about to be installed
if ! timeout 120 git -C "$REPO_DIR" checkout -q --detach "$target"; then
    log "could not check out $(short "$target") (network); retrying on the next tick"
    exit 0
fi
if ! (cd "$GATEWAY_DIR" && python3 -m unittest discover -s tests) > "$STATE_DIR/unittest.log" 2>&1; then
    log "unit tests failed: $(grep -E '^(FAILED|OK)' "$STATE_DIR/unittest.log" | tail -n 1)"
    echo "$target" > "$STATE_DIR/failed_sha"
    exit 1
fi

# 5. switch the service, then prove it through the public route
if [ -d "$INSTALL_ROOT" ]; then
    rm -rf "$INSTALL_ROOT.prev"
    cp -a "$INSTALL_ROOT" "$INSTALL_ROOT.prev"
fi
if ! bash "$GATEWAY_DIR/deploy_vps.sh" > "$STATE_DIR/install.log" 2>&1; then
    log "install failed: $(tail -n 3 "$STATE_DIR/install.log" | tr '\n' ' ')"
    rollback
    exit 1
fi
if ! wait_healthy; then
    log "gateway did not answer /healthz; see journalctl -u $SERVICE"
    rollback
    exit 1
fi
if ! python3 "$GATEWAY_DIR/deploy/selfcheck.py" --base "$PUBLIC_BASE" --env "$ENV_FILE"; then
    rollback
    exit 1
fi

# 6. done. Record success first: a problem in the cleanup must never look like
#    "not deployed", or the timer would reinstall (and restart) on every tick.
echo "$target" > "$STATE_DIR/deployed_sha"
rm -f "$STATE_DIR/failed_sha"
rm -rf "$INSTALL_ROOT.prev"
log "deployed $(short "$target")"

# Refresh the installed copy of this script only after a successful deploy, so a
# broken deploy kit can never replace the copy the timer runs.
if [ "$HERE" != "$BIN_DIR" ] && [ -d "$BIN_DIR" ] && ! cmp -s "$HERE/deploy.sh" "$BIN_DIR/deploy.sh"; then
    install -m 755 "$HERE/deploy.sh" "$BIN_DIR/deploy.sh"
    log "deploy kit updated to $(short "$target")"
fi
