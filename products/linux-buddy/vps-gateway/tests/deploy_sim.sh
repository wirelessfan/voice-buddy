#!/usr/bin/env bash
# Drive deploy.sh end to end on one host, against a local stand-in for GitHub.
#
#   bash tests/deploy_sim.sh            run as root (CI job deploy-kit, WSL, a VPS)
#
# A bare repository plays origin. A small HTTP server answers the two REST calls
# deploy.sh makes (the file list of a comparison; check-run verdicts read from a
# file) and serves release kits from a directory. A stand-in systemctl starts the
# real gateway; a stand-in QEMU prints the firmware's self-test log and writes the
# tone run-qtest.sh verifies. Every branch of the state machine is driven once and
# the state files, the installed gateway, the installed kit and the copy of
# deploy.sh the timer runs are asserted after each run:
#
#   first deploy without a kit; idle run; CI pending, failed, green;
#   documentation-only commit; kit installed by hand and --force with the check;
#   firmware commit with a release; release missing, then fetched on a later tick;
#   a kit whose firmware fails the check (kit restored, commit not retried);
#   a gateway the firmware rejects (gateway rolled back);
#   the timer's copy of deploy.sh following main.
#
# KIT_ARCHIVE=<voice-buddy-qemu-kit.tar.gz> boots the real emulator and firmware
# instead of the stand-in QEMU (built for port 18082; the broken-kit case is then
# replaced by a good one, the rejection case still runs).
set -euo pipefail

HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
GATEWAY_DIR=$(cd -- "$HERE/.." && pwd)
REPO_ROOT=$(cd -- "$GATEWAY_DIR/../../.." && pwd)
DEPLOY=$GATEWAY_DIR/deploy
PACK=$REPO_ROOT/products/xr-buddy/qemu/tools/pack_qemu_kit.sh
QEMU_DIR=products/xr-buddy/qemu
GATEWAY_PATH=products/linux-buddy/vps-gateway
UNIT=/etc/systemd/system/voice-buddy-gateway.service
PORT=18082

[ "$(id -u)" -eq 0 ] || { echo "deploy_sim: run as root" >&2; exit 1; }
for c in git curl python3 flock sha256sum ldd useradd; do
    command -v "$c" >/dev/null || { echo "deploy_sim: $c is missing" >&2; exit 1; }
done
# the stand-in gateway needs the port the kit's firmware is built for
python3 -c 'import socket, sys; sys.exit(0 if socket.socket().connect_ex(("127.0.0.1", int(sys.argv[1]))) else 1)' "$PORT" || {
    echo "deploy_sim: port $PORT is already in use" >&2; exit 1; }

SIM=$(mktemp -d /tmp/voice-buddy-deploy-sim.XXXXXX)
API_PID=
cleanup() {
    # runs on every exit, including one caused by set -e: no step may stop the next
    set +e
    [ -n "$API_PID" ] && kill "$API_PID" 2>/dev/null
    [ -f "$SIM/gateway.pid" ] && kill "$(cat "$SIM/gateway.pid")" 2>/dev/null
    # undo what deploy_vps.sh created on this host; what existed before is kept
    [ -n "${SIM_USER:-}" ] && userdel "$SIM_USER" 2>/dev/null
    [ -n "${SIM_LOG:-}" ] && rm -rf /var/log/voice-buddy
    if [ -n "${UNIT_BACKUP:-}" ]; then mv -f "$UNIT_BACKUP" "$UNIT"; else rm -f "$UNIT"; fi
    [ -n "${SIM_UNITDIR:-}" ] && rmdir /etc/systemd/system 2>/dev/null
    rm -rf "$SIM"
}
trap cleanup EXIT

