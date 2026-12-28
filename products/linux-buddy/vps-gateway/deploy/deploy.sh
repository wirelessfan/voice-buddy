#!/usr/bin/env bash
# Continuous deployment of the voice-buddy gateway on the VPS (pull model, no secrets).
#
# Started by voice-buddy-deploy.timer. Each run:
#   1. fetch <ref> from GitHub and compare it with the last commit this script deployed;
#   2. do nothing unless the head changed, and classify the change:
#        gateway   runtime files of the gateway (code, unit, deploy kit)
#        firmware  the xr-buddy QEMU regression (products/xr-buddy/qemu)
#   3. wait until every CI check run of that commit succeeded (public GitHub API);
#   4. gateway: run the unit tests on the VPS, install, restart, wait for /healthz and
#      run selfcheck.py through the public route;
#   5. firmware: install the QEMU kit built for that commit (GitHub Release qemu-<sha>);
#   6. boot the firmware under QEMU against this gateway after either change
#      (qemu_check.sh), when a kit is installed: the device side of the contract;
#   7. roll back what a failing step replaced, and do not retry that commit.
#
#   deploy.sh [--force] [--stub] [--ref <branch>]
#       --force redeploys the head and reruns the QEMU check; the kit stays as installed.
#       --stub  skips real upstream LLM/ASR calls in selfcheck.py and skips qemu_check.sh.
#
# The timer runs a copy of this script from /opt/voice-buddy-deploy/bin (bootstrap.sh
# puts it there); after a successful deploy the copy is replaced by the version of
# the commit just deployed.
# Environment overrides: REPO_SLUG, GITHUB_API, PUBLIC_BASE, STATE_DIR, INSTALL_ROOT,
# ENV_FILE, QEMU_KIT (and RELEASE_BASE for qemu-kit.sh).
set -euo pipefail

HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
GATEWAY_PATH=products/linux-buddy/vps-gateway
QEMU_PATH=products/xr-buddy/qemu
DEPLOY_ROOT=${DEPLOY_ROOT:-/opt/voice-buddy-deploy}
BIN_DIR=$DEPLOY_ROOT/bin
# The timer starts a copy of this script from BIN_DIR, outside the checkout: step 5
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
STUB=${VB_DEPLOY_STUB:-0}
while [ $# -gt 0 ]; do
    case "$1" in
        --force) FORCE=1 ;;
        --stub) STUB=1 ;;
        --ref) REF=${2:?--ref needs a branch name}; shift ;;
        *) echo "usage: deploy.sh [--force] [--stub] [--ref <branch>]" >&2; exit 2 ;;
    esac
    shift
done

REPO_SLUG=${REPO_SLUG:-wirelessfan/voice-buddy}
API=${GITHUB_API:-https://api.github.com}/repos/$REPO_SLUG
STATE_DIR=${STATE_DIR:-/var/lib/voice-buddy-deploy}
INSTALL_ROOT=${INSTALL_ROOT:-/opt/voice-buddy-gateway}
ENV_FILE=${ENV_FILE:-/etc/voice-buddy/gateway.env}
PUBLIC_BASE=${PUBLIC_BASE:-http://127.0.0.1/voice-buddy}
QEMU_KIT=${QEMU_KIT:-/opt/voice-buddy-qemu}
SERVICE=voice-buddy-gateway.service
# deploy_vps.sh and the rollback replace this directory wholesale: refuse anything unexpected.
case "$INSTALL_ROOT" in
    */voice-buddy-gateway|*/voice-buddy-gateway-staging) ;;
    *) echo "refusing INSTALL_ROOT=$INSTALL_ROOT" >&2; exit 2 ;;
esac

log() { printf '[voice-buddy-deploy] %s\n' "$*"; }
short() { printf '%s' "${1:0:7}"; }

