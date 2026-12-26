/* host_buddy.h — host/CI 参考平台（M1）：mock OSAL / 音频 / AEC 的上下文与内部接口
 *
 * 只被 products/host-buddy 内部使用，不进入 sdk/；mock 只实现 sdk/common 的 ops 契约。
 * 线程模型：单线程、虚拟时钟；任务/mutex/sem/queue 在 M1 返回 VB_ERR_NOT_SUPPORTED，
 * 由 tests 通过定时器回调与显式推进时钟驱动（见 vb_host_osal_advance）。 */
#ifndef HOST_BUDDY_H
#define HOST_BUDDY_H

#include "vb_platform.h"
#include "vb_ringbuf.h"
#include "host_defaults.h"

#define VB_HOST_MAX_TIMERS 8

typedef struct vb_host_timer {
    bool used;
    bool running;
    uint32_t period_ms;
    uint32_t next_due_ms;
    void (*cb)(void *arg);
    void *arg;
} vb_host_timer_t;

typedef struct vb_host_osal {
    uint32_t now_ms;
    vb_host_timer_t timers[VB_HOST_MAX_TIMERS];
} vb_host_osal_t;

typedef struct vb_host_audio {
    bool initialized;
    bool started;
    vb_audio_cfg_t cfg;
    void (*on_frame)(void *ctx, const vb_audio_frame_t *frame);
    void *frame_ctx;
    int16_t played[VB_HOST_FRAME_SAMPLES]; /* 最近一次 play_ref 的样本 = 送 DAC 的最终 PCM */
    uint16_t played_samples;
    uint32_t play_calls;
    uint32_t play_dropped;
    uint32_t frames_emitted;
} vb_host_audio_t;

typedef struct vb_host_aec {
    bool initialized;
    bool enabled;
    uint16_t sample_rate;
    uint16_t frame_samples;
    uint16_t taps;
    float w[VB_HOST_AEC_TAPS];    /* NLMS 权重（对归一化 [−1,1) 参考） */
    float xbuf[VB_HOST_AEC_TAPS]; /* 参考样本环形历史 */
    uint32_t xpos;
    void (*on_event)(void *ctx, vb_event_t ev, const void *data);
    void *event_ctx;
    double mic_energy;
    double out_energy;
    uint32_t frames;
} vb_host_aec_t;

typedef struct vb_host_room {
    float h[VB_HOST_ROOM_TAPS];    /* 模拟声学回声冲激响应 */
    float hist[VB_HOST_ROOM_TAPS];
    uint32_t pos;
} vb_host_room_t;

#define VB_HOST_WIFI_MAX_AP 8

typedef struct vb_host_wifi_ap {
    char ssid[33];
    uint8_t bssid[6];
    uint8_t channel;
    int8_t rssi;
    vb_wifi_security_t security;
} vb_host_wifi_ap_t;

typedef struct vb_host_wifi {
    bool inited;
    void (*on_event)(void *ctx, vb_event_t ev, const void *data);
    void *event_ctx;
    vb_wifi_state_t state; /* mock 侧归一状态（仅供断言/诊断） */

    /* 可注入返回值，零初始化即 VB_OK */
    int scan_rc;
    int connect_rc;
    int disconnect_rc;
    int start_ap_rc;
    int stop_ap_rc;
    int get_result_rc;

    /* 调用记录 */
    uint32_t init_calls;
    uint32_t scan_calls;
    uint32_t connect_calls;
    uint32_t disconnect_calls;
    uint32_t start_ap_calls;
    uint32_t stop_ap_calls;
    uint32_t get_result_calls;
    char last_ssid[33];
    char last_pass[65];
    char last_ap_ssid[33];
    uint32_t last_connect_timeout_ms;
    bool last_auto_reconnect;

    /* 脚本化扫描结果：测试直接填 aps/ap_count，再 emit_scan_done */
    vb_host_wifi_ap_t aps[VB_HOST_WIFI_MAX_AP];
    uint8_t ap_count;
    bool scan_done; /* 是否已有可用扫描结果 */
} vb_host_wifi_t;

typedef enum vb_host_ota_mode {
    VB_HOST_OTA_MODE_XR = 0, /* XR872 型：无待确认/无回滚，verify_and_switch 即永久切换 */
    VB_HOST_OTA_MODE_AB = 1  /* BK7258 A/B 型：verify_and_switch 仅布防，confirm 后才永久，可回滚 */
} vb_host_ota_mode_t;

#define VB_HOST_OTA_SLOTS 2

typedef struct vb_host_ota {
    vb_host_ota_mode_t mode;

    /* 模拟非易失引导元数据（掉电/重启保留） */
    int active_slot;      /* 当前运行槽 0 / 1 */
    int boot_slot;        /* 引导目标槽 0 / 1 */
    bool pending_confirm; /* A/B：已布防/试运行待确认（对应 OTA 头 custm == 0x1） */
    uint32_t slot_size[VB_HOST_OTA_SLOTS];
    char slot_version[VB_HOST_OTA_SLOTS][32];

    /* 模拟易失升级会话（掉电清空；abort 释放） */
    bool session_active;
    uint32_t expected_size;
    uint32_t session_bytes;

    /* 可注入返回值，零初始化即 VB_OK */
    int begin_rc;
    int write_rc;
    int verify_rc;
    int confirm_rc;
    int rollback_rc;
    int abort_rc;
    int get_info_rc;
    uint32_t write_fail_at_bytes; /* 非 0：写入跨过该字节即失败（返回 write_rc，0 时用 VB_ERR_IO） */
    uint32_t get_info_fail_next;  /* 接下来 N 次 get_info 失败（返回 get_info_rc，0 时用 VB_ERR_IO） */

    /* 调用记录 */
    uint32_t begin_calls;
    uint32_t write_calls;
    uint32_t verify_calls;
    uint32_t confirm_calls;
    uint32_t rollback_calls;
    uint32_t abort_calls;
    uint32_t get_info_calls;
    uint32_t reboots; /* vb_host_ota_simulate_reboot 次数（SM 绝不应触发） */
} vb_host_ota_t;