failures=0
check() {   # check <description> <expected> <actual>
    if [ "$2" = "$3" ]; then
        echo "  ok   $1"
    else
        echo "  FAIL $1: expected [$2], got [$3]"
        failures=$((failures + 1))
    fi
}
state() { cat "$STATE_DIR/$1" 2>/dev/null || echo "-"; }
restarts() { grep -c '^restart ' "$SIM/systemctl.log" 2>/dev/null || true; }
gw_version() { sed -n 's/^# sim //p' "$INSTALL_ROOT/voice_gateway.py" 2>/dev/null | tail -n 1 || true; }
kit_fw() { sed -n 's/^VB_FW_COMMIT=//p' "$QEMU_KIT/kit.env" 2>/dev/null || true; }
count() { grep -c "$1" "$SIM/deploy.log" 2>/dev/null || true; }

# ---------------------------------------------------------------- stand-ins
mkdir -p "$SIM/stubs" "$SIM/releases" "$SIM/opt" "$SIM/etc"
cat > "$SIM/stubs/systemctl" <<'EOF'
#!/usr/bin/env bash
# stand-in for systemctl: logs every call and (re)starts the real gateway
echo "$*" >> "$SIM/systemctl.log"
if [ "${1:-}" = restart ]; then
    [ -f "$SIM/gateway.pid" ] && kill "$(cat "$SIM/gateway.pid")" 2>/dev/null
    set -a; . "$ENV_FILE"; set +a
    # fd 9 is deploy.sh's lock: a service systemd starts would not inherit it either
    nohup python3 "$INSTALL_ROOT/voice_gateway.py" >> "$SIM/gateway.log" 2>&1 </dev/null 9>&- &
    echo $! > "$SIM/gateway.pid"
