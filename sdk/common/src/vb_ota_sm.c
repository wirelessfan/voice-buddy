/* vb_ota_sm.c — OTA 升级流程状态机实现（平台无关，只依赖 vb_ota_ops + vb_osal）
 *
 * 定时器约定：vb_osal 的 timer 只有「创建时固定周期」，因此本模块创建一个
 * VB_OTA_SM_TICK_MS 周期定时器，用 confirm_deadline_ms 表达确认超时；
 * 仅在 PENDING_CONFIRM 期间运行，confirm/rollback/超时处理后立即停止。
 */
#include "vb_ota_sm.h"
#include "vb_log.h"
#include <string.h>

#define VB_OTA_SM_TAG "ota_sm"

static void sm_emit(vb_ota_sm_t *sm, vb_event_t ev, int status, uint8_t confirm_required)
{
    vb_ota_event_info_t info;

    if (sm->on_event == NULL) {
        return;
    }
    memset(&info, 0, sizeof(info));
    info.status = status;
    info.confirm_required = confirm_required;
    sm->on_event(sm->cb_ctx, ev, &info);
}

static void sm_emit_failed(vb_ota_sm_t *sm, int status)
{
    if (status == VB_OK) {
        status = VB_ERR_OTA_BASE; /* 防御：FAILED 不得携带 0 状态 */
    }
    sm_emit(sm, VB_EVENT_OTA_FAILED, status, 0u);
}

static void sm_disarm_timer(vb_ota_sm_t *sm)
{
    if (sm->timer_running && sm->timer_id >= 0) {
        sm->osal->timer_stop(sm->osal_ctx, sm->timer_id);
        sm->timer_running = false;
    }
}

static void sm_arm_confirm_timer(vb_ota_sm_t *sm)
{
    int rc;

    sm->confirm_deadline_ms = sm->osal->millis(sm->osal_ctx) + sm->confirm_timeout_ms;
    if (sm->timer_running || sm->timer_id < 0) {
        return;
    }
    rc = sm->osal->timer_start(sm->osal_ctx, sm->timer_id);
    if (rc == VB_OK) {
        sm->timer_running = true;
    } else {
        VB_LOG(VB_LOG_ERROR, VB_OTA_SM_TAG, "timer_start failed: %d", rc);
    }
}

static void sm_on_confirm_timeout(vb_ota_sm_t *sm)
{
    int rc;

    sm->stats.confirm_timeouts++;
    VB_LOG(VB_LOG_WARN, VB_OTA_SM_TAG, "confirm timeout: state=PENDING_CONFIRM");

    if (!sm->rollback_supported || sm->ops->rollback == NULL) {
        VB_LOG(VB_LOG_ERROR, VB_OTA_SM_TAG, "pending confirm but rollback unsupported");
        sm_emit_failed(sm, VB_ERR_NOT_SUPPORTED);
        return;
    }

    rc = sm->ops->rollback(sm->ops_ctx);
    if (rc == VB_OK) {
        sm->stats.rollbacks++;
        sm->confirm_required = false;
        sm->info.state = VB_OTA_IDLE;
        sm->state = VB_OTA_SM_IDLE;
        sm_emit_failed(sm, VB_ERR_TIMEOUT);
    } else {
        sm->stats.rollback_failures++;
        VB_LOG(VB_LOG_ERROR, VB_OTA_SM_TAG, "auto rollback failed: %d", rc);
        sm_emit_failed(sm, rc);
    }
}

static void sm_tick_cb(void *arg)
{
    vb_ota_sm_t *sm = (vb_ota_sm_t *)arg;
    uint32_t now;

    if (sm == NULL || sm->osal == NULL || !sm->timer_running) {
        return;
    }
    if (sm->state != VB_OTA_SM_PENDING_CONFIRM) {
        sm_disarm_timer(sm);
        return;
    }
    now = sm->osal->millis(sm->osal_ctx);
    if ((int32_t)(now - sm->confirm_deadline_ms) < 0) {
        return;
    }
    sm_disarm_timer(sm);
    sm_on_confirm_timeout(sm);
}

