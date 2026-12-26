/* test_m1.c — host-buddy M1 端到端：虚拟时钟 → play_ref(tee) → 房间回声 → mic 帧
 *              → vb_ringbuf 帧队列 → AEC mock → out，附零积压/时延/ERLE 断言与 WAV 产物。 */
#include "host_buddy.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define RUN_FRAMES 300u     /* 3 s @ 10 ms/帧 */
#define WARMUP_FRAMES 100u  /* 前 1 s 用于 NLMS 收敛，不计入 ERLE */
#define FRAME_BYTES (VB_HOST_FRAME_SAMPLES * sizeof(int16_t))
#define RB_CAP (FRAME_BYTES * 2u)
#define TS_FIFO_CAP 16u

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            return 1;                                                            \
        }                                                                        \
    } while (0)

typedef struct harness {
    vb_host_ctx_t *h;
    vb_host_room_t room;
    vb_ringbuf_t mic_rb;
    vb_ringbuf_t ref_rb;
    uint8_t mic_store[RB_CAP];
    uint8_t ref_store[RB_CAP];
    uint32_t ts_fifo[TS_FIFO_CAP];
    uint32_t ts_head;
    uint32_t ts_tail;
    int16_t out_pcm[RUN_FRAMES * VB_HOST_FRAME_SAMPLES];
    int16_t mic_pcm[RUN_FRAMES * VB_HOST_FRAME_SAMPLES];
    int16_t last_ref[VB_HOST_FRAME_SAMPLES];
    uint32_t frames_in;
    uint32_t frames_out;
    uint32_t drops;
    uint32_t rng;
    uint32_t aec_events;
} harness_t;

static harness_t g_t;

static void frame_fill(vb_audio_frame_t *f, void *data, uint32_t ts)
{
    memset(f, 0, sizeof(*f));
    f->timestamp_ms = ts;
    f->sample_rate = VB_HOST_SAMPLE_RATE;
    f->channels = 1u;
    f->bits = 16u;
    f->samples = VB_HOST_FRAME_SAMPLES;
    f->data = data;
}

/* 消费环形缓冲中的 (mic, ref) 帧对并送入 AEC mock；所有帧都有配对时才前进 */
static void harness_drain(harness_t *t)
{
    int16_t mic_buf[VB_HOST_FRAME_SAMPLES];
    int16_t ref_buf[VB_HOST_FRAME_SAMPLES];
    int16_t out_buf[VB_HOST_FRAME_SAMPLES];
    const vb_platform_ops_t *ops = vb_platform_ops();

    while (vb_ringbuf_used(&t->mic_rb) >= FRAME_BYTES &&
           vb_ringbuf_used(&t->ref_rb) >= FRAME_BYTES) {
        vb_audio_frame_t mf;
        vb_audio_frame_t rf;
        vb_audio_frame_t of;
        uint32_t ts = t->ts_fifo[t->ts_tail % TS_FIFO_CAP];

        t->ts_tail++;
        if (vb_ringbuf_read(&t->mic_rb, mic_buf, FRAME_BYTES) != FRAME_BYTES ||
            vb_ringbuf_read(&t->ref_rb, ref_buf, FRAME_BYTES) != FRAME_BYTES) {
            t->drops++;
            return;
        }
        frame_fill(&mf, mic_buf, ts);
        frame_fill(&rf, ref_buf, ts);
        frame_fill(&of, out_buf, 0u);
        if (ops->aec->process(t->h, &mf, &rf, &of) != VB_OK) {
            t->drops++;
            return;
        }
        /* out 帧元数据须与 mic 同帧（时间戳/采样率/长度），即可断言的 0 帧算法时延 */
        if (of.timestamp_ms != mf.timestamp_ms || of.samples != mf.samples ||
            of.sample_rate != mf.sample_rate) {
            t->drops++;
            return;
        }
        memcpy(&t->out_pcm[t->frames_out * VB_HOST_FRAME_SAMPLES], out_buf, FRAME_BYTES);
        memcpy(&t->mic_pcm[t->frames_out * VB_HOST_FRAME_SAMPLES], mic_buf, FRAME_BYTES);
        t->frames_out++;
    }
}

/* 模拟 DMA 采集完成回调：入队 mic 帧与同一时刻锁存的参考帧，再触发消费 */
static void on_audio_frame(void *ctx, const vb_audio_frame_t *frame)
{
    harness_t *t = (harness_t *)ctx;
    uint32_t bytes = (uint32_t)frame->samples * sizeof(int16_t);

    if (frame->samples != VB_HOST_FRAME_SAMPLES || frame->bits != 16u || frame->channels != 1u) {
        t->drops++;
        return;
    }
    if (vb_ringbuf_write(&t->mic_rb, frame->data, bytes) != bytes) {
        t->drops++;
        return;
    }
    if (vb_ringbuf_write(&t->ref_rb, t->h->audio.played, bytes) != bytes) {
        t->drops++;
        return;
    }
    t->ts_fifo[t->ts_head % TS_FIFO_CAP] = frame->timestamp_ms;
    t->ts_head++;
    t->frames_in++;
    harness_drain(t);
}

