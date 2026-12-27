/* vb_session.c - bounded text conversation state machine. */
#include "vb_session.h"

#include <string.h>

static size_t bounded_strlen(const char *text, size_t cap)
{
    size_t i;

    if (text == NULL) {
        return 0u;
    }
    for (i = 0u; i < cap && text[i] != '\0'; i++) {
        /* bounded scan */
    }
    return i;
}

static uint32_t take_sequence(vb_session_t *session)
{
    uint32_t seq = session->next_seq++;
    if (session->next_seq == 0u) session->next_seq = 1u;
    return seq;
}

static void session_error(vb_session_t *session, int error)
{
    if (session->on_error != NULL) {
        session->on_error(session->cb_ctx, error);
    }
}

static void session_cloud_event(void *ctx, vb_event_t event, const void *data)
{
    vb_session_t *session = (vb_session_t *)ctx;
    vb_cloud_chat_result_t result;
    size_t json_len;
    int rc;

    if (session == NULL || event != VB_EVENT_CLOUD_MESSAGE || data == NULL) {
        return;
    }
    if (session->state != VB_SESSION_UPLINK &&
        session->state != VB_SESSION_THINK) {
        session_error(session, VB_ERR_STATE);
        return;
    }

    json_len = bounded_strlen((const char *)data, VB_SESSION_JSON_MAX);
    if (json_len == VB_SESSION_JSON_MAX) {
        session_error(session, VB_ERR_IO);
        session->state = VB_SESSION_LISTEN;
        return;
    }
    session->state = VB_SESSION_THINK;
    rc = vb_cloud_chat_parse_result((const char *)data, (uint16_t)json_len,
                                    &result);
    if (rc != VB_OK) {
        session_error(session, rc);
        session->state = VB_SESSION_LISTEN;
        return;
    }
    if (result.seq != session->pending_seq ||
        strcmp(result.session_id, session->session_id) != 0) {
        session_error(session, VB_ERR_STATE);
        session->state = VB_SESSION_LISTEN;
        return;
    }

    session->state = VB_SESSION_SPEAK;
    if (session->on_answer != NULL) {
        session->on_answer(session->cb_ctx, result.answer,
                           (uint16_t)bounded_strlen(result.answer,
                                                    sizeof(result.answer)));
    }
}

int vb_session_init(vb_session_t *session, const vb_session_cfg_t *cfg)
{
    size_t dev_len;
    size_t sess_len;

    if (session == NULL || cfg == NULL || cfg->cloud_ops == NULL ||
        cfg->cloud_ops->connect == NULL || cfg->cloud_ops->send == NULL ||
        cfg->device_id == NULL || cfg->session_id == NULL ||
        cfg->device_id[0] == '\0' || cfg->session_id[0] == '\0') {
        return VB_ERR_INVALID_ARG;
    }
    dev_len = bounded_strlen(cfg->device_id, sizeof(session->device_id));
    if (dev_len == 0u || dev_len >= sizeof(session->device_id)) return VB_ERR_INVALID_ARG;
    sess_len = bounded_strlen(cfg->session_id, sizeof(session->session_id));
    if (sess_len == 0u || sess_len >= sizeof(session->session_id)) return VB_ERR_INVALID_ARG;

    memset(session, 0, sizeof(*session));
    session->cloud_ops = cfg->cloud_ops;
    session->cloud_ctx = cfg->cloud_ctx;
    memcpy(session->device_id, cfg->device_id, dev_len + 1u);
    memcpy(session->session_id, cfg->session_id, sess_len + 1u);
    session->cloud_cfg.device_id = session->device_id;
    session->cloud_cfg.gateway_url = cfg->gateway_url;
    session->cloud_cfg.ping_interval_ms = cfg->ping_interval_ms;
    session->on_answer = cfg->on_answer;
    session->on_error = cfg->on_error;
    session->cb_ctx = cfg->cb_ctx;
    session->state = VB_SESSION_IDLE;
    session->next_seq = 1u;
    return VB_OK;
}

int vb_session_start(vb_session_t *session)
{
    int rc;

    if (session == NULL || session->cloud_ops == NULL) return VB_ERR_INVALID_ARG;
    if (session->state != VB_SESSION_IDLE) return VB_ERR_STATE;
    session->state = VB_SESSION_CONNECTING;
    rc = session->cloud_ops->connect(session->cloud_ctx, &session->cloud_cfg,
                                     session_cloud_event, session);
    if (rc != VB_OK) {
        session->state = VB_SESSION_IDLE;
        session_error(session, rc);
        return rc;
    }
    session->state = VB_SESSION_LISTEN;
    return VB_OK;
}

int vb_session_submit_text(vb_session_t *session, const char *text)
{
    vb_cloud_chat_request_t request;
    uint16_t json_len = 0u;
    size_t text_len;
    int rc;

    if (session == NULL || text == NULL) return VB_ERR_INVALID_ARG;
    if (session->state != VB_SESSION_LISTEN) return VB_ERR_STATE;
    text_len = bounded_strlen(text, VB_CLOUD_TEXT_MAX + 1u);
    if (text_len == 0u || text_len > VB_CLOUD_TEXT_MAX) return VB_ERR_INVALID_ARG;

    request.device_id = session->device_id;
    request.session_id = session->session_id;
    request.seq = take_sequence(session);
    request.text = text;
    session->pending_seq = request.seq;
    rc = vb_cloud_chat_build(&request, session->request_json,
                             (uint16_t)sizeof(session->request_json), &json_len);
    if (rc != VB_OK) {
        session_error(session, rc);
        return rc;
    }
    session->state = VB_SESSION_UPLINK;
    rc = session->cloud_ops->send(session->cloud_ctx, session->request_json,
                                  json_len);
    if (rc != VB_OK) {
        session->state = VB_SESSION_LISTEN;
        session_error(session, rc);
        return rc;
    }
    return VB_OK;
}