fi
exit 0
EOF
cat > "$SIM/stubs/qemu-system-arm" <<'EOF'
#!/usr/bin/env bash
# stand-in for qemu-system-arm: lists the machine, and on a run reads the firmware
# file ("tag port result") and prints the self-test log run-qtest.sh expects
if [ "${1:-}" = -M ] && [ "${2:-}" = help ]; then echo "xr872   XR872 (stand-in)"; exit 0; fi
fw="" spk=""
while [ $# -gt 0 ]; do
    case "$1" in
        -kernel) fw=$2; shift ;;
        xr872-codec.spk-file=*) spk=${1#*=} ;;
    esac
    shift
done
read -r tag port result < "$fw"
# like the real firmware, the stand-in carries no device token: a gateway that
# requires one rejects it
if [ "$result" = pass ] && grep -q '^VB_REQUIRE_DEVICE_TOKEN=1' "$ENV_FILE" 2>/dev/null; then
    result=401
fi
printf '[qtest] net: gateway 10.0.2.2:%s (stand-in %s)\n' "$port" "$tag"
if [ "$result" != pass ]; then
    printf '[qtest] net: POST /v1/chat: HTTP %s, want 200 (stand-in)\n[qtest] net FAILED: 10.0.2.2:%s\n' "$result" "$port"
    exit 1
fi
printf '[qtest] net passed: 10.0.2.2:%s, irqs=1\n[qtest] passed (result 0x0)\nEXITCODE=0\n' "$port"
python3 - "$spk" <<'PY'
import math, struct, sys
samples = [int(8000 * math.sin(2 * math.pi * 1000 * n / 16000)) for n in range(16000)]
open(sys.argv[1], "wb").write(struct.pack("<%dh" % len(samples), *samples))
PY
EOF
cat > "$SIM/api.py" <<'EOF'
import http.server, json, os, re, subprocess, sys
sim, origin = sys.argv[1], os.path.join(sys.argv[1], "origin.git")
RUNS = {"success": [{"name": "ci", "status": "completed", "conclusion": "success"}],
        "pending": [{"name": "ci", "status": "in_progress", "conclusion": None}],
        "failed": [{"name": "ci", "status": "completed", "conclusion": "failure"}],
        "none": []}

class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def send(self, code, body=b"", ctype="application/json"):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _release(self):
        m = re.match(r"/download/([^/]+)/(.+)$", self.path)
        if not m:
            return None, None
        path = os.path.join(sim, "releases", m[1] + ".tar.gz")
        return (path, os.path.getsize(path)) if os.path.isfile(path) else (None, None)

    def _serve_release(self, head_only):
        path, size = self._release()
        if path is None:
            return self.send(404)
        start, end, code = 0, size - 1, 200
        m = re.match(r"bytes=(\d+)-(\d*)$", self.headers.get("Range") or "")
        if m:
            start = int(m.group(1))
            end = min(int(m.group(2)), size - 1) if m.group(2) else size - 1
            code = 206
        data = open(path, "rb").read()[start:end + 1]
        # with a throttle file the response is cut off after that many bytes: the
        # client keeps the partial archive and resumes it with a Range request
        throttle = os.path.join(sim, "throttle")
        if os.path.isfile(throttle):
            data = data[:int(open(throttle).read().strip())]
        self.send_response(code)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Type", "application/octet-stream")
        if code == 206:
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, size))
        self.send_header("Content-Length", str(end - start + 1))
        self.end_headers()
        if not head_only:
            self.wfile.write(data)
            if len(data) < end - start + 1:
                self.close_connection = True

    def do_HEAD(self):
        self._serve_release(head_only=True)

    def do_GET(self):
        m = re.match(r"/repos/[^/]+/[^/]+/compare/([0-9a-f]+)\.\.\.([0-9a-f]+)$", self.path)
        if m:
            names = subprocess.run(["git", "-C", origin, "diff", "--name-only", m[1], m[2]],
                                   capture_output=True, text=True)
            if names.returncode != 0:
                return self.send(404)
            revs = subprocess.run(["git", "-C", origin, "rev-list", "--reverse", f"{m[1]}..{m[2]}"],
                                  capture_output=True, text=True)
            commits = [{"sha": s} for s in revs.stdout.splitlines()] if revs.returncode == 0 else []
            return self.send(200, json.dumps({
                "files": [{"filename": n} for n in names.stdout.splitlines()],
                "commits": commits,
            }).encode())
        m = re.match(r"/repos/[^/]+/[^/]+/commits/([0-9a-f]+)$", self.path)
        if m:
            names = subprocess.run(
                ["git", "-C", origin, "diff-tree", "--no-commit-id", "--name-only", "-r", "--root", m[1]],
                capture_output=True, text=True)
            if names.returncode != 0:
                return self.send(404)
            return self.send(200, json.dumps({
                "sha": m[1],
                "files": [{"filename": n} for n in names.stdout.splitlines()],
            }).encode())
        m = re.match(r"/repos/[^/]+/[^/]+/commits/([0-9a-f]+)/check-runs", self.path)
        if m:
            verdict = open(os.path.join(sim, "verdict")).read().strip()
            return self.send(200, json.dumps({"check_runs": RUNS[verdict]}).encode())
        if self.path.startswith("/download/"):
            return self._serve_release(head_only=False)
        self.send(404)

http.server.HTTPServer(("127.0.0.1", int(sys.argv[2])), Handler).serve_forever()
EOF
chmod 755 "$SIM/stubs/systemctl" "$SIM/stubs/qemu-system-arm"

# ---------------------------------------------------------------- environment
export SIM
export DEPLOY_ROOT=$SIM/opt/deploy
export STATE_DIR=$SIM/state INSTALL_ROOT=$SIM/opt/voice-buddy-gateway-staging
export ENV_FILE=$SIM/etc/gateway.env QEMU_KIT=$SIM/opt/voice-buddy-qemu
export PUBLIC_BASE=http://127.0.0.1:$PORT REPO_SLUG=sim/voice-buddy
export PATH=$SIM/stubs:$PATH
export GIT_AUTHOR_NAME=sim GIT_AUTHOR_EMAIL=sim@example.invalid
export GIT_COMMITTER_NAME=sim GIT_COMMITTER_EMAIL=sim@example.invalid
printf 'VB_GATEWAY_PORT=%s\nVB_MODEL_MODE=echo\nVB_ASR_MODE=stub\n' "$PORT" > "$ENV_FILE"

