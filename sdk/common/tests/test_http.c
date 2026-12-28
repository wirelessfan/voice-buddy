/* test_http.c — host regression for vb_http: audio/chat request headers and
 * the bounded HTTP response parser (status line, headers, Content-Length,
 * chunked rejection, partial headers/body). */
#include <stdio.h>
#include <string.h>

#include "vb_http.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL:%d: %s\n", __LINE__, #x); return 1; } } while (0)

static int build_audio(char *out, uint16_t cap, uint16_t *len, uint32_t samples,
                       uint32_t rate, uint8_t profile, const char *auth)
{
    vb_cloud_audio_meta_t meta;
    vb_http_audio_request_t req;

    memset(&meta, 0, sizeof(meta));
    meta.sample_rate = rate;
    meta.sample_count = samples;
    meta.duration_ms = (samples * 1000u + rate - 1u) / rate;
    meta.payload_bytes = (samples + 1u) / 2u;
    meta.seq = 7u;
    meta.session_id = "session-001";
    meta.device_id = "xr872-0001";
    meta.channels = 1u;
    meta.profile = profile;
    req.host = "123.56.217.104";
    req.path = "/voice-buddy/v1/audio";
    req.authorization = auth;
    req.meta = &meta;
    return vb_http_audio_headers(&req, out, cap, len);
}

