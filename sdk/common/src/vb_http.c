/* vb_http.c — bounded HTTP/1.1 request headers and response parsing (device side). */
#include "vb_http.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int valid_id(const char *s)
{
    uint32_t i;

    if (s == NULL) return 0;
    for (i = 0; i <= VB_CLOUD_DEVICE_ID_MAX; ++i) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == '\0') return i > 0;
        if (i == VB_CLOUD_DEVICE_ID_MAX) return 0;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == ':' || ch == '-'))
            return 0;
    }
    return 0; /* longer than the contract allows */
}

/* bounded append: returns 0 or -1 when the buffer is full */
static int put(char *out, uint16_t cap, uint16_t *used, const char *fmt, ...)
{
    va_list ap;
    int n;

    if (*used >= cap) return -1;
    va_start(ap, fmt);
    n = vsnprintf(out + *used, (size_t)(cap - *used), fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= (size_t)(cap - *used)) return -1;
    *used = (uint16_t)(*used + (uint16_t)n);
    return 0;
}

static int put_common(char *out, uint16_t cap, uint16_t *used, const char *host,
                      const char *path, const char *authorization)
{
    if (host == NULL || host[0] == '\0' || path == NULL || path[0] != '/') return VB_ERR_INVALID_ARG;
    if (strchr(host, '\r') != NULL || strchr(host, '\n') != NULL ||
        strchr(path, '\r') != NULL || strchr(path, '\n') != NULL) return VB_ERR_INVALID_ARG;
    if (authorization != NULL &&
        (strchr(authorization, '\r') != NULL || strchr(authorization, '\n') != NULL))
        return VB_ERR_INVALID_ARG;
    if (put(out, cap, used, "POST %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n", path, host) != 0)
        return VB_ERR_NO_MEM;
    if (authorization != NULL && authorization[0] != '\0') {
        if (put(out, cap, used, "Authorization: Bearer %s\r\n", authorization) != 0)
            return VB_ERR_NO_MEM;
    }
    return VB_OK;
}

int vb_http_audio_meta_valid(const vb_cloud_audio_meta_t *meta)
{
    uint16_t rate;

    if (meta == NULL) return 0;
    if (!valid_id(meta->device_id) || !valid_id(meta->session_id) ||
        meta->channels != 1u || meta->sample_count == 0u ||
        meta->duration_ms == 0u || meta->duration_ms > 8000u ||
        meta->payload_bytes == 0u || meta->payload_bytes > VB_HTTP_AUDIO_PAYLOAD_MAX ||
        meta->payload_bytes != (meta->sample_count + 1u) / 2u ||
        meta->sample_count > (uint32_t)VB_HTTP_AUDIO_PAYLOAD_MAX * 2u)
        return 0;
    if (meta->profile == VB_CLOUD_PROFILE_STANDARD) rate = 16000u;
    else if (meta->profile == VB_CLOUD_PROFILE_LOW_COST) rate = 8000u;
    else return 0;
    if (meta->sample_rate != rate) return 0;
    /* gateway: sample_count <= rate * 8 s, duration_ms == ceil(count*1000/rate) */
    if (meta->sample_count > (uint32_t)rate * 8u) return 0;
    if (meta->duration_ms != (meta->sample_count * 1000u + rate - 1u) / rate)
        return 0;
    return 1;
}

int vb_http_audio_headers(const vb_http_audio_request_t *request,
                          char *out, uint16_t out_cap, uint16_t *out_len)
{
    const vb_cloud_audio_meta_t *meta;
    uint16_t used = 0;
    uint16_t rate;
    const char *profile;
    int rc;

    if (request == NULL || out == NULL || out_cap == 0u || out_len == NULL ||
        request->meta == NULL) return VB_ERR_INVALID_ARG;
    meta = request->meta;
    if (!vb_http_audio_meta_valid(meta)) return VB_ERR_INVALID_ARG;
    if (meta->profile == VB_CLOUD_PROFILE_STANDARD) {
        rate = 16000u;
        profile = "standard";
    } else {
        rate = 8000u;
        profile = "low_cost";
    }

    rc = put_common(out, out_cap, &used, request->host, request->path, request->authorization);
    if (rc != VB_OK) return rc;
    if (put(out, out_cap, &used,
            "Content-Type: audio/x-ima-adpcm\r\nContent-Length: %u\r\n"
            "X-VB-Version: %u\r\nX-VB-Device-Id: %s\r\nX-VB-Session-Id: %s\r\n"
            "X-VB-Seq: %u\r\nX-VB-Codec: ima_adpcm\r\nX-VB-Profile: %s\r\n"
            "X-VB-Sample-Rate: %u\r\nX-VB-Channels: 1\r\nX-VB-Duration-Ms: %u\r\n"
            "X-VB-Sample-Count: %u\r\n\r\n",
            (unsigned)meta->payload_bytes, (unsigned)VB_CLOUD_PROTO_VERSION,
            meta->device_id, meta->session_id, (unsigned)meta->seq, profile,
            (unsigned)rate, (unsigned)meta->duration_ms, (unsigned)meta->sample_count) != 0)
        return VB_ERR_NO_MEM;
    *out_len = used;
    return VB_OK;
}