# deploy_vps.sh writes outside the simulation directory: remember what has to go
id voicebuddy >/dev/null 2>&1 || SIM_USER=voicebuddy
[ -d /var/log/voice-buddy ] || SIM_LOG=1
[ -d /etc/systemd/system ] || { install -d /etc/systemd/system; SIM_UNITDIR=1; }
[ -e "$UNIT" ] && { cp -a "$UNIT" "$SIM/unit.backup"; UNIT_BACKUP=$SIM/unit.backup; }

api_port=$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
python3 "$SIM/api.py" "$SIM" "$api_port" >/dev/null 2>&1 &
API_PID=$!
export GITHUB_API=http://127.0.0.1:$api_port RELEASE_BASE=http://127.0.0.1:$api_port/download
for _ in 1 2 3 4 5 6 7 8 9 10; do
    python3 -c 'import socket,sys; socket.socket().connect_ex(("127.0.0.1", int(sys.argv[1])))' "$api_port" && break
    sleep 0.2
done
verdict() { echo "$1" > "$SIM/verdict"; }

# ---------------------------------------------------------------- "GitHub"
git init -q --bare -b main "$SIM/origin.git"
git init -q -b main "$SIM/work"
mkdir -p "$SIM/work/products/linux-buddy" "$SIM/work/$QEMU_DIR"
cp -r "$GATEWAY_DIR/." "$SIM/work/$GATEWAY_PATH/"
find "$SIM/work/$GATEWAY_PATH" -name __pycache__ -type d -prune -exec rm -rf {} +
cp "$REPO_ROOT/$QEMU_DIR/run-qtest.sh" "$REPO_ROOT/$QEMU_DIR/mock_ai.py" "$SIM/work/$QEMU_DIR/"
git -C "$SIM/work" remote add origin "file://$SIM/origin.git"
commit() {   # commit <message>: everything edited under $SIM/work goes to origin main; prints the sha
    git -C "$SIM/work" add -A
    git -C "$SIM/work" commit -q -m "$1"
    git -C "$SIM/work" push -q origin main
    git -C "$SIM/work" rev-parse HEAD
}
bump_gateway() { printf '# sim %s\n' "$1" >> "$SIM/work/$GATEWAY_PATH/voice_gateway.py"; }
bump_firmware() { echo "$1" > "$SIM/work/$QEMU_DIR/SIM_FIRMWARE"; }

# release kit qemu-<sha>: packed with tools/pack_qemu_kit.sh from the real archive
# (KIT_ARCHIVE) or from a stand-in emulator and a firmware file "<tag> <port> <result>"
make_kit() {   # make_kit <sha> <tag> <result>
    local stage=$SIM/kitstage
    rm -rf "$stage"
    install -d "$stage"
    if [ -n "${KIT_ARCHIVE:-}" ]; then
        tar -xzf "$KIT_ARCHIVE" -C "$stage"
    else
        install -d "$stage/bin" "$stage/rom" "$stage/fw"
        install -m 755 "$SIM/stubs/qemu-system-arm" "$stage/bin/qemu-system-arm"
        echo rom > "$stage/rom/xr872_rom.bin"
        echo "$2 $PORT $3" > "$stage/fw/vb_qemu-gw.axf"
    fi
    bash "$PACK" "$SIM/releases/qemu-$1.tar.gz" "$stage/bin/qemu-system-arm" \
        "$stage/rom/xr872_rom.bin" "$stage/fw/vb_qemu-gw.axf" "$PORT" "${KIT_QEMU:-stand-in}" "${1:0:7}" >/dev/null
}
run() {   # run deploy.sh the way the timer does: the installed copy
    echo "deploy_sim: deploy.sh $*"
    "$DEPLOY_ROOT/bin/deploy.sh" "$@" 2>&1 | tee -a "$SIM/deploy.log" | sed 's/^/    /' || true
}

