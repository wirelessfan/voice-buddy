#!/usr/bin/env bash
# Generate a throwaway test CA + server certificate for the local HTTPS
# regression of the voice app (QEMU). Never use these keys anywhere else.
#
#   make_tls_certs.sh <out_dir> [dns_name]
#
# Writes ca.pem, ca.key, server.pem, server.key in <out_dir>.
# The server certificate carries subjectAltName DNS:<dns_name>; mbed TLS 2.16
# verifies only dNSName SAN entries, so the app is built with
# VB_VOICE_SERVER_NAME=<dns_name> while connecting to the QEMU host alias.
set -euo pipefail

OUT=${1:?usage: make_tls_certs.sh <out_dir> [dns_name]}
DNS=${2:-voice-buddy.test}
mkdir -p "$OUT"
cd "$OUT"

openssl req -x509 -newkey rsa:2048 -nodes -sha256 -days 30 \
    -keyout ca.key -out ca.pem -subj "/CN=voice-buddy test CA" >/dev/null 2>&1

openssl req -newkey rsa:2048 -nodes -sha256 \
    -keyout server.key -out server.csr -subj "/CN=$DNS" >/dev/null 2>&1

cat > server.ext <<EXT
basicConstraints=CA:FALSE
keyUsage=digitalSignature,keyEncipherment
extendedKeyUsage=serverAuth
subjectAltName=DNS:$DNS
EXT

openssl x509 -req -in server.csr -CA ca.pem -CAkey ca.key -CAcreateserial \
    -out server.pem -days 30 -sha256 -extfile server.ext >/dev/null 2>&1
rm -f server.csr server.ext
echo "wrote $OUT/ca.pem, server.pem, server.key (SAN DNS:$DNS)"