static void on_aec_event(void *ctx, vb_event_t ev, const void *data)
{
    harness_t *t = (harness_t *)ctx;
    (void)ev;
    (void)data;
    t->aec_events++;
}

static void gen_ref(harness_t *t, int16_t *ref, uint16_t n)
{
    uint16_t i;
    for (i = 0u; i < n; i++) {
        uint32_t v;
        t->rng = t->rng * 1664525u + 1013904223u;
        v = (t->rng >> 16) & 0xFFFFu;
        ref[i] = (int16_t)((int32_t)v - 32768); /* 白噪声参考，幅度约 ±4096 量级 */
    }
}

/* 每 10 ms 定时器回调：播放参考 → 声学回声合成 → 麦克风帧入链 */
static void tick_cb(void *arg)
{
    harness_t *t = (harness_t *)arg;
    vb_host_ctx_t *h = t->h;
    int16_t ref[VB_HOST_FRAME_SAMPLES];
    int16_t mic[VB_HOST_FRAME_SAMPLES];
    const vb_platform_ops_t *ops = vb_platform_ops();

    gen_ref(t, ref, VB_HOST_FRAME_SAMPLES);
    memcpy(t->last_ref, ref, sizeof(ref));
    if (ops->audio->play_ref(h, ref, VB_HOST_FRAME_SAMPLES) != VB_OK) {
        t->drops++;
        return;
    }
    /* 近端为 0（无人说话），mic 只含房间回声，便于测 ERLE */
    vb_host_room_process(&t->room, ref, NULL, mic, VB_HOST_FRAME_SAMPLES);
    if (vb_host_audio_emit(h, mic, VB_HOST_FRAME_SAMPLES) != VB_OK) {
        t->drops++;
    }
}

