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
set -euo pipefail

KIT=${QEMU_KIT:-/opt/voice-buddy-qemu}
REPO_SLUG=${REPO_SLUG:-wirelessfan/voice-buddy}
ASSET=voice-buddy-qemu-kit.tar.gz

say() { printf '[qemu-kit] %s\n' "$*"; }
die() { say "$*" >&2; exit 1; }
[ "$(id -u)" -eq 0 ] || die "run as root (the kit lives under $KIT)"

case $# in
    1) ARCHIVE=$1 ;;
    2) [ "$1" = --release ] || die "usage: qemu-kit.sh <kit.tar.gz> | --release <tag>"
       ARCHIVE=$(mktemp /tmp/voice-buddy-qemu-kit.XXXXXX.tar.gz)
       trap 'rm -f "$ARCHIVE"' EXIT
       say "downloading $REPO_SLUG release $2"
       curl -fsSL --retry 2 --max-time 240 -o "$ARCHIVE" \
           "${RELEASE_BASE:-https://github.com/$REPO_SLUG/releases/download}/$2/$ASSET" \
           || die "could not download release $2 (network or not published)" ;;
    *) die "usage: qemu-kit.sh <kit.tar.gz> | --release <tag>" ;;
esac

NEW=$KIT.new
rm -rf "$NEW"
install -d -m 755 "$NEW"
tar -xzf "$ARCHIVE" -C "$NEW" || die "not a kit archive: $ARCHIVE"
for f in bin/qemu-system-arm rom/xr872_rom.bin fw/vb_qemu-gw.axf kit.env SHA256SUMS; do
    [ -f "$NEW/$f" ] || { rm -rf "$NEW"; die "$f missing from the archive"; }
done
chmod 755 "$NEW/bin/qemu-system-arm"
if ! (cd "$NEW" && sha256sum --quiet -c SHA256SUMS); then
    rm -rf "$NEW"
    die "checksum mismatch in the archive"
fi
missing=$(ldd "$NEW/bin/qemu-system-arm" 2>/dev/null | sed -n 's/^[[:space:]]*\(.*\) => not found.*/\1/p' | tr '\n' ' ' || true)
if [ -n "$missing" ]; then
    rm -rf "$NEW"
    die "shared libraries missing on this host: $missing(Debian/Ubuntu: apt install zlib1g libpixman-1-0 libglib2.0-0 libslirp0 libncursesw6)"
fi
if ! "$NEW/bin/qemu-system-arm" -M help 2>/dev/null | grep -q 'xr872'; then
    rm -rf "$NEW"
    die "the emulator does not offer the xr872 machine"
fi

rm -rf "$KIT.prev"
[ -d "$KIT" ] && mv "$KIT" "$KIT.prev"
mv "$NEW" "$KIT"
say "installed under $KIT: $(tr '\n' ' ' < "$KIT/kit.env")"
