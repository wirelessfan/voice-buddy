/* xr872_mbedtls_config.h — mbed TLS 2.16 configuration for the XR872 TLS
 * transport (products/xr-buddy/port/xr872_tls.c).
 *
 * The SDK ships lib/libmbedtls.a built with config-xr-mini-cliserv.h, which
 * only enables RSA key exchange (no ECDHE); current HTTPS servers negotiate
 * ECDHE only. The port therefore rebuilds the SDK's own mbedtls-2.16.0
 * sources with this configuration into a build-local archive
 * (.build-mbedtls/libvbmbedtls.a), without touching the vendor archives:
 *
 *   make ... vb-mbedtls      (products/xr-buddy/qemu/fw/gcc/Makefile)
 *
 * Differences from the mini config:
 *   - TLS 1.2 only, ECDHE_RSA + ECDHE_ECDSA with P-256, AES-GCM/CBC and
 *     SHA-256/384 (what a modern reverse proxy such as Caddy offers);
 *   - SNI (MBEDTLS_SSL_SERVER_NAME_INDICATION) and real chain/hostname
 *     verification are done by the caller (MBEDTLS_SSL_VERIFY_REQUIRED);
 *   - entropy comes from the XR872 TRNG (mbedtls_hardware_poll in
 *     xr872_tls.c); no filesystem, no sockets, no timing module (I/O is done
 *     through the vb_net_ops callbacks passed to mbedtls_ssl_set_bio);
 *   - 4 KiB TLS record buffers to bound RAM (a gateway reply fits; the
 *     handshake must be <= 4 KiB, enough for a 2-certificate RSA chain).
 *
 * This file is included via -DMBEDTLS_CONFIG_FILE='"xr872_mbedtls_config.h"'
 * for the mbedtls library objects and for xr872_tls.c only. It must not be
 * on the include path of other firmware sources (the SDK's own <mbedtls/...>
 * headers keep using their default config there).
 */
#ifndef VB_XR872_MBEDTLS_CONFIG_H
#define VB_XR872_MBEDTLS_CONFIG_H

/* System support */
#define MBEDTLS_HAVE_ASM
#define MBEDTLS_HAVE_TIME
#define MBEDTLS_HAVE_TIME_DATE
#define MBEDTLS_PLATFORM_C
/* UTC conversion for certificate validity checks is implemented in
 * xr872_tls.c (mbedtls_platform_gmtime_r): newlib's gmtime pulls the whole
 * timezone/stdio/abort chain into the image and the SDK provides no _write /
 * _exit syscall stubs for it. */
#define MBEDTLS_PLATFORM_GMTIME_R_ALT
#define MBEDTLS_AES_ROM_TABLES

/* Feature support */
#define MBEDTLS_CIPHER_MODE_CBC
#define MBEDTLS_PKCS1_V15
#define MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_RSA_ENABLED
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_SERVER_NAME_INDICATION

/* Modules */
#define MBEDTLS_AES_C
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C
#define MBEDTLS_BASE64_C
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_CTR_DRBG_C
#define MBEDTLS_ECDH_C
#define MBEDTLS_ECDSA_C
#define MBEDTLS_ECP_C
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
#define MBEDTLS_ECP_DP_SECP384R1_ENABLED
#define MBEDTLS_ENTROPY_C
#define MBEDTLS_ENTROPY_HARDWARE_ALT
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_GCM_C
#define MBEDTLS_MD_C
#define MBEDTLS_OID_C
#define MBEDTLS_PEM_PARSE_C
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_RSA_C
#define MBEDTLS_SHA1_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_SHA512_C
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_X509_CRT_PARSE_C
#define MBEDTLS_X509_USE_C

/* Asymmetric record buffers: 8 KiB incoming accommodates >4 KiB gateway JSON
 * replies and typical 2-3 cert public HTTPS chains (Caddy/Let's Encrypt)
 * without requiring RFC 6066 max_fragment_length; 4 KiB outgoing bounds RAM
 * (device writes 512 B ADPCM chunks). Verify on real public HTTPS server. */
#define MBEDTLS_SSL_IN_CONTENT_LEN  8192
#define MBEDTLS_SSL_OUT_CONTENT_LEN 4096

#include "mbedtls/check_config.h"

#endif /* VB_XR872_MBEDTLS_CONFIG_H */
