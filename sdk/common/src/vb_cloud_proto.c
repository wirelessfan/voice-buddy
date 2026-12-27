/* vb_cloud_proto.c — bounded JSON encoding/decoding for the device chat path. */
#include "vb_cloud_proto.h"

#include <stdio.h>
#include <string.h>

static int valid_text(const char *s, size_t max_len)
{
    return s != NULL && s[0] != '\0' && strlen(s) <= max_len;
}

static int append_json_string(char *out, size_t cap, size_t *used,
                              const char *text)
{
    size_t i;
    int n;

    if (text == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    n = snprintf(out + *used, cap - *used, "\"");
    if (n < 0 || (size_t)n >= cap - *used) {
        return VB_ERR_NO_MEM;
    }
    *used += (size_t)n;
    for (i = 0; text[i] != '\0'; i++) {
        unsigned char ch = (unsigned char)text[i];
        const char *escaped = NULL;
        char one[7];

        if (ch == '"') escaped = "\\\"";
        else if (ch == '\\') escaped = "\\\\";
        else if (ch == '\n') escaped = "\\n";
        else if (ch == '\r') escaped = "\\r";
        else if (ch == '\t') escaped = "\\t";
        if (escaped != NULL) {
            n = snprintf(out + *used, cap - *used, "%s", escaped);
        } else if (ch < 0x20u) {
            n = snprintf(one, sizeof(one), "\\u%04x", ch);
            if (n > 0) {
                n = snprintf(out + *used, cap - *used, "%s", one);
            }
        } else {
            n = snprintf(out + *used, cap - *used, "%c", ch);
        }
        if (n < 0 || (size_t)n >= cap - *used) {
            return VB_ERR_NO_MEM;
        }
        *used += (size_t)n;
    }
    n = snprintf(out + *used, cap - *used, "\"");
    if (n < 0 || (size_t)n >= cap - *used) {
        return VB_ERR_NO_MEM;
    }
    *used += (size_t)n;
    return VB_OK;
}

int vb_cloud_chat_build(const vb_cloud_chat_request_t *request,
                        char *out, uint16_t out_cap, uint16_t *out_len)
{
    size_t used = 0;
    int n;
    int rc;

    if (request == NULL || out == NULL || out_cap == 0u ||
        !valid_text(request->device_id, VB_CLOUD_DEVICE_ID_MAX) ||
        !valid_text(request->session_id, VB_CLOUD_SESSION_ID_MAX) ||
        !valid_text(request->text, VB_CLOUD_TEXT_MAX)) {
        return VB_ERR_INVALID_ARG;
    }
    n = snprintf(out, out_cap, "{\"version\":%u,\"type\":\"chat\",\"device_id\":",
                 VB_CLOUD_PROTO_VERSION);
    if (n < 0 || (size_t)n >= out_cap) return VB_ERR_NO_MEM;
    used = (size_t)n;
    rc = append_json_string(out, out_cap, &used, request->device_id);
    if (rc != VB_OK) return rc;
    n = snprintf(out + used, out_cap - used, ",\"session_id\":");
    if (n < 0 || (size_t)n >= out_cap - used) return VB_ERR_NO_MEM;
    used += (size_t)n;
    rc = append_json_string(out, out_cap, &used, request->session_id);
    if (rc != VB_OK) return rc;
    n = snprintf(out + used, out_cap - used, ",\"seq\":%u,\"text\":", request->seq);
    if (n < 0 || (size_t)n >= out_cap - used) return VB_ERR_NO_MEM;
    used += (size_t)n;
    rc = append_json_string(out, out_cap, &used, request->text);
    if (rc != VB_OK) return rc;
    n = snprintf(out + used, out_cap - used, "}");
    if (n < 0 || (size_t)n >= out_cap - used) return VB_ERR_NO_MEM;
    used += (size_t)n;
    if (out_len != NULL) *out_len = (uint16_t)used;
    return VB_OK;
}

static const char *find_key(const char *json, uint16_t len, const char *key)
{
    char needle[48];
    int n = snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char *end = json + len;
    const char *p;

    if (n < 0 || (size_t)n >= sizeof(needle)) return NULL;
    for (p = json; p + n <= end; p++) {
        if (memcmp(p, needle, (size_t)n) == 0) {
            const char *val = p + n;
            while (val < end && (*val == ' ' || *val == '\t' ||
                                 *val == '\r' || *val == '\n')) {
                val++;
            }
            return val;
        }
    }
    return NULL;
}

static int parse_uint(const char *p, const char *end, uint32_t *value)
{
    uint32_t result = 0;
    if (p == NULL || value == NULL || p >= end || *p < '0' || *p > '9') {
        return VB_ERR_IO;
    }
    while (p < end && *p >= '0' && *p <= '9') {
        if (result > (UINT32_MAX - (uint32_t)(*p - '0')) / 10u) return VB_ERR_IO;
        result = result * 10u + (uint32_t)(*p - '0');
        p++;
    }
    *value = result;
    return VB_OK;
}

static int append_utf8(char *out, size_t cap, size_t *used, uint32_t cp)
{
    uint8_t bytes[4];
    size_t count;
    size_t i;

    if (cp <= 0x7fu) {
        bytes[0] = (uint8_t)cp;
        count = 1u;
    } else if (cp <= 0x7ffu) {
        bytes[0] = (uint8_t)(0xc0u | (cp >> 6));
        bytes[1] = (uint8_t)(0x80u | (cp & 0x3fu));
        count = 2u;
    } else if (cp <= 0xffffu) {
        bytes[0] = (uint8_t)(0xe0u | (cp >> 12));
        bytes[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3fu));
        bytes[2] = (uint8_t)(0x80u | (cp & 0x3fu));
        count = 3u;
    } else if (cp <= 0x10ffffu) {
        bytes[0] = (uint8_t)(0xf0u | (cp >> 18));
        bytes[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3fu));
        bytes[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3fu));
        bytes[3] = (uint8_t)(0x80u | (cp & 0x3fu));
        count = 4u;
    } else {
        return VB_ERR_IO;
    }
    if (*used + count >= cap) return VB_ERR_NO_MEM;
    for (i = 0u; i < count; i++) out[(*used)++] = (char)bytes[i];
    return VB_OK;
}

