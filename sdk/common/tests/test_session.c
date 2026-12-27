#include <stdio.h>
#include <string.h>

#include "vb_session.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL:%d: %s\n", __LINE__, #x); return 1; } } while (0)

typedef struct test_cloud {
    void (*on_message)(void *ctx, vb_event_t event, const void *data);
    void *event_ctx;
    uint32_t connect_calls;
    uint32_t send_calls;
    uint32_t disconnect_calls;
    vb_cloud_audio_done_cb audio_done;
    void *audio_event_ctx;
    uint32_t upload_calls;
    uint32_t cancel_calls;
    uint32_t last_seq;
    uint32_t source_bytes;
    char request[VB_SESSION_JSON_MAX];
} test_cloud_t;

static int cloud_connect(void *ctx, const vb_cloud_cfg_t *cfg,
                         void (*on_message)(void *ctx, vb_event_t event,
                                            const void *data),
                         void *event_ctx)
{
    test_cloud_t *cloud = (test_cloud_t *)ctx;
    CHECK(cfg != NULL && cfg->device_id != NULL);
    cloud->on_message = on_message;
    cloud->event_ctx = event_ctx;
    cloud->connect_calls++;
    return VB_OK;
}

static int cloud_send(void *ctx, const char *json, uint16_t len)
{
    test_cloud_t *cloud = (test_cloud_t *)ctx;
    const char response[] =
        "{\"version\":1,\"type\":\"chat_result\","
        "\"session_id\":\"host-session\",\"seq\":1,"
        "\"answer\":\"\\u4f60\\u597d\\uff0c\\u6211\\u5728\\u542c\\u3002\"}";

    CHECK(len < sizeof(cloud->request));
    memcpy(cloud->request, json, len);
    cloud->request[len] = '\0';
    cloud->send_calls++;
    cloud->on_message(cloud->event_ctx, VB_EVENT_CLOUD_MESSAGE, response);
    return VB_OK;
}

static void cloud_disconnect(void *ctx)
{
    ((test_cloud_t *)ctx)->disconnect_calls++;
}

static int cloud_upload_audio(void *ctx, const vb_cloud_audio_meta_t *meta,
                              const vb_cloud_audio_source_t *source,
                              vb_cloud_audio_done_cb done_cb, void *event_ctx)
{
    test_cloud_t *cloud = (test_cloud_t *)ctx;
    uint8_t body[8];
    uint16_t body_len = 0u;
    if (meta == NULL || source == NULL || source->read == NULL || done_cb == NULL)
        return VB_ERR_INVALID_ARG;
    if (source->read(source->ctx, 0u, body, sizeof(body), &body_len) != VB_OK ||
        body_len != meta->payload_bytes) return VB_ERR_IO;
    cloud->last_seq = meta->seq;
    cloud->source_bytes = body_len;
    cloud->audio_done = done_cb;
    cloud->audio_event_ctx = event_ctx;
    cloud->upload_calls++;
    return VB_OK;
}

static int cloud_cancel_audio(void *ctx)
{
    ((test_cloud_t *)ctx)->cancel_calls++;
    return VB_OK;
}

static int source_read(void *ctx, uint32_t offset, uint8_t *dst,
                       uint16_t capacity, uint16_t *out_len)
{
    static const uint8_t payload[] = {0x70u, 0x7fu, 0x0fu};
    (void)ctx;
    if (offset > sizeof(payload) || capacity < sizeof(payload) - offset)
        return VB_ERR_NO_MEM;
    memcpy(dst, payload + offset, sizeof(payload) - offset);
    *out_len = (uint16_t)(sizeof(payload) - offset);
    return VB_OK;
}

static const vb_cloud_ops_t cloud_ops = {
    .connect = cloud_connect,
    .send = cloud_send,
    .disconnect = cloud_disconnect,
    .upload_audio = cloud_upload_audio,
    .cancel_audio = cloud_cancel_audio
};

typedef struct result {
    uint32_t answers;
    uint32_t errors;
    char answer[VB_CLOUD_ANSWER_MAX_BYTES + 1u];
    int error;
} result_t;

static void on_answer(void *ctx, const char *answer, uint16_t len)
{
    result_t *result = (result_t *)ctx;
    if (len >= sizeof(result->answer)) {
        result->error = VB_ERR_NO_MEM;
        result->errors++;
        return;
    }
    memcpy(result->answer, answer, len);
    result->answer[len] = '\0';
    result->answers++;
}

static void on_error(void *ctx, int error)
{
    result_t *result = (result_t *)ctx;
    result->error = error;
    result->errors++;
}

