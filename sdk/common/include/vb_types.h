/* vb_types.h — voice-buddy 公共类型、统一错误码与事件定义（完全平台无关） */
#ifndef VB_TYPES_H
#define VB_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 统一返回值：0 成功，负值错误。平台原始错误码必须在 port/ 内转换，不得穿透到 sdk/app。 */
typedef enum vb_status {
    VB_OK = 0,
    VB_ERR_INVALID_ARG = -1,
    VB_ERR_NO_MEM = -2,
    VB_ERR_NOT_SUPPORTED = -3,
    VB_ERR_NOT_READY = -4,
    VB_ERR_BUSY = -5,
    VB_ERR_TIMEOUT = -6,
    VB_ERR_IO = -7,
    VB_ERR_STATE = -8,
    VB_ERR_CANCELED = -9,   /* the caller asked to stop the in-flight operation */

    /* 模块错误码分段：port/ 可在对应基址上减去小偏移，便于定位来源 */
    VB_ERR_OSAL_BASE = -1000,
    VB_ERR_WIFI_BASE = -1100,
    VB_ERR_NET_BASE = -1200,
    VB_ERR_AUDIO_BASE = -1300,
    VB_ERR_AEC_BASE = -1400,
    VB_ERR_PM_BASE = -1500,
    VB_ERR_OTA_BASE = -1600,
    VB_ERR_CLOUD_BASE = -1700,
    VB_ERR_PLATFORM_BASE = -1800
} vb_status_t;

/* 通用字节缓冲：data 的所有权始终归调用方；sdk 不复制、不释放。 */
typedef struct vb_buf {
    uint8_t *data;
    uint16_t len;
    uint16_t cap;
} vb_buf_t;

/* 音频帧：data 仅在帧回调返回前有效；高频路径禁止 malloc 或复制整帧。 */
typedef struct vb_audio_frame {
    uint32_t timestamp_ms; /* 单调时基，用于 AEC 参考通道对齐与打断时延统计 */
    uint16_t sample_rate;  /* 常见 8000 / 16000 / 48000 Hz */
    uint8_t channels;      /* 1 = mono, 2 = stereo ... */
    uint8_t bits;          /* 16 / 24 / 32 */
    uint16_t samples;      /* 每声道采样点数；frame_bytes = samples * channels * (bits / 8) */
    const void *data;
} vb_audio_frame_t;

/* 统一事件类型：由各模块经注册回调上报，不含平台私有枚举。 */
typedef enum vb_event {
    VB_EVENT_NONE = 0,
    VB_EVENT_WIFI_SCAN_DONE,
    VB_EVENT_WIFI_CONNECTED,
    VB_EVENT_WIFI_DISCONNECTED,
    VB_EVENT_AUDIO_FRAME,
    VB_EVENT_AEC_VAD,      /* data: uint8_t，0=静音，1=检测到语音 */
    VB_EVENT_AEC_KWS,      /* data: const char*，唤醒词标识 */
    VB_EVENT_AEC_BARGE_IN, /* 播放期间检测到打断/并发唤醒 */
    VB_EVENT_PM_WAKE,      /* data: uint32_t，VB_PM_WAKE_* 位图 */
    VB_EVENT_OTA_DONE,
    VB_EVENT_OTA_FAILED,   /* data: int，见 vb_status_t */
    VB_EVENT_CLOUD_MESSAGE /* data: const char*，网关下行消息 */
} vb_event_t;

/* 平台能力位：注册后可用 vb_platform_has() 查询；未注册模块不得被调用。 */
typedef enum vb_cap {
    VB_CAP_OSAL = 1u << 0,
    VB_CAP_WIFI = 1u << 1,
    VB_CAP_NET = 1u << 2,
    VB_CAP_AUDIO = 1u << 3,
    VB_CAP_AEC = 1u << 4,
    VB_CAP_PM = 1u << 5,
    VB_CAP_OTA = 1u << 6,
    VB_CAP_CLOUD = 1u << 7  /* 可选：平台注入的网关传输实现；为 0 时由公共层实现 */
} vb_cap_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_TYPES_H */
