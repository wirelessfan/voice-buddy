/* aec_mock.c — host 侧 AEC mock：房间回声模型 + NLMS 自适应滤波 + ERLE 指标
 *
 * 用途：在无硬件阶段验证 sdk/common 的 vb_aec 契约（mic/ref 同帧、out 可与 mic 同址、
 * 参数语义）与 16 kHz/10 ms 帧通路的零积压。算法本身是 demo 级 NLMS，不代表真实产品 ERLE。 */
#include "host_buddy.h"
#include <math.h>
#include <string.h>

#define VB_HOST_NLMS_MU 0.25
#define VB_HOST_NLMS_EPS 1e-6

/* ── 房间回声模型（模拟声学耦合，mic = near + conv(ref, h)） ───────────────── */

void vb_host_room_init(vb_host_room_t *r)
{
    if (r == NULL) {
        return;
    }
    memset(r, 0, sizeof(*r));
    r->h[12] = 0.50f; /* 直达声 + 早期反射，总延迟 12 采样（0.75 ms @ 16 kHz） */
    r->h[13] = 0.32f;
    r->h[21] = 0.14f;
    r->h[29] = 0.07f;
}

void vb_host_room_process(vb_host_room_t *r, const int16_t *ref, const int16_t *near,
                          int16_t *mic_out, uint32_t samples)
{
    uint32_t n, k;

    if (r == NULL || ref == NULL || mic_out == NULL || samples == 0u) {
        return;
    }
    for (n = 0u; n < samples; n++) {
        double acc = (near == NULL) ? 0.0 : (double)near[n];
        r->hist[r->pos] = (float)((double)ref[n] / 32768.0);
        for (k = 0u; k < VB_HOST_ROOM_TAPS; k++) {
            uint32_t idx = (r->pos + VB_HOST_ROOM_TAPS - k) % VB_HOST_ROOM_TAPS;
            acc += (double)r->h[k] * (double)r->hist[idx] * 32768.0;
        }
        r->pos = (r->pos + 1u) % VB_HOST_ROOM_TAPS;
        if (acc > 32767.0) {
            acc = 32767.0;
        } else if (acc < -32768.0) {
            acc = -32768.0;
        }
        mic_out[n] = (int16_t)(acc >= 0.0 ? acc + 0.5 : acc - 0.5);
    }
}

/* ── AEC mock：NLMS ──────────────────────────────────────────────────────── */

static int host_aec_init(void *ctx, uint16_t sample_rate, uint16_t frame_samples,
                         void (*on_event)(void *ctx, vb_event_t ev, const void *data), void *event_ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (sample_rate != VB_HOST_SAMPLE_RATE || frame_samples != VB_HOST_FRAME_SAMPLES) {
        return VB_ERR_NOT_SUPPORTED; /* M1 仅 16 kHz / 160 点 */
    }

    memset(&h->aec, 0, sizeof(h->aec));
    h->aec.initialized = true;
    h->aec.enabled = true;
    h->aec.sample_rate = sample_rate;
    h->aec.frame_samples = frame_samples;
    h->aec.taps = (uint16_t)VB_HOST_AEC_TAPS;
    h->aec.on_event = on_event;
    h->aec.event_ctx = event_ctx;
    return VB_OK;
}