int main(void)
{
    test_cloud_t cloud = {0};
    result_t result = {0};
    vb_session_t session;
    vb_session_cfg_t cfg = {
        &cloud_ops, &cloud, "http://vps.local/v1/chat", "host-qemu",
        "host-session", 30000u, on_answer, on_error, &result
    };
    vb_cloud_audio_meta_t meta = {8000u, 5u, 1u, 3u, 0u, NULL, NULL, 1u, 0u};
    vb_cloud_audio_source_t source = {source_read, NULL};
    char voice_response[256];
    char old_response[256];
    vb_cloud_audio_done_cb old_done;
    void *old_ctx;
    uint32_t old_seq;
    uint32_t round;
    int n;


    /* device_id longer than session_id must not be truncated by session_id length */
    {
        vb_session_t long_dev_session;
        vb_session_cfg_t long_dev_cfg = cfg;
        long_dev_cfg.device_id = "xr872-prod-device-0001";
        long_dev_cfg.session_id = "s1";
        CHECK(vb_session_init(&long_dev_session, &long_dev_cfg) == VB_OK);
        CHECK(strcmp(long_dev_session.device_id, "xr872-prod-device-0001") == 0);
        CHECK(strcmp(long_dev_session.session_id, "s1") == 0);
    }

    CHECK(vb_session_init(&session, &cfg) == VB_OK);
    CHECK(strcmp(session.device_id, "host-qemu") == 0);
    CHECK(strcmp(session.session_id, "host-session") == 0);
    CHECK(vb_session_state(&session) == VB_SESSION_IDLE);
    CHECK(vb_session_start(&session) == VB_OK);
    CHECK(cloud.connect_calls == 1u);
    CHECK(vb_session_state(&session) == VB_SESSION_LISTEN);
    CHECK(vb_session_submit_text(&session, "请简短回答") == VB_OK);
    CHECK(cloud.send_calls == 1u);
    CHECK(strstr(cloud.request, "\"type\":\"chat\"") != NULL);
    CHECK(vb_session_state(&session) == VB_SESSION_SPEAK);
    CHECK(result.answers == 1u);
    CHECK(strcmp(result.answer, "你好，我在听。") == 0);
    CHECK(result.errors == 0u);
    CHECK(vb_session_speak_done(&session) == VB_OK);
    CHECK(vb_session_submit_audio(&session, &meta, &source) == VB_OK);
    CHECK(cloud.upload_calls == 1u);
    CHECK(cloud.source_bytes == 3u && cloud.last_seq == 2u);
    CHECK(vb_session_state(&session) == VB_SESSION_UPLINK);
    n = snprintf(voice_response, sizeof(voice_response),
        "{\"version\":1,\"type\":\"voice_result\",\"session_id\":\"host-session\","
        "\"seq\":%u,\"transcript\":\"你好\",\"answer\":\"语音回答\"}", cloud.last_seq);
    CHECK(n > 0 && (size_t)n < sizeof(voice_response));
    cloud.audio_done(cloud.audio_event_ctx, VB_OK, voice_response, (uint16_t)n);
    CHECK(vb_session_state(&session) == VB_SESSION_SPEAK);
    CHECK(result.answers == 2u);
    CHECK(strcmp(result.answer, "语音回答") == 0);
    CHECK(vb_session_speak_done(&session) == VB_OK);
    for (round = 0u; round < 100u; round++) {
        CHECK(vb_session_submit_audio(&session, &meta, &source) == VB_OK);
        n = snprintf(voice_response, sizeof(voice_response),
            "{\"version\":1,\"type\":\"voice_result\",\"session_id\":\"host-session\","
            "\"seq\":%u,\"transcript\":\"你好\",\"answer\":\"语音回答\"}", cloud.last_seq);
        CHECK(n > 0 && (size_t)n < sizeof(voice_response));
        cloud.audio_done(cloud.audio_event_ctx, VB_OK, voice_response, (uint16_t)n);
        CHECK(vb_session_state(&session) == VB_SESSION_SPEAK);
        CHECK(vb_session_speak_done(&session) == VB_OK);
    }
    CHECK(result.answers == 102u);
    CHECK(vb_session_submit_audio(&session, &meta, &source) == VB_OK);
    old_done = cloud.audio_done;
    old_ctx = cloud.audio_event_ctx;
    old_seq = cloud.last_seq;
    n = snprintf(old_response, sizeof(old_response),
        "{\"version\":1,\"type\":\"voice_result\",\"session_id\":\"host-session\","
        "\"seq\":%u,\"transcript\":\"你好\",\"answer\":\"旧响应\"}", old_seq);
    CHECK(n > 0 && (size_t)n < sizeof(old_response));
    CHECK(vb_session_cancel_audio(&session) == VB_OK);
    CHECK(cloud.cancel_calls == 1u);
    CHECK(vb_session_submit_audio(&session, &meta, &source) == VB_OK);
    n = snprintf(voice_response, sizeof(voice_response),
        "{\"version\":1,\"type\":\"voice_result\",\"session_id\":\"host-session\","
        "\"seq\":%u,\"transcript\":\"你好\",\"answer\":\"新响应\"}", cloud.last_seq);
    CHECK(n > 0 && (size_t)n < sizeof(voice_response));
    old_done(old_ctx, VB_OK, old_response, (uint16_t)strlen(old_response));
    CHECK(vb_session_state(&session) == VB_SESSION_UPLINK);
    CHECK(result.answers == 102u);
    cloud.audio_done(cloud.audio_event_ctx, VB_OK, voice_response, (uint16_t)n);
    CHECK(vb_session_state(&session) == VB_SESSION_SPEAK);
    CHECK(result.answers == 103u);
    CHECK(strcmp(result.answer, "新响应") == 0);
    CHECK(vb_session_speak_done(&session) == VB_OK);
    CHECK(vb_session_stop(&session) == VB_OK);
    CHECK(cloud.disconnect_calls == 1u);
    CHECK(vb_session_state(&session) == VB_SESSION_IDLE);
    printf("PASS: vb_session (text + 101 audio rounds + cancel/late response)\n");
    return 0;
}