int vb_http_json_headers(const char *host, const char *path,
                         const char *authorization, uint16_t json_len,
                         char *out, uint16_t out_cap, uint16_t *out_len)
{
    uint16_t used = 0;
    int rc;

    if (out == NULL || out_cap == 0u || out_len == NULL || json_len == 0u)
        return VB_ERR_INVALID_ARG;
    rc = put_common(out, out_cap, &used, host, path, authorization);
    if (rc != VB_OK) return rc;
    if (put(out, out_cap, &used,
            "Content-Type: application/json\r\nContent-Length: %u\r\n\r\n",
            (unsigned)json_len) != 0)
        return VB_ERR_NO_MEM;
    *out_len = used;
    return VB_OK;
}

int vb_http_find(const char *hay, uint32_t hay_len, const char *needle, uint32_t needle_len)
{
    uint32_t i, j;

    if (hay == NULL || needle == NULL || needle_len == 0u || needle_len > hay_len) return -1;
    for (i = 0; i + needle_len <= hay_len; ++i) {
        for (j = 0; j < needle_len; ++j) {
            unsigned char a = (unsigned char)hay[i + j];
            unsigned char b = (unsigned char)needle[j];
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (unsigned char)(b - 'A' + 'a');
            if (a != b) break;
        }
        if (j == needle_len) return (int)i;
    }
    return -1;
}

/* Parse a positive decimal from [s, end); returns digits consumed or 0. */
static uint32_t parse_uint(const char *s, const char *end, uint32_t *out)
{
    uint64_t v = 0;
    const char *p = s;

    while (p < end && *p >= '0' && *p <= '9') {
        v = v * 10u + (uint64_t)(*p - '0');
        if (v > 0xffffffffull) return 0;
        ++p;
    }
    if (p == s) return 0;
    *out = (uint32_t)v;
    return (uint32_t)(p - s);
}

int vb_http_response_parse(const char *raw, uint32_t len, vb_http_response_t *out)
{
    const char *end;
    const char *p, *line_end, *hdr_end;
    uint32_t v;
    int status;

    if (raw == NULL || out == NULL) return VB_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (len < 5u) {
        /* a prefix of "HTTP/" is not garbage yet: wait for more bytes */
        return strncmp(raw, "HTTP/", len) == 0 ? VB_ERR_NOT_READY : VB_ERR_IO;
    }
    if (strncmp(raw, "HTTP/", 5) != 0) return VB_ERR_IO;
    end = raw + len;
    /* status line: "HTTP/1.x NNN ...\r\n" */
    line_end = memchr(raw, '\n', (size_t)len);
    if (line_end == NULL) return VB_ERR_NOT_READY;
    if (line_end - raw < 12 || line_end[-1] != '\r') return VB_ERR_IO;
    p = raw + 5;
    while (p < line_end && *p != ' ') ++p;
    while (p < line_end && *p == ' ') ++p;
    if (parse_uint(p, line_end, &v) != 3u || v < 100u || v > 999u) return VB_ERR_IO;
    status = (int)v;
    p += 3;
    if (p < line_end && *p != ' ' && *p != '\r') return VB_ERR_IO;

    /* end of headers: the first empty line ("\r\n\r\n" or "\n\n"). The leading
     * CRLF of "\r\n\r\n" is the one ending the previous line, so the search
     * starts at the CR just before line_end (a reply without headers has its
     * blank line right after the status line). */
    hdr_end = NULL;
    for (p = line_end - 1; p + 1 < end; ++p) {
        if (p + 3 < end && p[0] == '\r' && p[1] == '\n' && p[2] == '\r' && p[3] == '\n') {
            hdr_end = p + 4;
            break;
        }
        if (p[0] == '\n' && p[1] == '\n') {
            hdr_end = p + 2;
            break;
        }
    }
    if (hdr_end == NULL) {
        out->status = (uint16_t)status;  /* status known, headers still arriving */
        return VB_ERR_NOT_READY;
    }
    out->status = (uint16_t)status;
    out->headers_done = 1u;

    /* header lines between line_end+1 and hdr_end */
    p = line_end + 1;
    while (p < hdr_end) {
        const char *next = memchr(p, '\n', (size_t)(hdr_end - p));
        const char *he;
        if (next == NULL) break;
        he = (next > p && next[-1] == '\r') ? next - 1 : next;
        if (he > p) {
            if (vb_http_find(p, (uint32_t)(he - p), "content-length:", 15) == 0) {
                const char *q = p + 15;
                while (q < he && (*q == ' ' || *q == '\t')) ++q;
                if (parse_uint(q, he, &v) != 0) {
                    out->has_content_length = 1u;
                    out->content_length = v;
                }
            } else if (vb_http_find(p, (uint32_t)(he - p), "transfer-encoding:", 18) == 0) {
                if (vb_http_find(p, (uint32_t)(he - p), "chunked", 7) >= 0)
                    out->chunked = 1u;
            }
        }
        p = next + 1;
    }
    out->body_offset = (uint32_t)(hdr_end - raw);
    out->body_len = out->body_offset <= len ? len - out->body_offset : 0u;
    return VB_OK;
}

int vb_http_response_complete(const vb_http_response_t *response,
                              uint32_t raw_len, int eof)
{
    if (response == NULL || !response->headers_done) return 0;
    if (response->chunked) return 0;
    if (response->has_content_length) {
        (void)raw_len;
        return response->body_len >= response->content_length;
    }
    return eof ? 1 : 0;
}