static int host_aec_process(void *ctx, const vb_audio_frame_t *mic,
                            const vb_audio_frame_t *ref, vb_audio_frame_t *out)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;
    const int16_t *m;
    const int16_t *r;
    int16_t *o;
    uint32_t k;
    uint16_t n;

    if (h == NULL || mic == NULL || ref == NULL || out == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (!h->aec.initialized) {
        return VB_ERR_NOT_READY;
    }
    if (mic->data == NULL || ref->data == NULL || out->data == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (mic->samples == 0u || mic->samples != ref->samples) {
        return VB_ERR_INVALID_ARG;
    }
    if (mic->channels != 1u || ref->channels != 1u || mic->bits != 16u || ref->bits != 16u) {
        return VB_ERR_NOT_SUPPORTED;
    }
    n = mic->samples;
    m = (const int16_t *)mic->data;
    r = (const int16_t *)ref->data;
    o = (int16_t *)out->data; /* 允许 out == mic（同址） */

    for (k = 0u; k < n; k++) {
        double x = (double)r[k] / 32768.0;
        double micv = (double)m[k];
        double y = 0.0;
        double nrm = 0.0;
        double e;
        double ov;
        uint32_t i;
        uint32_t idx;

        h->aec.xbuf[h->aec.xpos] = (float)x;
        for (i = 0u; i < h->aec.taps; i++) {
            idx = (h->aec.xpos + VB_HOST_AEC_TAPS - i) % VB_HOST_AEC_TAPS;
            y += (double)h->aec.w[i] * (double)h->aec.xbuf[idx];
            nrm += (double)h->aec.xbuf[idx] * (double)h->aec.xbuf[idx];
        }

        /* 参考已归一化到 [−1,1)，滤波输出乘回 32768 得到与 mic 同量纲的回声估计 */
        e = micv - 32768.0 * y;
        h->aec.mic_energy += micv * micv;
        h->aec.out_energy += e * e;

        ov = e;
        if (ov > 32767.0) {
            ov = 32767.0;
        } else if (ov < -32768.0) {
            ov = -32768.0;
        }
        o[k] = (int16_t)(ov >= 0.0 ? ov + 0.5 : ov - 0.5);

        if (h->aec.enabled) {
            double g = VB_HOST_NLMS_MU * (e / 32768.0) / (VB_HOST_NLMS_EPS + nrm);
            for (i = 0u; i < h->aec.taps; i++) {
                idx = (h->aec.xpos + VB_HOST_AEC_TAPS - i) % VB_HOST_AEC_TAPS;
                h->aec.w[i] += (float)(g * (double)h->aec.xbuf[idx]);
            }
        }
        h->aec.xpos = (h->aec.xpos + 1u) % VB_HOST_AEC_TAPS;
    }
    h->aec.frames++;

    /* 输出帧元数据取自 mic；时间戳保持同帧对齐（零算法时延） */
    out->timestamp_ms = mic->timestamp_ms;
    out->sample_rate = mic->sample_rate;
    out->channels = 1u;
    out->bits = 16u;
    out->samples = n;
    return VB_OK;
}

static int host_aec_set_param(void *ctx, vb_aec_param_t param, int value)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (!h->aec.initialized) {
        return VB_ERR_NOT_READY;
    }
    switch (param) {
    case VB_AEC_PARAM_ENABLE:
        h->aec.enabled = (value != 0);
        return VB_OK;
    case VB_AEC_PARAM_EC_DEPTH:
        return (value >= 0 && value <= 10) ? VB_OK : VB_ERR_INVALID_ARG;
    case VB_AEC_PARAM_NS_LEVEL:
        return (value >= 0 && value <= 10) ? VB_OK : VB_ERR_INVALID_ARG;
    case VB_AEC_PARAM_REF_DELAY:
        /* mock 为数字旁路：ref 与 mic 同帧对齐，参考延迟恒为 0；非 0 视为不支持 */
        return (value == 0) ? VB_OK : VB_ERR_NOT_SUPPORTED;
    default:
        return VB_ERR_INVALID_ARG;
    }
}

static void host_aec_deinit(void *ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;
    if (h != NULL) {
        memset(&h->aec, 0, sizeof(h->aec));
    }
}

const vb_aec_ops_t vb_host_aec_ops = {
    .init = host_aec_init,
    .process = host_aec_process,
    .set_param = host_aec_set_param,
    .deinit = host_aec_deinit
};

void vb_host_aec_reset_metrics(vb_host_ctx_t *h)
{
    if (h == NULL) {
        return;
    }
    h->aec.mic_energy = 0.0;
    h->aec.out_energy = 0.0;
}

double vb_host_aec_erle_db(const vb_host_ctx_t *h)
{
    if (h == NULL || h->aec.mic_energy <= 0.0) {
        return 0.0;
    }
    return 10.0 * log10((h->aec.mic_energy + 1.0) / (h->aec.out_energy + 1.0));
}