# old new -> the change classes, space separated: "gateway" when GitHub lists a runtime
# file of the gateway (code, unit, deploy kit), "firmware:<sha>" when a file that
# triggers xr-buddy-qemu.yml changed (non-doc files under products/xr-buddy/qemu/,
# products/xr-buddy/port/ or sdk/common/, the ROM archive, or the workflow
# itself), with <sha> set to the latest commit in
# old..new that touched those files so qemu-<sha> matches the published Release.
# Documentation, tests and probes do not count.
changed_sets() {
    local body
    body=$(curl -fsS -m 30 "$API/compare/$1...$2" 2>/dev/null) || return 1
    printf '%s' "$body" | python3 -c '
import json, sys, urllib.request

api, target, gateway_path, qemu_path = sys.argv[1:5]
runtime = ("voice_gateway.py", "ai_adapter.py", "memory_store.py", "mailbox.py", "wechat_wecom_adapter.py", "deploy_vps.sh", "voice-buddy-gateway.service", "deploy/")
gateway = gateway_path + "/"
firmware = qemu_path + "/"
# the firmware build also compiles port/ and the common sources it links
firmware_roots = (qemu_path + "/", "products/xr-buddy/port/", "sdk/common/")
firmware_extra = ("tools/xr872-qemu-portable.zip", ".github/workflows/xr-buddy-qemu.yml")

def is_firmware(name):
    if name in firmware_extra:
        return True
    return any(name.startswith(root) for root in firmware_roots) and not name.endswith(".md")

try:
    data = json.load(sys.stdin)
    files = [f["filename"] for f in data.get("files", [])]
except ValueError:
    sys.exit(1)

sets = []
if any(name.startswith(gateway + r) for name in files for r in runtime):
    sets.append("gateway")
if any(is_firmware(name) for name in files):
    kit_sha = target
    commits = [c["sha"] for c in data.get("commits", []) if "sha" in c]
    if len(commits) > 1:
        kit_sha = None
        for sha in reversed(commits):
            req = urllib.request.Request(
                f"{api}/commits/{sha}",
                headers={"User-Agent": "voice-buddy-deploy"},
            )
            try:
                with urllib.request.urlopen(req, timeout=30) as resp:
                    cfiles = [f["filename"] for f in json.load(resp).get("files", [])]
            except Exception:
                sys.exit(1)
            if any(is_firmware(name) for name in cfiles):
                kit_sha = sha
                break
        if not kit_sha:
            kit_sha = target
    sets.append("firmware:" + kit_sha)
print(" ".join(sets))
' "$API" "$2" "$GATEWAY_PATH" "$QEMU_PATH"
}

# commit -> success | pending | failed <details> | none (no check run covers it) |
#          unknown (API unreachable or rate limited)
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
if not runs:
    print("none")
elif any(r["status"] != "completed" for r in runs):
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
gateway_replaced=0
kit_replaced=0
rollback() {
    log "rolling back to the previous installation"
    if [ "$gateway_replaced" = 1 ]; then
        rm -rf "$INSTALL_ROOT"
        mv "$INSTALL_ROOT.prev" "$INSTALL_ROOT"
        systemctl restart "$SERVICE" || true
    fi
    if [ "$kit_replaced" = 1 ] && [ -d "$QEMU_KIT.prev" ]; then
        rm -rf "$QEMU_KIT"
        mv "$QEMU_KIT.prev" "$QEMU_KIT"
        log "QEMU kit restored"
    fi
    rm -f "$STATE_DIR/kit_pending_sha"
    echo "$target" > "$STATE_DIR/failed_sha"
}

# Record success first: a problem in the cleanup must never look like "not deployed",
# or the timer would reinstall (and restart) on every tick.
finish() {
    echo "$target" > "$STATE_DIR/deployed_sha"
    rm -f "$STATE_DIR/failed_sha"
    rm -rf "$INSTALL_ROOT.prev" "$QEMU_KIT.prev"
    log "deployed $(short "$target")"
    # Bring the copy the timer runs to the commit just deployed, but only after a
    # successful deploy, so a failing deploy kit can never replace it. The new file
    # is renamed into place: the script running now is never the one changed under it.
    if [ -d "$BIN_DIR" ]; then
        if [ "$HERE" = "$BIN_DIR" ]; then kit_src=$GATEWAY_DIR/deploy/deploy.sh; else kit_src=$HERE/deploy.sh; fi
        if ! cmp -s "$kit_src" "$BIN_DIR/deploy.sh"; then
            install -m 755 "$kit_src" "$BIN_DIR/deploy.sh.new" && mv -f "$BIN_DIR/deploy.sh.new" "$BIN_DIR/deploy.sh"
            log "deploy kit copy updated to $(short "$target")"
        fi
    fi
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
kit_pending=$(cat "$STATE_DIR/kit_pending_sha" 2>/dev/null || true)
if [ "$FORCE" -eq 0 ]; then
    [ "$target" = "$failed" ] && exit 0
    [ "$target" = "$deployed" ] && [ -z "$kit_pending" ] && exit 0
fi
log "$(short "$target") on $REF (deployed: $(short "${deployed:-none}"))"

# 2. what the change touches
gateway_work=0
firmware_work=0
kit_sha=
if [ "$FORCE" -eq 1 ] || [ -z "$deployed" ]; then
    gateway_work=1
elif ! sets=$(changed_sets "$deployed" "$target"); then
    log "could not compare $(short "$deployed")..$(short "$target") on GitHub (network); retrying on the next tick"
    exit 0
else
    for tok in $sets; do
        case "$tok" in
            gateway) gateway_work=1 ;;
            firmware:*) firmware_work=1; kit_sha=${tok#firmware:} ;;
        esac
    done
fi
# Which kit to install: the release of the latest firmware commit in deployed..target.
# A kit that could not be downloaded yet stays pending, also when main moved on with
# gateway-only changes (its release is the one for the pending commit), and a kit
# pending for the deployed commit is fetched again on the next tick.
if [ "$firmware_work" = 0 ] && [ -n "$kit_pending" ]; then
    firmware_work=1
    kit_sha=$kit_pending
fi
log "change: gateway=$gateway_work firmware=$firmware_work${kit_sha:+ kit=$(short "$kit_sha")}"

# 3. CI gate: deploy only commits whose check runs all passed. A commit that no
#    workflow covers has no check run and is not gated.
verdict=$(ci_verdict "$target")
case "$verdict" in
    success|none) ;;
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

