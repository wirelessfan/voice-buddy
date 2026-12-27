#!/usr/bin/env bash
# Install or update the QEMU kit: the emulator, ROM and firmware of the xr-buddy
# regression that qemu_check.sh boots on this host.
#
#   qemu-kit.sh <kit.tar.gz>        install an archive built elsewhere (CI or WSL)
#   qemu-kit.sh --release <tag>     download the archive of a GitHub Release
#
# The archive carries the layout that ends up under $KIT (default /opt/voice-buddy-qemu):
#   bin/qemu-system-arm    Linux x86_64 build of wirelessfan/qemu-ext, machine "xr872"
#   rom/xr872_rom.bin
#   fw/vb_qemu-gw.axf      firmware built with VB_NET_PORT=<the gateway's port>
#   kit.env                VB_NET_PORT=, VB_QEMU_COMMIT=, VB_FW_COMMIT=
#   SHA256SUMS             of the three files above
# The new kit is unpacked beside the live one and swapped in only when it is
# complete, its shared libraries are on this host and it offers the xr872 machine.
# The previous kit stays as <kit>.prev until deploy.sh has run the firmware check.
# Build an archive with products/xr-buddy/qemu/tools/pack_qemu_kit.sh.
#
# A Release download is resumable: the partial archive stays under <kit>.download/
# and the next run continues from it (-C -). The VPS link to GitHub is slow, so a
# kit bigger than one tick's budget is assembled across several ticks; deploy.sh
# keeps the commit pending meanwhile.
# Environment overrides: QEMU_KIT, REPO_SLUG, RELEASE_BASE, QEMU_KIT_DOWNLOAD_DIR,
# DOWNLOAD_BUDGET (seconds one attempt may take).
set -euo pipefail

KIT=${QEMU_KIT:-/opt/voice-buddy-qemu}
REPO_SLUG=${REPO_SLUG:-wirelessfan/voice-buddy}
ASSET=voice-buddy-qemu-kit.tar.gz
DOWNLOAD_DIR=${QEMU_KIT_DOWNLOAD_DIR:-$KIT.download}
DOWNLOAD_BUDGET=${DOWNLOAD_BUDGET:-180}

say() { printf '[qemu-kit] %s\n' "$*"; }
die() { say "$*" >&2; exit 1; }
[ "$(id -u)" -eq 0 ] || die "run as root (the kit lives under $KIT)"

PART=
# an EXIT trap whose last command fails would make this script exit non-zero
cleanup() {
    if [ -n "$PART" ]; then rm -f "$PART"; fi
    return 0
}
trap cleanup EXIT

# fetch_release <tag>: leaves the archive in ARCHIVE; a partial download stays on
# disk (and PART set, so the EXIT trap removes it only when the archive is done)
fetch_release() {
    local tag=$1 url part url_file have remote rc=0
    url="${RELEASE_BASE:-https://github.com/$REPO_SLUG/releases/download}/$tag/$ASSET"
    part=$DOWNLOAD_DIR/$ASSET.part
    url_file=$DOWNLOAD_DIR/$ASSET.url
    install -d -m 755 "$DOWNLOAD_DIR"
    # a partial file of another release is no use
    if [ -f "$url_file" ] && [ "$(cat "$url_file")" != "$url" ]; then rm -f "$part"; fi
    printf '%s\n' "$url" > "$url_file"
    have=0
    [ -f "$part" ] && have=$(stat -c %s "$part")
    remote=$(curl -fsSIL -m 60 "$url" 2>/dev/null | tr -d '\r' |
             awk 'tolower($1) == "content-length:" { n = $2 } END { print n + 0 }') || remote=0
    if [ "$have" -gt 0 ] && [ "$remote" -gt 0 ] && [ "$have" -ge "$remote" ]; then
        say "release $tag: previous download has all $have bytes; verifying it"
    else
        say "downloading $REPO_SLUG release $tag (have $have of ${remote:-?} bytes)"
        # no --retry here: curl would resume from the original offset and could
        # append duplicate bytes; an interrupted transfer is continued next tick
        curl -fsSL -C - --connect-timeout 30 --max-time "$DOWNLOAD_BUDGET" \
            -o "$part" "$url" || rc=$?
        if [ "$rc" -ne 0 ]; then
            # 33: the server refused to resume; a restarted download is needed
            [ "$rc" -eq 33 ] && rm -f "$part"
            die "release $tag not fully downloaded ($(stat -c %s "$part" 2>/dev/null || echo 0) of ${remote:-?} bytes, curl error $rc); continuing on the next tick"
        fi
    fi
    ARCHIVE=$part
    PART=$part
}

case $# in
    1) ARCHIVE=$1 ;;
    2) [ "$1" = --release ] || die "usage: qemu-kit.sh <kit.tar.gz> | --release <tag>"
       fetch_release "$2" ;;
    *) die "usage: qemu-kit.sh <kit.tar.gz> | --release <tag>" ;;
esac

NEW=$KIT.new
rm -rf "$NEW"
install -d -m 755 "$NEW"
if ! tar -xzf "$ARCHIVE" -C "$NEW"; then
    rm -rf "$NEW"
    [ -n "$PART" ] && { rm -f "$PART"; die "not a kit archive: $ARCHIVE"; }
    die "not a kit archive: $ARCHIVE"
fi
for f in bin/qemu-system-arm rom/xr872_rom.bin fw/vb_qemu-gw.axf kit.env SHA256SUMS; do
    [ -f "$NEW/$f" ] || { rm -rf "$NEW"; [ -n "$PART" ] && rm -f "$PART"; die "$f missing from the archive"; }
done
chmod 755 "$NEW/bin/qemu-system-arm"
if ! (cd "$NEW" && sha256sum --quiet -c SHA256SUMS); then
    rm -rf "$NEW"
    [ -n "$PART" ] && rm -f "$PART"
    die "checksum mismatch in the archive"
fi
missing=$(ldd "$NEW/bin/qemu-system-arm" 2>/dev/null | sed -n 's/^[[:space:]]*\(.*\) => not found.*/\1/p' | tr '\n' ' ' || true)
if [ -n "$missing" ]; then
    rm -rf "$NEW"
    [ -n "$PART" ] && rm -f "$PART"
    die "shared libraries missing on this host: $missing(Debian/Ubuntu: apt install zlib1g libpixman-1-0 libglib2.0-0 libslirp0 libncursesw6)"
fi
if ! "$NEW/bin/qemu-system-arm" -M help 2>/dev/null | grep -q 'xr872'; then
    rm -rf "$NEW"
    [ -n "$PART" ] && rm -f "$PART"
    die "the emulator does not offer the xr872 machine"
fi

rm -rf "$KIT.prev"
[ -d "$KIT" ] && mv "$KIT" "$KIT.prev"
mv "$NEW" "$KIT"
if [ -n "$PART" ]; then
    rm -f "$PART" "$DOWNLOAD_DIR/$ASSET.url"
fi
say "installed under $KIT: $(tr '\n' ' ' < "$KIT/kit.env")"