int vb_ota_sm_init(vb_ota_sm_t *sm, const vb_ota_sm_cfg_t *cfg)
{
    vb_ota_info_t info;
    int rc;

    if (sm == NULL || cfg == NULL || cfg->ops == NULL || cfg->osal == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (cfg->ops->begin == NULL || cfg->ops->write == NULL || cfg->ops->verify_and_switch == NULL ||
        cfg->ops->confirm == NULL || cfg->ops->abort == NULL || cfg->ops->get_info == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (cfg->osal->timer_create == NULL || cfg->osal->timer_start == NULL ||
        cfg->osal->timer_stop == NULL || cfg->osal->timer_delete == NULL || cfg->osal->millis == NULL) {
        return VB_ERR_INVALID_ARG;
    }

    memset(sm, 0, sizeof(*sm));
    sm->ops = cfg->ops;
    sm->ops_ctx = cfg->ops_ctx;
    sm->osal = cfg->osal;
    sm->osal_ctx = cfg->osal_ctx;
    sm->on_event = cfg->on_event;
    sm->cb_ctx = cfg->cb_ctx;
    sm->confirm_timeout_ms = (cfg->confirm_timeout_ms != 0u) ? cfg->confirm_timeout_ms
                                                             : VB_OTA_SM_DEFAULT_CONFIRM_TIMEOUT_MS;
    sm->timer_id = -1;
    sm->state = VB_OTA_SM_IDLE;

    memset(&info, 0, sizeof(info));
    rc = sm->ops->get_info(sm->ops_ctx, &info);
    if (rc != VB_OK) {
        VB_LOG(VB_LOG_ERROR, VB_OTA_SM_TAG, "get_info failed: %d", rc);
        memset(sm, 0, sizeof(*sm));
        sm->timer_id = -1;
        return rc;
    }
    sm->info = info;
    sm->rollback_supported = (info.rollback_supported && cfg->ops->rollback != NULL);

    sm->timer_id = sm->osal->timer_create(sm->osal_ctx, VB_OTA_SM_TICK_MS, sm_tick_cb, sm);
    if (sm->timer_id < 0) {
        rc = sm->timer_id;
        memset(sm, 0, sizeof(*sm));
        sm->timer_id = -1;
        return rc;
    }

    if (info.state == VB_OTA_PENDING_CONFIRM) {
        sm->state = VB_OTA_SM_PENDING_CONFIRM;
        sm->confirm_required = true;
        sm_arm_confirm_timer(sm);
    }
    return VB_OK;
}

int vb_ota_sm_begin(vb_ota_sm_t *sm, uint32_t image_size)
{
    int rc;

    if (sm == NULL || sm->ops == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (image_size == 0u) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->state == VB_OTA_SM_DOWNLOADING || sm->state == VB_OTA_SM_VERIFYING) {
        return VB_ERR_BUSY;
    }
    if (sm->state != VB_OTA_SM_IDLE) {
        return VB_ERR_STATE;
    }

    sm->stats.begin_calls++;
    sm->expected_size = image_size;
    sm->bytes_written = 0u;
    sm->confirm_required = false;
    sm->state = VB_OTA_SM_DOWNLOADING;
    rc = sm->ops->begin(sm->ops_ctx, image_size);
    if (rc != VB_OK) {
        sm->stats.begin_failures++;
        VB_LOG(VB_LOG_WARN, VB_OTA_SM_TAG, "begin(%u) failed: %d", (unsigned)image_size, rc);
        sm->expected_size = 0u;
        sm->state = VB_OTA_SM_IDLE;
        sm_emit_failed(sm, rc);
        return rc;
    }
    return VB_OK;
}

int vb_ota_sm_write(vb_ota_sm_t *sm, const uint8_t *chunk, uint16_t len)
{
    int rc;

    if (sm == NULL || sm->ops == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->state != VB_OTA_SM_DOWNLOADING) {
        return VB_ERR_STATE;
    }
    if (chunk == NULL || len == 0u) {
        return VB_ERR_INVALID_ARG;
    }
    if ((uint32_t)len > sm->expected_size - sm->bytes_written) {
        return VB_ERR_INVALID_ARG;
    }

    sm->stats.write_calls++;
    rc = sm->ops->write(sm->ops_ctx, chunk, len);
    if (rc != VB_OK) {
        int arc;

        sm->stats.write_failures++;
        VB_LOG(VB_LOG_WARN, VB_OTA_SM_TAG, "write failed at %u/%u: %d",
               (unsigned)sm->bytes_written, (unsigned)sm->expected_size, rc);
        arc = sm->ops->abort(sm->ops_ctx);
        if (arc == VB_OK) {
            sm->stats.aborts++;
        } else {
            VB_LOG(VB_LOG_WARN, VB_OTA_SM_TAG, "abort after write failure failed: %d", arc);
        }
        sm->expected_size = 0u;
        sm->bytes_written = 0u;
        sm->state = VB_OTA_SM_IDLE;
        sm_emit_failed(sm, rc);
        return rc;
    }
    sm->bytes_written += (uint32_t)len;
    sm->stats.bytes_written_total += (uint32_t)len;
    return VB_OK;
}

int vb_ota_sm_finish(vb_ota_sm_t *sm)
{
    vb_ota_info_t info;
    int rc;

    if (sm == NULL || sm->ops == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->state != VB_OTA_SM_DOWNLOADING) {
        return VB_ERR_STATE;
    }
    if (sm->bytes_written != sm->expected_size) {
        return VB_ERR_STATE;
    }

    sm->stats.finish_calls++;
    sm->state = VB_OTA_SM_VERIFYING;
    rc = sm->ops->verify_and_switch(sm->ops_ctx);
    if (rc != VB_OK) {
        int arc;

        sm->stats.verify_failures++;
        VB_LOG(VB_LOG_WARN, VB_OTA_SM_TAG, "verify_and_switch failed: %d", rc);
        arc = sm->ops->abort(sm->ops_ctx);
        if (arc == VB_OK) {
            sm->stats.aborts++;
        } else {
            VB_LOG(VB_LOG_WARN, VB_OTA_SM_TAG, "abort after verify failure failed: %d", arc);
        }
        sm->expected_size = 0u;
        sm->bytes_written = 0u;
        sm->state = VB_OTA_SM_IDLE;
        sm_emit_failed(sm, rc);
        return rc;
    }

    sm->stats.installed++;
    memset(&info, 0, sizeof(info));
    rc = sm->ops->get_info(sm->ops_ctx, &info);
    if (rc == VB_OK) {
        sm->info = info;
        sm->rollback_supported = (info.rollback_supported && sm->ops->rollback != NULL);
        sm->confirm_required = (info.state == VB_OTA_PENDING_CONFIRM);
    } else {
        VB_LOG(VB_LOG_WARN, VB_OTA_SM_TAG, "get_info after switch failed: %d", rc);
        sm->confirm_required = false;
    }
    sm->state = VB_OTA_SM_ARMED;
    sm_emit(sm, VB_EVENT_OTA_DONE, VB_OK, sm->confirm_required ? 1u : 0u);
    return VB_OK;
}

int vb_ota_sm_confirm(vb_ota_sm_t *sm)
{
    int rc;

    if (sm == NULL || sm->ops == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->state != VB_OTA_SM_PENDING_CONFIRM) {
        return VB_ERR_STATE;
    }
    rc = sm->ops->confirm(sm->ops_ctx);
    if (rc != VB_OK) {
        sm->stats.confirm_failures++;
        VB_LOG(VB_LOG_WARN, VB_OTA_SM_TAG, "confirm failed: %d", rc);
        return rc;
    }
    sm_disarm_timer(sm);
    sm->stats.confirmed++;
    sm->confirm_required = false;
    sm->info.state = VB_OTA_IDLE;
    sm->state = VB_OTA_SM_IDLE;
    return VB_OK;
}

int vb_ota_sm_rollback(vb_ota_sm_t *sm)
{
    int rc;

    if (sm == NULL || sm->ops == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->state != VB_OTA_SM_PENDING_CONFIRM && sm->state != VB_OTA_SM_ARMED) {
        return VB_ERR_STATE;
    }
    if (!sm->rollback_supported || sm->ops->rollback == NULL) {
        return VB_ERR_NOT_SUPPORTED;
    }
    rc = sm->ops->rollback(sm->ops_ctx);
    if (rc != VB_OK) {
        sm->stats.rollback_failures++;
        VB_LOG(VB_LOG_WARN, VB_OTA_SM_TAG, "rollback failed: %d", rc);
        return rc;
    }
    sm_disarm_timer(sm);
    sm->stats.rollbacks++;
    sm->confirm_required = false;
    sm->info.state = VB_OTA_IDLE;
    sm->state = VB_OTA_SM_IDLE;
    return VB_OK;
}

int vb_ota_sm_abort(vb_ota_sm_t *sm)
{
    int rc;

    if (sm == NULL || sm->ops == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->state != VB_OTA_SM_DOWNLOADING) {
        return VB_ERR_STATE;
    }
    rc = sm->ops->abort(sm->ops_ctx);
    if (rc != VB_OK) {
        VB_LOG(VB_LOG_WARN, VB_OTA_SM_TAG, "abort failed: %d", rc);
        return rc;
    }
    sm->stats.aborts++;
    sm->expected_size = 0u;
    sm->bytes_written = 0u;
    sm->confirm_required = false;
    sm->state = VB_OTA_SM_IDLE;
    return VB_OK;
}

vb_ota_sm_state_t vb_ota_sm_state(const vb_ota_sm_t *sm)
{
    return (sm == NULL) ? VB_OTA_SM_IDLE : sm->state;
}