int main(void)
{
    char hdr[VB_HTTP_REQUEST_HEADERS_MAX];
    char small[256];
    uint16_t len = 0;
    vb_http_response_t r;

    /* 16 kHz standard: 3200 samples (200 ms) -> 1600 ADPCM bytes */
    CHECK(build_audio(hdr, sizeof(hdr), &len, 3200u, 16000u, VB_CLOUD_PROFILE_STANDARD, "tok") == VB_OK);
    hdr[len] = '\0';
    CHECK(strstr(hdr, "POST /voice-buddy/v1/audio HTTP/1.1\r\n") == hdr);
    CHECK(strstr(hdr, "Host: 123.56.217.104\r\n") != NULL);
    CHECK(strstr(hdr, "Authorization: Bearer tok\r\n") != NULL);
    CHECK(strstr(hdr, "Content-Type: audio/x-ima-adpcm\r\n") != NULL);
    CHECK(strstr(hdr, "Content-Length: 1600\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Version: 1\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Device-Id: xr872-0001\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Session-Id: session-001\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Seq: 7\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Codec: ima_adpcm\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Profile: standard\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Sample-Rate: 16000\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Channels: 1\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Duration-Ms: 200\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Sample-Count: 3200\r\n") != NULL);
    CHECK(strcmp(hdr + len - 4, "\r\n\r\n") == 0);
    /* no authorization header when none is given */
    CHECK(build_audio(hdr, sizeof(hdr), &len, 3200u, 16000u, VB_CLOUD_PROFILE_STANDARD, NULL) == VB_OK);
    CHECK(vb_http_find(hdr, len, "Authorization", 13) < 0);
    /* 8 kHz low_cost, 800 samples (100 ms) -> 400 bytes; odd sample count -> ceil */
    CHECK(build_audio(hdr, sizeof(hdr), &len, 801u, 8000u, VB_CLOUD_PROFILE_LOW_COST, NULL) == VB_OK);
    hdr[len] = '\0';
    CHECK(strstr(hdr, "Content-Length: 401\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Profile: low_cost\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Sample-Rate: 8000\r\n") != NULL);
    CHECK(strstr(hdr, "X-VB-Duration-Ms: 101\r\n") != NULL);

    /* mismatched rate/profile, duration, payload, sample count, caps, bad ids */
    CHECK(build_audio(hdr, sizeof(hdr), &len, 800u, 16000u, VB_CLOUD_PROFILE_LOW_COST, NULL) == VB_ERR_INVALID_ARG);
    CHECK(build_audio(small, sizeof(small), &len, 3200u, 16000u, VB_CLOUD_PROFILE_STANDARD, NULL) == VB_ERR_NO_MEM);
    {
        vb_cloud_audio_meta_t meta;
        vb_http_audio_request_t req;
        memset(&meta, 0, sizeof(meta));
        meta.sample_rate = 16000u; meta.sample_count = 1600u; meta.duration_ms = 100u;
        meta.payload_bytes = 800u; meta.device_id = "bad id"; meta.session_id = "s";
        meta.channels = 1u; meta.profile = VB_CLOUD_PROFILE_STANDARD;
        req.host = "h"; req.path = "/v1/audio"; req.authorization = NULL; req.meta = &meta;
        CHECK(vb_http_audio_headers(&req, hdr, sizeof(hdr), &len) == VB_ERR_INVALID_ARG);
        meta.device_id = "ok";
        meta.duration_ms = 99u;  /* not ceil(1600*1000/16000) = 100 */
        CHECK(vb_http_audio_headers(&req, hdr, sizeof(hdr), &len) == VB_ERR_INVALID_ARG);
        meta.duration_ms = 100u; meta.payload_bytes = 799u;
        CHECK(vb_http_audio_headers(&req, hdr, sizeof(hdr), &len) == VB_ERR_INVALID_ARG);
        req.path = "v1/audio";
        CHECK(vb_http_audio_headers(&req, hdr, sizeof(hdr), &len) == VB_ERR_INVALID_ARG);
        req.path = "/v1/audio"; req.host = "bad\r\nhost";
        CHECK(vb_http_audio_headers(&req, hdr, sizeof(hdr), &len) == VB_ERR_INVALID_ARG);
        /* exact VB_CLOUD_DEVICE_ID_MAX (64 chars) must be accepted; 65 chars rejected */
        {
            char max_id[VB_CLOUD_DEVICE_ID_MAX + 2u];
            memset(max_id, 'a', VB_CLOUD_DEVICE_ID_MAX);
            max_id[VB_CLOUD_DEVICE_ID_MAX] = '\0';
            req.host = "h";
            meta.payload_bytes = 800u;
            meta.device_id = max_id;
            meta.session_id = max_id;
            CHECK(vb_http_audio_headers(&req, hdr, sizeof(hdr), &len) == VB_OK);
            max_id[VB_CLOUD_DEVICE_ID_MAX] = 'b';
            max_id[VB_CLOUD_DEVICE_ID_MAX + 1u] = '\0';
            CHECK(vb_http_audio_headers(&req, hdr, sizeof(hdr), &len) == VB_ERR_INVALID_ARG);
        }
    }

    /* chat JSON headers */
    CHECK(vb_http_json_headers("10.0.2.2:18082", "/v1/chat", "t", 113u, hdr, sizeof(hdr), &len) == VB_OK);
    hdr[len] = '\0';
    CHECK(strstr(hdr, "POST /v1/chat HTTP/1.1\r\n") == hdr);
    CHECK(strstr(hdr, "Authorization: Bearer t\r\n") != NULL);
    CHECK(strstr(hdr, "Content-Type: application/json\r\n") != NULL);
    CHECK(strstr(hdr, "Content-Length: 113\r\n") != NULL);
    CHECK(vb_http_json_headers("h", "/v1/chat", NULL, 0u, hdr, sizeof(hdr), &len) == VB_ERR_INVALID_ARG);

    /* response: 200 with Content-Length */
    {
        const char resp[] =
            "HTTP/1.0 200 OK\r\nServer: voice-buddy-gateway/0.2\r\n"
            "Content-Type: application/json; charset=utf-8\r\nContent-Length: 5\r\n\r\nhello";
        CHECK(vb_http_response_parse(resp, (uint32_t)strlen(resp), &r) == VB_OK);
        CHECK(r.status == 200u && r.headers_done == 1u && r.has_content_length == 1u);
        CHECK(r.content_length == 5u && r.body_len == 5u);
        CHECK(strncmp(resp + r.body_offset, "hello", 5) == 0);
        CHECK(vb_http_response_complete(&r, (uint32_t)strlen(resp), 0) == 1);
        /* body still arriving: 3 of 5 bytes -> header present, body incomplete */
        CHECK(vb_http_response_parse(resp, (uint32_t)strlen(resp) - 2u, &r) == VB_OK);
        CHECK(r.status == 200u && r.body_len == 3u);
        CHECK(vb_http_response_complete(&r, (uint32_t)strlen(resp) - 2u, 0) == 0);
    }
    /* response headers still incomplete -> NOT_READY, status is known */
    {
        const char partial[] = "HTTP/1.1 400 Bad Request\r\nContent-Len";
        CHECK(vb_http_response_parse(partial, (uint32_t)strlen(partial), &r) == VB_ERR_NOT_READY);
        CHECK(r.status == 400u && r.headers_done == 0u);
        CHECK(vb_http_response_complete(&r, (uint32_t)strlen(partial), 0) == 0);
    }
    /* no Content-Length -> complete at EOF only */
    {
        const char resp[] = "HTTP/1.0 200 OK\r\n\r\n{\"a\":1}";
        CHECK(vb_http_response_parse(resp, (uint32_t)strlen(resp), &r) == VB_OK);
        CHECK(r.status == 200u && r.has_content_length == 0u && r.body_len == 7u);
        CHECK(vb_http_response_complete(&r, (uint32_t)strlen(resp), 0) == 0);
        CHECK(vb_http_response_complete(&r, (uint32_t)strlen(resp), 1) == 1);
    }
    /* chunked reply is never complete for this device */
    {
        const char resp[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n";
        CHECK(vb_http_response_parse(resp, (uint32_t)strlen(resp), &r) == VB_OK);
        CHECK(r.chunked == 1u);
        CHECK(vb_http_response_complete(&r, (uint32_t)strlen(resp), 1) == 0);
    }
    /* garbage and truncated status lines are I/O errors */
    {
        const char bad[] = "SSH-2.0-OpenSSH\r\n\r\n";
        const char bad2[] = "HTTP/1.1 20";
        CHECK(vb_http_response_parse(bad, (uint32_t)strlen(bad), &r) == VB_ERR_IO);
        CHECK(vb_http_response_parse(bad2, (uint32_t)strlen(bad2), &r) == VB_ERR_NOT_READY);
        CHECK(vb_http_response_parse("HTTP/1.1 abc OK\r\n\r\n", 21u, &r) == VB_ERR_IO);
    }
    /* case-insensitive header names */
    {
        const char resp[] = "HTTP/1.0 401 Unauthorized\r\ncontent-length: 2\r\n\r\n{}";
        CHECK(vb_http_response_parse(resp, (uint32_t)strlen(resp), &r) == VB_OK);
        CHECK(r.status == 401u && r.has_content_length == 1u && r.content_length == 2u);
    }
    puts("PASS: vb_http (audio/chat headers, Content-Length rules, response parser, chunked/partial/garbage)");
    return 0;
}