# 4. the checkout everything below runs from: the gateway and the QEMU regression
if ! timeout 60 git -C "$REPO_DIR" sparse-checkout set "$GATEWAY_PATH" "$QEMU_PATH" ||
   ! timeout 120 git -C "$REPO_DIR" checkout -q --detach "$target"; then
    log "could not check out $(short "$target") (network); retrying on the next tick"
    exit 0
fi

# 5. gateway: the tests run here, on the VPS, with the code about to be installed,
#    then the service is switched and proven through the public route
if [ "$gateway_work" = 1 ]; then
    if ! (cd "$GATEWAY_DIR" && python3 -m unittest discover -s tests) > "$STATE_DIR/unittest.log" 2>&1; then
        log "unit tests failed: $(grep -E '^(FAILED|OK)' "$STATE_DIR/unittest.log" | tail -n 1)"
        echo "$target" > "$STATE_DIR/failed_sha"
        exit 1
    fi
    if [ -d "$INSTALL_ROOT" ]; then
        rm -rf "$INSTALL_ROOT.prev"
        cp -a "$INSTALL_ROOT" "$INSTALL_ROOT.prev"
        gateway_replaced=1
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
    selfcheck_args=(--base "$PUBLIC_BASE" --env "$ENV_FILE")
    [ "$STUB" = 1 ] && selfcheck_args+=(--stub)
    if ! python3 "$GATEWAY_DIR/deploy/selfcheck.py" "${selfcheck_args[@]}"; then
        rollback
        exit 1
    fi
fi

# 6. firmware: the QEMU kit of the commit that has the release, then the device
#    side of the contract
if [ "$firmware_work" = 1 ]; then
    echo "$kit_sha" > "$STATE_DIR/kit_pending_sha"
    # a kit installed by hand (qemu-kit.sh --release) or in an earlier run that
    # stopped after installing must not be downloaded again
    installed_kit=$(sed -n 's/^VB_FW_COMMIT=//p' "$QEMU_KIT/kit.env" 2>/dev/null | tail -n 1)
    if [ -n "$installed_kit" ] && [ "${kit_sha#"$installed_kit"}" != "$kit_sha" ]; then
        # installed by hand or in a run that stopped after installing: if the kit
        # that was replaced is still kept, a failing check puts it back
        if [ -d "$QEMU_KIT.prev" ]; then kit_replaced=1; fi
        log "QEMU kit for $(short "$kit_sha") is already installed"
    elif ! bash "$GATEWAY_DIR/deploy/qemu-kit.sh" --release "qemu-$kit_sha" > "$STATE_DIR/qemu-kit.log" 2>&1; then
        log "QEMU kit for $(short "$kit_sha") not installed: $(tail -n 1 "$STATE_DIR/qemu-kit.log"); retrying on the next tick"
        finish
        exit 0
    else
        kit_replaced=1
        log "QEMU kit installed: $(tr '\n' ' ' < "$QEMU_KIT/kit.env")"
    fi
fi
if [ "$gateway_work" = 1 ] || [ "$firmware_work" = 1 ]; then
    if [ "$STUB" = 1 ]; then
        log "stub mode: skipping qemu_check.sh"
    elif ! bash "$GATEWAY_DIR/deploy/qemu_check.sh" > "$STATE_DIR/qemu-check.log" 2>&1; then
        log "firmware regression failed: $(tail -n 1 "$STATE_DIR/qemu-check.log")"
        rollback
        exit 1
    else
        log "$(tail -n 1 "$STATE_DIR/qemu-check.log")"
    fi
fi

# 7. done
rm -f "$STATE_DIR/kit_pending_sha"
finish