# ---------------------------------------------------------------- 1. first deploy, no kit
bump_gateway 0
commit "sim: initial" >/dev/null
A=$(git -C "$SIM/work" rev-parse HEAD)
install -d -m 755 "$DEPLOY_ROOT/bin"
git clone -q --filter=blob:limit=1m --sparse --depth 1 "file://$SIM/origin.git" "$DEPLOY_ROOT/repo"
git -C "$DEPLOY_ROOT/repo" sparse-checkout set "$GATEWAY_PATH"
install -m 755 "$DEPLOY/deploy.sh" "$DEPLOY_ROOT/bin/deploy.sh"
verdict success
run
check "first deploy recorded" "$A" "$(state deployed_sha)"
check "gateway installed" "0" "$(gw_version)"
check "gateway started once" "1" "$(restarts)"
check "no QEMU check without a kit" "1" "$(count 'firmware regression skipped')"
run
check "idle tick does not restart" "1" "$(restarts)"

# ---------------------------------------------------------------- 2. gateway change: CI pending, failed, green
bump_gateway 1
B=$(commit "sim: gateway")
verdict pending
run
check "CI pending: not deployed" "$A" "$(state deployed_sha)"
check "CI pending: no restart" "1" "$(restarts)"
verdict failed
run
check "CI failed: not deployed" "$A" "$(state deployed_sha)"
verdict success
run
check "CI green: deployed" "$B" "$(state deployed_sha)"
check "gateway replaced" "1" "$(gw_version)"
check "gateway restarted" "2" "$(restarts)"

# ---------------------------------------------------------------- 3. documentation only
echo "simulation" >> "$SIM/work/$GATEWAY_PATH/README.md"
C=$(commit "sim: documentation")
run
check "documentation only: recorded" "$C" "$(state deployed_sha)"
check "documentation only: no restart" "2" "$(restarts)"

# ---------------------------------------------------------------- 4. kit by hand, then --force
make_kit manual fw0 pass
bash "$DEPLOY/qemu-kit.sh" "$SIM/releases/qemu-manual.tar.gz"
check "kit installed by hand" "manual" "$(kit_fw)"
run --force
check "--force keeps the installed kit" "manual" "$(kit_fw)"
check "--force restarts the gateway" "3" "$(restarts)"
check "QEMU check passed" "1" "$(count 'firmware regression passed')"
check "previous kit removed after success" "0" "$([ -d "$QEMU_KIT.prev" ] && echo 1 || echo 0)"

# ---------------------------------------------------------------- 5. firmware change with a release
bump_firmware 1
D=$(commit "sim: firmware")
make_kit "$D" fw1 pass
run
check "firmware commit recorded" "$D" "$(state deployed_sha)"
check "kit taken from the release" "${D:0:7}" "$(kit_fw)"
check "firmware only: no restart" "3" "$(restarts)"
check "QEMU check ran again" "2" "$(count 'firmware regression passed')"

# ---------------------------------------------------------------- 6. deploy.sh changes on main, release missing
echo "# sim deploy kit change" >> "$SIM/work/$GATEWAY_PATH/deploy/deploy.sh"
bump_firmware 2
E=$(commit "sim: deploy kit and firmware")
verdict none
kit_before=$(kit_fw)
run
check "commit without check runs is not gated" "$E" "$(state deployed_sha)"
check "deploy.sh is a runtime file: restart" "4" "$(restarts)"
check "missing release: kit pending" "$E" "$(state kit_pending_sha)"
check "missing release: kit unchanged" "$kit_before" "$(kit_fw)"
check "timer copy follows main" "1" "$(grep -c 'sim deploy kit change' "$DEPLOY_ROOT/bin/deploy.sh")"