static int hex_value(unsigned char ch)
{
    if (ch >= '0' && ch <= '9') return (int)(ch - '0');
    if (ch >= 'a' && ch <= 'f') return (int)(ch - 'a') + 10;
    if (ch >= 'A' && ch <= 'F') return (int)(ch - 'A') + 10;
    return -1;
}

static int parse_u16_escape(const char **cursor, const char *end,
                            uint32_t *value)
{
    const char *p = *cursor;
    uint32_t result = 0u;
    int digit;
    unsigned i;

    if ((size_t)(end - p) < 4u) return VB_ERR_IO;
    for (i = 0u; i < 4u; i++) {
        digit = hex_value((unsigned char)p[i]);
        if (digit < 0) return VB_ERR_IO;
        result = (result << 4) | (uint32_t)digit;
    }
    *cursor = p + 4;
    *value = result;
    return VB_OK;
}

static int parse_string(const char *p, const char *end, char *out, size_t cap)
{
    size_t used = 0;
    if (p == NULL || out == NULL || cap == 0u || p >= end || *p != '"') {
        return VB_ERR_IO;
    }
    p++;
    while (p < end && *p != '"') {
        unsigned char ch = (unsigned char)*p++;
        if (ch == '\\') {
            uint32_t cp;
            uint32_t low;

            if (p >= end) return VB_ERR_IO;
            ch = (unsigned char)*p++;
            if (ch == 'n') ch = '\n';
            else if (ch == 'r') ch = '\r';
            else if (ch == 't') ch = '\t';
            else if (ch == 'u') {
                if (parse_u16_escape(&p, end, &cp) != VB_OK) return VB_ERR_IO;
                if (cp >= 0xd800u && cp <= 0xdbffu) {
                    if ((size_t)(end - p) < 6u || p[0] != '\\' || p[1] != 'u') {
                        return VB_ERR_IO;
                    }
                    p += 2;
                    if (parse_u16_escape(&p, end, &low) != VB_OK ||
                        low < 0xdc00u || low > 0xdfffu) return VB_ERR_IO;
                    cp = 0x10000u + ((cp - 0xd800u) << 10) + (low - 0xdc00u);
                } else if (cp >= 0xdc00u && cp <= 0xdfffu) {
                    return VB_ERR_IO;
                }
                if (append_utf8(out, cap, &used, cp) != VB_OK) return VB_ERR_NO_MEM;
                continue;
            } else if (ch != '"' && ch != '\\' && ch != '/') return VB_ERR_IO;
        }
        if (used + 1u >= cap) return VB_ERR_NO_MEM;
        out[used++] = (char)ch;
    }
    if (p >= end || *p != '"') return VB_ERR_IO;
    out[used] = '\0';
    return VB_OK;
}

int vb_cloud_chat_parse_result(const char *json, uint16_t json_len,
                              vb_cloud_chat_result_t *out)
{
    char type[16];
    const char *end;
    const char *p;
    uint32_t version;

    if (json == NULL || out == NULL || json_len == 0u) return VB_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    end = json + json_len;
    p = find_key(json, json_len, "version");
    if (parse_uint(p, end, &version) != VB_OK || version != VB_CLOUD_PROTO_VERSION)
        return VB_ERR_IO;
    p = find_key(json, json_len, "type");
    if (parse_string(p, end, type, sizeof(type)) != VB_OK || strcmp(type, "chat_result") != 0)
        return VB_ERR_IO;
    p = find_key(json, json_len, "session_id");
    if (parse_string(p, end, out->session_id, sizeof(out->session_id)) != VB_OK)
        return VB_ERR_IO;
    p = find_key(json, json_len, "seq");
    if (parse_uint(p, end, &out->seq) != VB_OK) return VB_ERR_IO;
    p = find_key(json, json_len, "answer");
    if (parse_string(p, end, out->answer, sizeof(out->answer)) != VB_OK) return VB_ERR_IO;
    return VB_OK;
}

int vb_cloud_voice_parse_result(const char *json, uint16_t json_len,
                                vb_cloud_voice_result_t *out)
{
    char type[16];
    const char *end;
    const char *p;
    uint32_t version;

    if (json == NULL || out == NULL || json_len == 0u) return VB_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    end = json + json_len;
    p = find_key(json, json_len, "version");
    if (parse_uint(p, end, &version) != VB_OK || version != VB_CLOUD_PROTO_VERSION)
        return VB_ERR_IO;
    p = find_key(json, json_len, "type");
    if (parse_string(p, end, type, sizeof(type)) != VB_OK || strcmp(type, "voice_result") != 0)
        return VB_ERR_IO;
    p = find_key(json, json_len, "session_id");
    if (parse_string(p, end, out->session_id, sizeof(out->session_id)) != VB_OK)
        return VB_ERR_IO;
    p = find_key(json, json_len, "seq");
    if (parse_uint(p, end, &out->seq) != VB_OK) return VB_ERR_IO;
    p = find_key(json, json_len, "transcript");
    if (parse_string(p, end, out->transcript, sizeof(out->transcript)) != VB_OK)
        return VB_ERR_IO;
    p = find_key(json, json_len, "answer");
    if (parse_string(p, end, out->answer, sizeof(out->answer)) != VB_OK)
        return VB_ERR_IO;
    return VB_OK;
}