static void session_audio_done(void *ctx, int status,
                               const char *json, uint16_t json_len)
{
    vb_session_audio_token_t *token = (vb_session_audio_token_t *)ctx;
    vb_session_t *session;
    vb_cloud_voice_result_t result;
    int rc;

    if (token == NULL || token->active == 0u || token->session == NULL) return;
    session = token->session;
    token->active = 0u;
    if (token->cancelled != 0u || session->state != VB_SESSION_UPLINK ||
        session->pending_seq != token->seq) return;
    if (status != VB_OK) {
        session->state = VB_SESSION_LISTEN;
        session_error(session, status);
        return;
    }
    rc = vb_cloud_voice_parse_result(json, json_len, &result);
    if (rc != VB_OK || result.seq != session->pending_seq ||
        strcmp(result.session_id, session->session_id) != 0) {
        session->state = VB_SESSION_LISTEN;
        session_error(session, rc != VB_OK ? rc : VB_ERR_STATE);
        return;
    }
    session->state = VB_SESSION_SPEAK;
    if (session->on_answer != NULL) {
        session->on_answer(session->cb_ctx, result.answer,
                           (uint16_t)bounded_strlen(result.answer,
                                                    sizeof(result.answer)));
    }
}

int vb_session_submit_audio(vb_session_t *session,
                            const vb_cloud_audio_meta_t *meta,
                            const vb_cloud_audio_source_t *source)
{
    vb_cloud_audio_meta_t upload;
    vb_session_audio_token_t *token = NULL;
    uint32_t expected_duration;
    uint32_t max_payload;
    uint32_t i;
    int rc;

    if (session == NULL || meta == NULL || source == NULL || source->read == NULL)
        return VB_ERR_INVALID_ARG;
    if (session->state != VB_SESSION_LISTEN || session->cloud_ops == NULL ||
        session->cloud_ops->upload_audio == NULL) return VB_ERR_STATE;
    for (i = 0u; i < VB_SESSION_AUDIO_TOKENS; i++) {
        if (session->audio_tokens[i].active == 0u) {
            token = &session->audio_tokens[i];
            break;
        }
    }
    if (token == NULL) return VB_ERR_BUSY;
    if ((meta->sample_rate != 8000u && meta->sample_rate != 16000u) ||
        (meta->profile != VB_CLOUD_PROFILE_LOW_COST &&
         meta->profile != VB_CLOUD_PROFILE_STANDARD) ||
        (meta->sample_rate == 8000u && meta->profile != VB_CLOUD_PROFILE_LOW_COST) ||
        (meta->sample_rate == 16000u && meta->profile != VB_CLOUD_PROFILE_STANDARD) ||
        meta->channels != 1u || meta->sample_count == 0u ||
        meta->sample_count > meta->sample_rate * 8u) return VB_ERR_INVALID_ARG;
    expected_duration = (meta->sample_count * 1000u + meta->sample_rate - 1u) /
                        meta->sample_rate;
    max_payload = meta->sample_rate == 8000u ? 49152u : 81920u;
    if (meta->duration_ms != expected_duration ||
        meta->payload_bytes != (meta->sample_count + 1u) / 2u ||
        meta->payload_bytes > max_payload) return VB_ERR_INVALID_ARG;

    upload = *meta;
    upload.device_id = session->device_id;
    upload.session_id = session->session_id;
    upload.seq = take_sequence(session);
    token->session = session;
    token->seq = upload.seq;
    token->cancelled = 0u;
    token->active = 1u;
    session->pending_seq = upload.seq;
    session->state = VB_SESSION_UPLINK;
    rc = session->cloud_ops->upload_audio(session->cloud_ctx, &upload, source,
                                          session_audio_done, token);
    if (rc != VB_OK && session->state == VB_SESSION_UPLINK) {
        token->active = 0u;
        session->state = VB_SESSION_LISTEN;
        session->pending_seq = 0u;
        session_error(session, rc);
    }
    return rc;
}

int vb_session_cancel_audio(vb_session_t *session)
{
    int rc;

    if (session == NULL) return VB_ERR_INVALID_ARG;
    if (session->state != VB_SESSION_UPLINK || session->cloud_ops == NULL ||
        session->cloud_ops->cancel_audio == NULL) return VB_ERR_STATE;
    rc = session->cloud_ops->cancel_audio(session->cloud_ctx);
    if (rc == VB_OK) {
        uint32_t i;
        for (i = 0u; i < VB_SESSION_AUDIO_TOKENS; i++) {
            if (session->audio_tokens[i].active != 0u &&
                session->audio_tokens[i].seq == session->pending_seq) {
                session->audio_tokens[i].cancelled = 1u;
                break;
            }
        }
        session->state = VB_SESSION_LISTEN;
        session->pending_seq = 0u;
    }
    return rc;
}

int vb_session_speak_done(vb_session_t *session)
{
    if (session == NULL) return VB_ERR_INVALID_ARG;
    if (session->state != VB_SESSION_SPEAK) return VB_ERR_STATE;
    session->state = VB_SESSION_LISTEN;
    return VB_OK;
}

int vb_session_stop(vb_session_t *session)
{
    if (session == NULL) return VB_ERR_INVALID_ARG;
    if (session->state == VB_SESSION_IDLE) return VB_OK;
    if (session->cloud_ops != NULL && session->cloud_ops->disconnect != NULL) {
        session->cloud_ops->disconnect(session->cloud_ctx);
    }
    session->state = VB_SESSION_IDLE;
    return VB_OK;
}

vb_session_state_t vb_session_state(const vb_session_t *session)
{
    return session != NULL ? session->state : VB_SESSION_IDLE;
}