# ---------------------------------------------------------------- 6b. main moves on (gateway only) while the kit is pending
bump_gateway 3
G=$(commit "sim: gateway while kit pending")
verdict success
run
check "gateway moved on: deployed" "$G" "$(state deployed_sha)"
check "gateway moved on: restarted once" "5" "$(restarts)"
check "pending kit kept for its own commit" "$E" "$(state kit_pending_sha)"
check "pending kit not installed from the wrong release" "$kit_before" "$(kit_fw)"
make_kit "$E" fw2 pass
run
check "pending kit fetched on a later tick" "$G" "$(state deployed_sha)"
check "pending kit installed from its release" "${E:0:7}" "$(kit_fw)"
check "kit retry: no restart" "5" "$(restarts)"
check "kit no longer pending" "-" "$(state kit_pending_sha)"
check "QEMU check ran again" "3" "$(count 'firmware regression passed')"

# ---------------------------------------------------------------- 7. a kit whose firmware fails
bump_firmware 3
F=$(commit "sim: firmware")
if [ -n "${KIT_ARCHIVE:-}" ]; then
    make_kit "$F" fw3 pass
    run
    check "real kit commit recorded" "$F" "$(state deployed_sha)"
    checks=4
else
    make_kit "$F" fw3 401
    run
    check "failing firmware: commit marked failed" "$F" "$(state failed_sha)"
    check "failing firmware: kit restored" "${E:0:7}" "$(kit_fw)"
    check "failing firmware: gateway untouched" "5" "$(restarts)"
    check "failing firmware: last good commit stays deployed" "$G" "$(state deployed_sha)"
    run
    check "failed commit is not retried" "1" "$(count 'firmware regression failed')"
    make_kit "$F" fw3 pass
    checks=3
fi

# ---------------------------------------------------------------- 8. a gateway the firmware rejects
printf 'VB_DEVICE_TOKEN=sim-token\nVB_REQUIRE_DEVICE_TOKEN=1\n' >> "$ENV_FILE"
run --force
check "rejected gateway: commit marked failed" "$F" "$(state failed_sha)"
check "rejected gateway: installed, then rolled back" "7" "$(restarts)"
check "QEMU checks reported the failures so far" "$((5 - checks))" "$(count 'firmware regression failed')"
sed -i '/^VB_DEVICE_TOKEN=/d; /^VB_REQUIRE_DEVICE_TOKEN=/d' "$ENV_FILE"
run --force
check "token requirement gone: deployed" "$F" "$(state deployed_sha)"
check "token requirement gone: not failed" "-" "$(state failed_sha)"
check "token requirement gone: restarted" "8" "$(restarts)"
check "QEMU checks passed in total" "$((checks + 1))" "$(count 'firmware regression passed')"

# ---------------------------------------------------------------- 9. a kit that takes two ticks to download
bump_firmware 4
H=$(commit "sim: firmware with a slow release")
make_kit "$H" fw4 pass
kit_before=$(kit_fw)
echo "$(( $(stat -c %s "$SIM/releases/qemu-$H.tar.gz") / 2 ))" > "$SIM/throttle"
run
check "partial download: commit recorded" "$H" "$(state deployed_sha)"
check "partial download: kit pending" "$H" "$(state kit_pending_sha)"
check "partial download: kit unchanged" "$kit_before" "$(kit_fw)"
check "partial download: no restart" "8" "$(restarts)"
check "partial download: the archive stays on disk" "1" "$([ -s "$QEMU_KIT.download/voice-buddy-qemu-kit.tar.gz.part" ] && echo 1 || echo 0)"
rm -f "$SIM/throttle"
run
check "resumed download: kit installed" "${H:0:7}" "$(kit_fw)"
check "resumed download: kit no longer pending" "-" "$(state kit_pending_sha)"
check "resumed download: partial file cleaned up" "0" "$([ -e "$QEMU_KIT.download/voice-buddy-qemu-kit.tar.gz.part" ] && echo 1 || echo 0)"
check "resumed download: no restart" "8" "$(restarts)"
check "QEMU checks passed in total" "$((checks + 2))" "$(count 'firmware regression passed')"

