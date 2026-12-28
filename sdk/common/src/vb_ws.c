/* vb_ws.c — pure C99 RFC 6455 WebSocket handshake, framing & binary audio header. */
#include "vb_ws.h"

#include <stdio.h>
#include <string.h>

static const char VB_WS_GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
static const char VB_B64_TABLE[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* ---- Pure C99 SHA-1 (FIPS 180-4) ---- */

static uint32_t rol32(uint32_t x, uint32_t n)
{
    return (x << n) | (x >> (32u - n));
}

static void sha1_block(uint32_t state[5], const uint8_t block[64])
{
    uint32_t w[80];
    uint32_t a, b, c, d, e;
    uint32_t i;

    for (i = 0u; i < 16u; i++) {
        w[i] = ((uint32_t)block[i * 4u] << 24) |
               ((uint32_t)block[i * 4u + 1u] << 16) |
               ((uint32_t)block[i * 4u + 2u] << 8) |
               ((uint32_t)block[i * 4u + 3u]);
    }
    for (i = 16u; i < 80u; i++) {
        w[i] = rol32(w[i - 3u] ^ w[i - 8u] ^ w[i - 14u] ^ w[i - 16u], 1u);
    }

    a = state[0];
    b = state[1];
    c = state[2];
    d = state[3];
    e = state[4];

    for (i = 0u; i < 80u; i++) {
        uint32_t f, k, temp;
        if (i < 20u) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999u;
        } else if (i < 40u) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60u) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        temp = rol32(a, 5u) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol32(b, 30u);
        b = a;
        a = temp;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

void vb_ws_sha1(const uint8_t *data, size_t len, uint8_t digest[20])
{
    uint32_t state[5] = {
        0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u
    };
    uint8_t block[64];
    uint64_t bit_len = (uint64_t)len * 8u;
    size_t offset = 0u;
    size_t rem;
    uint32_t i;

    while (len - offset >= 64u) {
        sha1_block(state, data + offset);
        offset += 64u;
    }
    rem = len - offset;
    memset(block, 0, sizeof(block));
    if (rem > 0u && data != NULL) {
        memcpy(block, data + offset, rem);
    }
    block[rem] = 0x80u;
    if (rem >= 56u) {
        sha1_block(state, block);
        memset(block, 0, sizeof(block));
    }
    for (i = 0u; i < 8u; i++) {
        block[56u + i] = (uint8_t)((bit_len >> (56u - i * 8u)) & 0xFFu);
    }
    sha1_block(state, block);

    for (i = 0u; i < 5u; i++) {
        digest[i * 4u] = (uint8_t)((state[i] >> 24) & 0xFFu);
        digest[i * 4u + 1u] = (uint8_t)((state[i] >> 16) & 0xFFu);
        digest[i * 4u + 2u] = (uint8_t)((state[i] >> 8) & 0xFFu);
        digest[i * 4u + 3u] = (uint8_t)(state[i] & 0xFFu);
    }
}

int vb_ws_base64_encode(const uint8_t *in, size_t in_len,
                        char *out, size_t out_cap, size_t *out_len)
{
    size_t needed;
    size_t i = 0u;
    size_t j = 0u;

    if (out == NULL || (in == NULL && in_len > 0u)) return VB_ERR_INVALID_ARG;
    needed = ((in_len + 2u) / 3u) * 4u;
    if (out_cap < needed + 1u) return VB_ERR_NO_MEM;

    while (i < in_len) {
        uint32_t a = in[i++];
        uint32_t b = (i < in_len) ? in[i++] : 0u;
        uint32_t c = (i < in_len) ? in[i++] : 0u;
        uint32_t triple = (a << 16) | (b << 8) | c;
        size_t rem = in_len - (i - ((i > in_len) ? 0u : 0u));
        (void)rem;

        out[j++] = VB_B64_TABLE[(triple >> 18) & 0x3Fu];
        out[j++] = VB_B64_TABLE[(triple >> 12) & 0x3Fu];
        out[j++] = VB_B64_TABLE[(triple >> 6) & 0x3Fu];
        out[j++] = VB_B64_TABLE[triple & 0x3Fu];
    }
    if ((in_len % 3u) == 1u) {
        out[needed - 2u] = '=';
        out[needed - 1u] = '=';
    } else if ((in_len % 3u) == 2u) {
        out[needed - 1u] = '=';
    }
    out[needed] = '\0';
    if (out_len != NULL) *out_len = needed;
    return VB_OK;
}

int vb_ws_accept_key(const char *key, char *out, size_t out_cap)
{
    uint8_t concat[128];
    uint8_t digest[20];
    size_t key_len;
    size_t guid_len = sizeof(VB_WS_GUID) - 1u;

    if (key == NULL || out == NULL) return VB_ERR_INVALID_ARG;
    key_len = strlen(key);
    if (key_len == 0u || key_len + guid_len > sizeof(concat))
        return VB_ERR_INVALID_ARG;
    if (out_cap < VB_WS_ACCEPT_LEN + 1u) return VB_ERR_NO_MEM;

    memcpy(concat, key, key_len);
    memcpy(concat + key_len, VB_WS_GUID, guid_len);
    vb_ws_sha1(concat, key_len + guid_len, digest);
    return vb_ws_base64_encode(digest, sizeof(digest), out, out_cap, NULL);
}

/* ---- Handshake build & validate ---- */

static int has_ctl(const char *s)
{
    while (*s != '\0') {
        unsigned char ch = (unsigned char)*s++;
        if (ch < 0x20u || ch == 0x7Fu) return 1;
    }
    return 0;
}

int vb_ws_build_handshake(const char *host, uint16_t port, int tls,
                          const char *path, const char *token, const char *key,
                          char *out, uint16_t out_cap, uint16_t *out_len)
{
    int default_port;
    int n;

    if (host == NULL || host[0] == '\0' || path == NULL || path[0] != '/' ||
        key == NULL || key[0] == '\0' || out == NULL || out_len == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (has_ctl(host) || has_ctl(path) || has_ctl(key)) return VB_ERR_INVALID_ARG;
    if (token != NULL && has_ctl(token)) return VB_ERR_INVALID_ARG;

    default_port = tls ? (port == 443u) : (port == 80u);
    if (token != NULL && token[0] != '\0') {
        if (default_port) {
            n = snprintf(out, out_cap,
                         "GET %s HTTP/1.1\r\n"
                         "Host: %s\r\n"
                         "Upgrade: websocket\r\n"
                         "Connection: Upgrade\r\n"
                         "Sec-WebSocket-Key: %s\r\n"
                         "Sec-WebSocket-Version: 13\r\n"
                         "Authorization: Bearer %s\r\n\r\n",
                         path, host, key, token);
        } else {
            n = snprintf(out, out_cap,
                         "GET %s HTTP/1.1\r\n"
                         "Host: %s:%u\r\n"
                         "Upgrade: websocket\r\n"
                         "Connection: Upgrade\r\n"
                         "Sec-WebSocket-Key: %s\r\n"
                         "Sec-WebSocket-Version: 13\r\n"
                         "Authorization: Bearer %s\r\n\r\n",
                         path, host, (unsigned)port, key, token);
        }
    } else {
        if (default_port) {
            n = snprintf(out, out_cap,
                         "GET %s HTTP/1.1\r\n"
                         "Host: %s\r\n"
                         "Upgrade: websocket\r\n"
                         "Connection: Upgrade\r\n"
                         "Sec-WebSocket-Key: %s\r\n"
                         "Sec-WebSocket-Version: 13\r\n\r\n",
                         path, host, key);
        } else {
            n = snprintf(out, out_cap,
                         "GET %s HTTP/1.1\r\n"
                         "Host: %s:%u\r\n"
                         "Upgrade: websocket\r\n"
                         "Connection: Upgrade\r\n"
                         "Sec-WebSocket-Key: %s\r\n"
                         "Sec-WebSocket-Version: 13\r\n\r\n",
                         path, host, (unsigned)port, key);
        }
    }
    if (n < 0 || (uint32_t)n >= out_cap) return VB_ERR_NO_MEM;
    *out_len = (uint16_t)n;
    return VB_OK;
}

static char ascii_lower(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static int ci_equals_n(const char *a, size_t a_len, const char *b)
{
    size_t b_len = strlen(b);
    size_t i;
    if (a_len != b_len) return 0;
    for (i = 0u; i < a_len; i++) {
        if (ascii_lower(a[i]) != ascii_lower(b[i])) return 0;
    }
    return 1;
}

static int ci_contains_token(const char *val, size_t val_len, const char *tok)
{
    size_t tok_len = strlen(tok);
    size_t i = 0u;

    while (i < val_len) {
        size_t start, end;
        while (i < val_len && (val[i] == ' ' || val[i] == '\t' || val[i] == ',')) i++;
        start = i;
        while (i < val_len && val[i] != ',') i++;
        end = i;
        while (end > start && (val[end - 1u] == ' ' || val[end - 1u] == '\t')) end--;
        if (end - start == tok_len && ci_equals_n(val + start, tok_len, tok)) return 1;
    }
    return 0;
}

int vb_ws_parse_handshake_resp(const char *buf, uint16_t buf_len,
                               const char *expected_key, uint16_t *consumed)
{
    uint16_t hdr_end = 0u;
    uint16_t i;
    int found_end = 0;
    char expected_accept[VB_WS_ACCEPT_LEN + 1u];
    int has_upgrade = 0;
    int has_connection = 0;
    int has_accept = 0;
    uint16_t line_start = 0u;

    if (buf == NULL || expected_key == NULL || consumed == NULL)
        return VB_ERR_INVALID_ARG;
    if (vb_ws_accept_key(expected_key, expected_accept, sizeof(expected_accept)) != VB_OK)
        return VB_ERR_INVALID_ARG;

    for (i = 0u; i + 3u < buf_len; i++) {
        if (buf[i] == '\r' && buf[i + 1u] == '\n' &&
            buf[i + 2u] == '\r' && buf[i + 3u] == '\n') {
            hdr_end = (uint16_t)(i + 4u);
            found_end = 1;
            break;
        }
    }
    if (!found_end) return VB_ERR_NOT_READY;

    /* Parse status line: must be HTTP/1.1 101 ... */
    {
        uint16_t eol = 0u;
        while (eol + 1u < hdr_end && !(buf[eol] == '\r' && buf[eol + 1u] == '\n')) eol++;
        if (eol < 12u || memcmp(buf, "HTTP/1.1 101", 12u) != 0) return VB_ERR_IO;
        if (eol > 12u && buf[12] != ' ') return VB_ERR_IO;
        line_start = (uint16_t)(eol + 2u);
    }

    while (line_start + 2u < hdr_end) {
        uint16_t eol = line_start;
        uint16_t colon;
        const char *name;
        size_t name_len;
        const char *val;
        size_t val_len;

        while (eol + 1u < hdr_end && !(buf[eol] == '\r' && buf[eol + 1u] == '\n')) eol++;
        if (eol == line_start) break;

        colon = line_start;
        while (colon < eol && buf[colon] != ':') colon++;
        if (colon < eol) {
            name = buf + line_start;
            name_len = (size_t)(colon - line_start);
            val = buf + colon + 1u;
            val_len = (size_t)(eol - (colon + 1u));
            while (val_len > 0u && (*val == ' ' || *val == '\t')) {
                val++;
                val_len--;
            }
            while (val_len > 0u && (val[val_len - 1u] == ' ' || val[val_len - 1u] == '\t')) {
                val_len--;
            }
            if (ci_equals_n(name, name_len, "Upgrade")) {
                if (ci_equals_n(val, val_len, "websocket")) has_upgrade = 1;
            } else if (ci_equals_n(name, name_len, "Connection")) {
                if (ci_contains_token(val, val_len, "upgrade")) has_connection = 1;
            } else if (ci_equals_n(name, name_len, "Sec-WebSocket-Accept")) {
                if (val_len == VB_WS_ACCEPT_LEN &&
                    memcmp(val, expected_accept, VB_WS_ACCEPT_LEN) == 0) {
                    has_accept = 1;
                }
            }
        }
        line_start = (uint16_t)(eol + 2u);
    }

    if (!has_upgrade || !has_connection || !has_accept) return VB_ERR_IO;
    *consumed = hdr_end;
    return VB_OK;
}

/* ---- Frame encode & decode ---- */

int vb_ws_encode_frame(uint8_t opcode, const uint8_t *payload, uint32_t payload_len,
                       const uint8_t mask[4],
                       uint8_t *out, uint32_t out_cap, uint32_t *out_len)
{
    uint32_t hdr_len = 2u;
    uint32_t total;
    uint32_t pos = 0u;
    uint8_t mask_bit = (mask != NULL) ? 0x80u : 0x00u;

    if (out == NULL || out_len == NULL || (payload == NULL && payload_len > 0u))
        return VB_ERR_INVALID_ARG;
    if (opcode > 0x0Fu) return VB_ERR_INVALID_ARG;

    if (payload_len >= 126u && payload_len <= 65535u) {
        hdr_len += 2u;
    } else if (payload_len > 65535u) {
        hdr_len += 8u;
    }
    if (mask != NULL) hdr_len += 4u;
    if (payload_len > UINT32_MAX - hdr_len) return VB_ERR_NO_MEM;
    total = hdr_len + payload_len;
    if (total > out_cap) return VB_ERR_NO_MEM;

    out[pos++] = (uint8_t)(0x80u | opcode);
    if (payload_len < 126u) {
        out[pos++] = (uint8_t)(mask_bit | payload_len);
    } else if (payload_len <= 65535u) {
        out[pos++] = (uint8_t)(mask_bit | 126u);
        out[pos++] = (uint8_t)((payload_len >> 8) & 0xFFu);
        out[pos++] = (uint8_t)(payload_len & 0xFFu);
    } else {
        out[pos++] = (uint8_t)(mask_bit | 127u);
        out[pos++] = 0u;
        out[pos++] = 0u;
        out[pos++] = 0u;
        out[pos++] = 0u;
        out[pos++] = (uint8_t)((payload_len >> 24) & 0xFFu);
        out[pos++] = (uint8_t)((payload_len >> 16) & 0xFFu);
        out[pos++] = (uint8_t)((payload_len >> 8) & 0xFFu);
        out[pos++] = (uint8_t)(payload_len & 0xFFu);
    }

    if (mask != NULL) {
        uint32_t i;
        out[pos++] = mask[0];
        out[pos++] = mask[1];
        out[pos++] = mask[2];
        out[pos++] = mask[3];
        for (i = 0u; i < payload_len; i++) {
            out[pos + i] = (uint8_t)(payload[i] ^ mask[i & 3u]);
        }
    } else if (payload_len > 0u) {
        memcpy(out + pos, payload, payload_len);
    }

    *out_len = total;
    return VB_OK;
}

int vb_ws_decode_frame(uint8_t *buf, uint32_t buf_len,
                       vb_ws_frame_t *frame, uint32_t *consumed)
{
    uint8_t b0, b1;
    uint32_t pos = 2u;
    uint32_t payload_len;
    uint8_t masked;
    uint8_t mask[4] = {0u, 0u, 0u, 0u};

    if (buf == NULL || frame == NULL || consumed == NULL)
        return VB_ERR_INVALID_ARG;
    if (buf_len < 2u) return VB_ERR_NOT_READY;

    b0 = buf[0];
    b1 = buf[1];
    if ((b0 & 0x70u) != 0u) return VB_ERR_IO; /* RSV bits must be 0 without extensions */

    masked = (uint8_t)((b1 & 0x80u) ? 1u : 0u);
    payload_len = (uint32_t)(b1 & 0x7Fu);

    if (payload_len == 126u) {
        if (buf_len < pos + 2u) return VB_ERR_NOT_READY;
        payload_len = ((uint32_t)buf[pos] << 8) | (uint32_t)buf[pos + 1u];
        pos += 2u;
    } else if (payload_len == 127u) {
        if (buf_len < pos + 8u) return VB_ERR_NOT_READY;
        if (buf[pos] != 0u || buf[pos + 1u] != 0u ||
            buf[pos + 2u] != 0u || buf[pos + 3u] != 0u) {
            return VB_ERR_IO; /* >4 GiB frame not supported on MCU */
        }
        payload_len = ((uint32_t)buf[pos + 4u] << 24) |
                      ((uint32_t)buf[pos + 5u] << 16) |
                      ((uint32_t)buf[pos + 6u] << 8) |
                      (uint32_t)buf[pos + 7u];
        pos += 8u;
    }

    if (masked) {
        if (buf_len < pos + 4u) return VB_ERR_NOT_READY;
        mask[0] = buf[pos];
        mask[1] = buf[pos + 1u];
        mask[2] = buf[pos + 2u];
        mask[3] = buf[pos + 3u];
        pos += 4u;
    }

    if (payload_len > buf_len - pos) return VB_ERR_NOT_READY;

    if (masked) {
        uint32_t i;
        for (i = 0u; i < payload_len; i++) {
            buf[pos + i] ^= mask[i & 3u];
        }
    }

    frame->fin = (uint8_t)((b0 & 0x80u) ? 1u : 0u);
    frame->opcode = (uint8_t)(b0 & 0x0Fu);
    frame->masked = masked;
    frame->payload_len = payload_len;
    frame->payload = buf + pos;
    *consumed = pos + payload_len;
    return VB_OK;
}

/* ---- 8-byte little-endian binary audio header ---- */

int vb_ws_audio_hdr_encode(const vb_ws_audio_hdr_t *hdr, uint8_t out[VB_WS_AUDIO_HDR_LEN])
{
    if (hdr == NULL || out == NULL) return VB_ERR_INVALID_ARG;
    out[0] = hdr->frame_type;
    out[1] = hdr->flags;
    out[2] = (uint8_t)(hdr->turn_id & 0xFFu);
    out[3] = (uint8_t)((hdr->turn_id >> 8) & 0xFFu);
    out[4] = (uint8_t)(hdr->seq & 0xFFu);
    out[5] = (uint8_t)((hdr->seq >> 8) & 0xFFu);
    out[6] = (uint8_t)(hdr->payload_len & 0xFFu);
    out[7] = (uint8_t)((hdr->payload_len >> 8) & 0xFFu);
    return VB_OK;
}

int vb_ws_audio_hdr_decode(const uint8_t in[VB_WS_AUDIO_HDR_LEN], vb_ws_audio_hdr_t *hdr)
{
    if (in == NULL || hdr == NULL) return VB_ERR_INVALID_ARG;
    hdr->frame_type = in[0];
    hdr->flags = in[1];
    hdr->turn_id = (uint16_t)((uint16_t)in[2] | ((uint16_t)in[3] << 8));
    hdr->seq = (uint16_t)((uint16_t)in[4] | ((uint16_t)in[5] << 8));
    hdr->payload_len = (uint16_t)((uint16_t)in[6] | ((uint16_t)in[7] << 8));
    return VB_OK;
}