int main(void)
{
    static vb_host_ctx_t h;
    harness_t *t = &g_t;
    const vb_platform_ops_t *ops;
    vb_audio_cfg_t cfg;
    vb_host_room_t room;
    vb_audio_frame_t mf;
    vb_audio_frame_t rf;
    vb_audio_frame_t of;
    int16_t a[VB_HOST_FRAME_SAMPLES];
    int16_t b[VB_HOST_FRAME_SAMPLES];
    int16_t o[VB_HOST_FRAME_SAMPLES];
    int timer_id;
    uint32_t i;
    double erle;

    memset(t, 0, sizeof(*t));
    memset(&h, 0, sizeof(h));
    vb_host_ctx_init(&h);
    t->h = &h;
    t->rng = 0x12345678u;
    vb_host_room_init(&room);
    t->room = room;

    /* 1) 平台注册与能力位 */
    ops = vb_host_platform_ops();
    CHECK(ops != NULL);
    CHECK(ops->osal != NULL && ops->audio != NULL && ops->aec != NULL);
    CHECK(ops->wifi != NULL && ops->net == NULL && ops->pm != NULL && ops->ota != NULL);
    CHECK(vb_platform_register(ops, &h) == VB_OK);
    CHECK(vb_platform_has() ==
          (VB_CAP_OSAL | VB_CAP_WIFI | VB_CAP_PM | VB_CAP_OTA | VB_CAP_AUDIO | VB_CAP_AEC));
    CHECK(vb_platform_register(ops, &h) == VB_ERR_PLATFORM_ALREADY_REGISTERED);
    CHECK(vb_platform_ctx() == &h);

    /* 2) 环形缓冲与 AEC/音频初始化 */
    CHECK(vb_ringbuf_init(&t->mic_rb, t->mic_store, RB_CAP) == VB_OK);
    CHECK(vb_ringbuf_init(&t->ref_rb, t->ref_store, RB_CAP) == VB_OK);
    CHECK(ops->aec->init(&h, VB_HOST_SAMPLE_RATE, VB_HOST_FRAME_SAMPLES, on_aec_event, t) == VB_OK);

    memset(&cfg, 0, sizeof(cfg));
    cfg.route = VB_AUDIO_ROUTE_LOOPBACK;
    cfg.sample_rate = VB_HOST_SAMPLE_RATE;
    cfg.channels = 1u;
    cfg.bits = 16u;
    cfg.frame_samples = VB_HOST_FRAME_SAMPLES;
    CHECK(ops->audio->init(&h, &cfg, on_audio_frame, t) == VB_OK);

    /* 3) 未 start 时 emit 必须报状态错误；参数/帧契约负例 */
    memset(a, 0, sizeof(a));
    CHECK(vb_host_audio_emit(&h, a, VB_HOST_FRAME_SAMPLES) == VB_ERR_STATE);
    CHECK(ops->audio->start(&h) == VB_OK);

    frame_fill(&mf, a, 10u);
    frame_fill(&rf, b, 10u);
    frame_fill(&of, o, 0u);
    CHECK(ops->aec->process(&h, &mf, &rf, &of) == VB_OK); /* 全零帧合法 */
    mf.samples = 80u;
    CHECK(ops->aec->process(&h, &mf, &rf, &of) == VB_ERR_INVALID_ARG); /* 长度不一致拒绝 */
    mf.samples = VB_HOST_FRAME_SAMPLES;
    of.data = NULL;
    CHECK(ops->aec->process(&h, &mf, &rf, &of) == VB_ERR_INVALID_ARG);
    of.data = o;
    CHECK(ops->aec->set_param(&h, VB_AEC_PARAM_REF_DELAY, 1) == VB_ERR_NOT_SUPPORTED);
    CHECK(ops->aec->set_param(&h, VB_AEC_PARAM_REF_DELAY, 0) == VB_OK);
    CHECK(ops->aec->set_param(&h, VB_AEC_PARAM_EC_DEPTH, 5) == VB_OK);
    CHECK(ops->aec->set_param(&h, VB_AEC_PARAM_EC_DEPTH, 11) == VB_ERR_INVALID_ARG);
    /* 负例触发的全零帧已让滤波状态归零且不影响能量统计，重置指标后再开始正式测 ERLE */
    vb_host_aec_reset_metrics(&h);
    h.aec.frames = 0u;

    /* 4) 10 ms 周期定时器驱动虚拟时钟 */
    timer_id = ops->osal->timer_create(&h, VB_HOST_FRAME_MS, tick_cb, t);
    CHECK(timer_id >= 0);
    CHECK(ops->osal->timer_start(&h, timer_id) == VB_OK);

    for (i = 1u; i <= RUN_FRAMES; i++) {
        vb_host_osal_advance(&h, VB_HOST_FRAME_MS);
        CHECK(ops->osal->millis(&h) == i * VB_HOST_FRAME_MS);
        CHECK(h.audio.frames_emitted == i);
        CHECK(h.audio.play_calls == i);
        CHECK(t->frames_in == i);
        /* 零积压：每 10 ms 内采集-入队-AEC-出队全部完成，端到端算法时延 = 0 帧 */
        CHECK(t->frames_out == i);
        CHECK(t->drops == 0u);
        if (i == WARMUP_FRAMES) {
            vb_host_aec_reset_metrics(&h);
        }
    }

    /* 5) 收尾契约断言 */
    CHECK(ops->osal->millis(&h) == RUN_FRAMES * VB_HOST_FRAME_MS);
    CHECK(vb_ringbuf_used(&t->mic_rb) == 0u && vb_ringbuf_used(&t->ref_rb) == 0u);
    CHECK(h.audio.played_samples == VB_HOST_FRAME_SAMPLES);
    CHECK(memcmp(h.audio.played, t->last_ref, FRAME_BYTES) == 0); /* ref == 送 DAC 的最终 PCM */
    CHECK(h.aec.frames == RUN_FRAMES); /* 负例全零帧后已清零计数，正式只跑了 RUN_FRAMES 帧 */
    CHECK(t->aec_events == 0u);             /* mock 无 VAD/KWS 算法，不应伪造事件 */

    erle = vb_host_aec_erle_db(&h);
    printf("AEC mock: ERLE = %.2f dB (warmup %u frames, measured %u frames, mic frames %u)\n",
           erle, (unsigned)WARMUP_FRAMES, (unsigned)(RUN_FRAMES - WARMUP_FRAMES),
           (unsigned)t->frames_out);
    if (erle < 15.0) {
        fprintf(stderr, "FAIL ERLE %.2f dB < 15.0 dB\n", erle);
        return 1;
    }

    /* 6) 产物 WAV（build/ 目录由 Makefile 创建，不入库） */
    CHECK(vb_host_wav_write("build/m1_mic.wav", t->mic_pcm,
                            RUN_FRAMES * VB_HOST_FRAME_SAMPLES, VB_HOST_SAMPLE_RATE) == VB_OK);
    CHECK(vb_host_wav_write("build/m1_out.wav", t->out_pcm,
                            RUN_FRAMES * VB_HOST_FRAME_SAMPLES, VB_HOST_SAMPLE_RATE) == VB_OK);

    /* 7) stop 后不可再 emit */
    ops->audio->stop(&h);
    CHECK(vb_host_audio_emit(&h, a, VB_HOST_FRAME_SAMPLES) == VB_ERR_STATE);

    printf("PASS: host-buddy M1 (%u frames, %u samples, drops %u, wav out/mic in build/)\n",
           (unsigned)t->frames_out, (unsigned)(t->frames_out * VB_HOST_FRAME_SAMPLES),
           (unsigned)t->drops);
    return 0;
}