# ---------------------------------------------------------------- 10. a kit installed by hand for a pending commit
bump_firmware 5
I=$(commit "sim: firmware with a kit installed by hand")
make_kit "$I" fw5 pass
bash "$DEPLOY/qemu-kit.sh" "$SIM/releases/qemu-$I.tar.gz" >/dev/null
echo "$I" > "$STATE_DIR/kit_pending_sha"
check "hand-installed kit: pending for the installed release" "${I:0:7}" "$(kit_fw)"
run
check "hand-installed kit: commit recorded" "$I" "$(state deployed_sha)"
check "hand-installed kit: not downloaded again" "1" "$(count 'is already installed')"
check "hand-installed kit: pending cleared" "-" "$(state kit_pending_sha)"
check "hand-installed kit: QEMU check ran" "$((checks + 3))" "$(count 'firmware regression passed')"

# ---------------------------------------------------------------- 11. multi-commit push: firmware commit followed by gateway-only commit
bump_firmware 6
J1=$(commit "sim: firmware before gateway")
make_kit "$J1" fw6 pass
bump_gateway 4
J2=$(commit "sim: gateway after firmware (no release)")
run
check "multi-commit: head recorded" "$J2" "$(state deployed_sha)"
check "multi-commit: gateway updated" "4" "$(gw_version)"
check "multi-commit: restarted once" "9" "$(restarts)"
check "multi-commit: kit taken from firmware commit J1" "${J1:0:7}" "$(kit_fw)"
check "multi-commit: kit not pending" "-" "$(state kit_pending_sha)"
check "multi-commit: QEMU check ran" "$((checks + 4))" "$(count 'firmware regression passed')"

# ---------------------------------------------------------------- 12. firmware doc-only change ignored; workflow change triggers kit
echo "qemu docs" >> "$SIM/work/$QEMU_DIR/README.md"
K=$(commit "sim: qemu docs only")
run
check "qemu docs only: recorded" "$K" "$(state deployed_sha)"
check "qemu docs only: no restart" "9" "$(restarts)"
check "qemu docs only: kit unchanged" "${J1:0:7}" "$(kit_fw)"
check "qemu docs only: no extra QEMU check" "$((checks + 4))" "$(count 'firmware regression passed')"

mkdir -p "$SIM/work/.github/workflows"
echo "# sim bump" >> "$SIM/work/.github/workflows/xr-buddy-qemu.yml"
L=$(commit "sim: xr-buddy-qemu workflow bump")
make_kit "$L" fw7 pass
run
check "workflow bump: recorded" "$L" "$(state deployed_sha)"
check "workflow bump: kit installed from workflow commit" "${L:0:7}" "$(kit_fw)"
check "workflow bump: no restart" "9" "$(restarts)"
check "workflow bump: QEMU check ran" "$((checks + 5))" "$(count 'firmware regression passed')"

# ---------------------------------------------------------------- 13. port source change triggers a kit; sdk/common markdown does not
mkdir -p "$SIM/work/products/xr-buddy/port" "$SIM/work/sdk/common"
echo "/* sim port */" >> "$SIM/work/products/xr-buddy/port/xr872_osal.c"
M=$(commit "sim: xr-buddy port change")
make_kit "$M" fw8 pass
run
check "port change: recorded" "$M" "$(state deployed_sha)"
check "port change: kit installed from port commit" "${M:0:7}" "$(kit_fw)"
check "port change: no restart" "9" "$(restarts)"
check "port change: QEMU check ran" "$((checks + 6))" "$(count 'firmware regression passed')"

echo "docs" > "$SIM/work/sdk/common/README.md"
N=$(commit "sim: sdk common docs only")
run
check "sdk common docs only: recorded" "$N" "$(state deployed_sha)"
check "sdk common docs only: kit unchanged" "${M:0:7}" "$(kit_fw)"
check "sdk common docs only: no extra QEMU check" "$((checks + 6))" "$(count 'firmware regression passed')"

echo "deploy_sim: $([ "$failures" -eq 0 ] && echo passed || echo "$failures FAILED")"
[ "$failures" -eq 0 ]