typedef enum vb_host_pm_profile {
    VB_HOST_PM_PROFILE_XR = 0, /* 模拟 XR872：三层均可；浅睡 GPIO|RTC，待机 GPIO|RTC|WIFI，深睡 GPIO|RTC */
    VB_HOST_PM_PROFILE_BK = 1, /* 模拟 BK7258：浅睡 GPIO|RTC，待机 GPIO|RTC|WIFI|BT|USB|TOUCH，
                                  深睡 GPIO|RTC|USB|TOUCH（深睡不配 WIFI/BT） */
    VB_HOST_PM_PROFILE_LIGHT_ONLY = 2 /* 裁剪能力：仅 LIGHT_SLEEP 可用（GPIO|RTC），用于能力不支持负例 */
} vb_host_pm_profile_t;

typedef struct vb_host_pm {
    vb_host_pm_profile_t profile;
    uint32_t boot_wake; /* get_info().boot_wake：本次启动深睡唤醒源（0=非深睡启动） */

    /* 可注入返回值，零初始化即 VB_OK */
    int get_info_rc;
    int enter_rc; /* 非 VB_OK：enter 记录本次调用后返回该错误码，out_wake=0 */

    /* enter 行为脚本：默认 LIGHT/STANDBY 原地返回 out_wake=wake_mask；
     * DEEP 返回 VB_OK 且 out_wake=0（已接受进入、等待复位）。
     * out_wake_override_en=true 时原地返回 out_wake_override（可含未定义位/0 以测归一与防御）。 */
    bool out_wake_override_en;
    uint32_t out_wake_override;

    /* 调用记录（策略由 vb_pm_sm 判定，mock 不校验） */
    uint32_t get_info_calls;
    uint32_t enter_calls;
    int last_mode;
    uint32_t last_wake_mask;
    uint32_t last_timeout_ms;
} vb_host_pm_t;

typedef struct vb_host_ctx {
    vb_host_osal_t osal;
    vb_host_audio_t audio;
    vb_host_aec_t aec;
    vb_host_wifi_t wifi;
    vb_host_ota_t ota;
    vb_host_pm_t pm;
} vb_host_ctx_t;

/* 聚合 ops 与注册（mock 覆盖 osal/audio/aec/wifi/ota/pm；net/cloud 在 M1 为 NULL） */
const vb_platform_ops_t *vb_host_platform_ops(void);
void vb_host_ctx_init(vb_host_ctx_t *h);
int vb_host_register(vb_host_ctx_t *h);

/* osal mock：虚拟时钟与周期定时器 */
void vb_host_osal_init(vb_host_ctx_t *h);
void vb_host_osal_advance(vb_host_ctx_t *h, uint32_t ms);

/* audio mock：模拟 DMA 完成一帧麦克风采集并触发 on_frame 回调 */
int vb_host_audio_emit(vb_host_ctx_t *h, const int16_t *mic, uint16_t samples);
int vb_host_wav_write(const char *path, const int16_t *pcm, uint32_t samples, uint32_t sample_rate);

/* 房间回声模型与 AEC 指标 */
void vb_host_room_init(vb_host_room_t *r);
void vb_host_room_process(vb_host_room_t *r, const int16_t *ref, const int16_t *near,
                          int16_t *mic_out, uint32_t samples);
double vb_host_aec_erle_db(const vb_host_ctx_t *h);
void vb_host_aec_reset_metrics(vb_host_ctx_t *h);

extern const vb_osal_ops_t vb_host_osal_ops;
extern const vb_audio_ops_t vb_host_audio_ops;
extern const vb_aec_ops_t vb_host_aec_ops;
extern const vb_wifi_ops_t vb_host_wifi_ops;
extern const vb_ota_ops_t vb_host_ota_ops;
extern const vb_pm_ops_t vb_host_pm_ops;

/* ota mock：重置为指定模式（槽 0 = 1.0.0/4096B 运行中，槽 1 空） */
void vb_host_ota_reset(vb_host_ctx_t *h, vb_host_ota_mode_t mode);
/* 模拟掉电重启：清易失升级会话与一次性注入计数；引导元数据保留，活跃槽切到 boot_slot */
void vb_host_ota_simulate_reboot(vb_host_ctx_t *h);

/* pm mock：重置为指定能力 profile（清注入/计数/boot_wake，零初始化即全部就绪） */
void vb_host_pm_reset(vb_host_ctx_t *h, vb_host_pm_profile_t profile);
/* 模拟深睡冷启动：设置下次 get_info 返回的 boot_wake（调用计数不重置，便于跨阶段断言） */
void vb_host_pm_simulate_cold_boot(vb_host_ctx_t *h, uint32_t wake);

/* wifi mock：模拟驱动异步上报事件（由测试显式调用，驱动侧不会自动发） */
void vb_host_wifi_emit(vb_host_ctx_t *h, vb_event_t ev, const vb_wifi_event_info_t *info);
void vb_host_wifi_emit_connected(vb_host_ctx_t *h);
void vb_host_wifi_emit_disconnected(vb_host_ctx_t *h, vb_wifi_reason_t reason);
void vb_host_wifi_emit_scan_done(vb_host_ctx_t *h, vb_wifi_reason_t reason);

#endif /* HOST_BUDDY_H */
