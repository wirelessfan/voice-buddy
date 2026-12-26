/* vb_pm.h — 低功耗模式与唤醒源能力抽象（对接 XR872 PM suspend 与 BK7258 PM 投票/深睡）
 *
 * v0.5.0 修订（依据 docs/pm_port_mapping.md 对两颗芯片实际 PM API 的核对）：
 *   - 模式对齐为三层（两颗芯片均可一一对应）：
 *       VB_PM_LIGHT_SLEEP : CPU 停时钟/WFI，外设供电，设备中断可唤醒，原地恢复
 *                           （XR872 PM_MODE_SLEEP / BK7258 PM_MODE_NORMAL_SLEEP）
 *       VB_PM_STANDBY     : CPU 与主要外设掉电、RAM 保持，可保持网络/快速恢复，原地恢复
 *                           （XR872 PM_MODE_STANDBY / BK7258 PM_MODE_LOW_VOLTAGE）
 *       VB_PM_DEEP_SLEEP  : 仅唤醒域，唤醒即掉电复位/冷启动，软件状态不保留
 *                           （XR872 PM_MODE_HIBERNATION / BK7258 PM_MODE_DEEP_SLEEP、
 *                            SUPER_DEEP_SLEEP、FORCE_DEEP_SLEEP）
 *     删除旧 VB_PM_SHUTDOWN：两颗芯片均无独立于上述深睡档的关机 API。
 *   - 旧 ops（set_mode/get_mode/sleep_prepare/wake_restore）替换为：
 *       get_info（模式/分模式唤醒源能力 + 本次启动的深睡唤醒原因）
 *       enter（一次性同步睡眠：由 port 配置本次唤醒源并进入，原地恢复模式返回唤醒源）
 *     驱动挂起/恢复由平台 PM 回调完成（XR872 pm_register_ops；BK7258
 *     bk_pm_sleep_register_cb / bk_pm_light_sleep_register_cb），在 port 内注册，
 *     不经公共 ops；业务层用 vb_pm_sm 休眠锁与 VB_EVENT_PM_WAKE 协调。
 *   - 睡眠必须统一经 vb_pm_sm 发起：port 须关闭/门控平台自动睡眠入口
 *     （XR872 tickless idle hook、BK7258 idle / bk_pm_suppress_ticks_and_sleep）。
 */
#ifndef VB_PM_H
#define VB_PM_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 低功耗模式：RUN 供状态机/参数占位，不可传给 enter。 */
typedef enum vb_pm_mode {
    VB_PM_RUN = 0,       /* 运行：不睡眠 */
    VB_PM_LIGHT_SLEEP,   /* 浅睡：CPU WFI，外设供电，设备 IRQ 可唤醒，原地恢复 */
    VB_PM_STANDBY,       /* 待机：CPU/主要外设掉电，RAM 保持，可保持 WLAN，原地恢复 */
    VB_PM_DEEP_SLEEP,    /* 深睡：唤醒即冷启动（掉电复位）；进入成功不返回 */
    VB_PM_MODE_MAX       /* 哨兵，非合法模式 */
} vb_pm_mode_t;

/* 唤醒源位图：两颗芯片的实际源归一化（port 负责翻译平台枚举/位定义）。
 * 本地语音唤醒（KWS/Codec 中断）在两颗芯片 PM 均无原生源：由板级映射为
 * VB_PM_WAKE_GPIO 的唤醒引脚，不单独占位。 */
#define VB_PM_WAKE_GPIO    (1u << 0)  /* 唤醒 IO / GPIO 边沿（XR HAL_Wakeup_SetIO 0..9；BK GPIO） */
#define VB_PM_WAKE_RTC     (1u << 1)  /* RTC / 唤醒定时器（XR HAL_Wakeup_SetTimer；BK RTC） */
#define VB_PM_WAKE_WIFI    (1u << 2)  /* WLAN 数据包/保活唤醒（XR STANDBY WLAN；BK WIFI/SYSTEM_WAKE） */
#define VB_PM_WAKE_USB     (1u << 3)  /* USB 插入（BK USBPLUG；XR 仅可经 GPIO 模拟） */
#define VB_PM_WAKE_TOUCH   (1u << 4)  /* 触摸（BK TOUCHED；XR 仅可经 GPIO 模拟） */
#define VB_PM_WAKE_BT      (1u << 5)  /* BT 唤醒（BK BT；XR 无） */
#define VB_PM_WAKE_UNKNOWN (1u << 31) /* 平台无法辨识唤醒源（结果位，不可作为请求位） */

#define VB_PM_WAKE_SELECTABLE (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC | VB_PM_WAKE_WIFI | \
                               VB_PM_WAKE_USB | VB_PM_WAKE_TOUCH | VB_PM_WAKE_BT)
#define VB_PM_WAKE_ALL        (VB_PM_WAKE_SELECTABLE | VB_PM_WAKE_UNKNOWN)

/* 平台能力与启动唤醒原因（get_info 完整填充；不分配内存、不阻塞）。
 *   mode_caps        : bit(1u << vb_pm_mode_t) 支持睡眠模式位图（RUN 位无意义，置 0）
 *   wake_caps[mode]  : 该模式下可作为请求/返回的唤醒源位图；wake_caps[RUN] = 0
 *   boot_wake        : 本次启动若由深睡冷启动唤醒则为 VB_PM_WAKE_* 位图（无法辨识具体源时
 *                      为 VB_PM_WAKE_UNKNOWN）；非深睡启动或平台无法判定时为 0。 */
typedef struct vb_pm_info {
    uint32_t mode_caps;
    uint32_t wake_caps[VB_PM_MODE_MAX];
    uint32_t boot_wake;
} vb_pm_info_t;

typedef struct vb_pm_ops {
    /* 读静态能力与本次启动的深睡唤醒原因；启动早期（vb_pm_sm_init）调用，可重复调用。 */
    int (*get_info)(void *ctx, vb_pm_info_t *out);

    /* 一次性同步睡眠（任务上下文，非 ISR；不得调用 OTA/重启接口或改动 Wi-Fi/音频状态）：
     *   1) 按 mode 完整配置本次唤醒源 wake_mask（每次重配，不沿用上次）；
     *      timeout_ms 仅对 VB_PM_WAKE_RTC 有意义：含该位时必须 > 0，否则传 0；
     *      超出平台范围（如 XR 唤醒定时器上下限）返回 VB_ERR_INVALID_ARG；
     *   2) 进入对应模式并等待唤醒。
     * 返回约定（out_wake 必须非空）：
     *   - LIGHT_SLEEP / STANDBY：唤醒后原地返回 VB_OK，*out_wake = 本次唤醒源位图
     *     （至少 1 位；无法辨识具体源时置 VB_PM_WAKE_UNKNOWN）；
     *   - DEEP_SLEEP：正常进入即掉电复位，不返回；进入失败/不支持返回负错误码；
     *     仅当平台在进入成功时选择返回（host mock/仿真）才返回 VB_OK：
     *     *out_wake == 0 表示「深睡流程已接受、复位由平台随后发生」；
     *     *out_wake != 0 表示未发生冷启动、被唤醒返回，按原地唤醒处理；
     *   - 返回错误码时 *out_wake 必须为 0，且不产生唤醒事件；
     *   - 离开 enter 后不保证平台已复位默认模式/唤醒源，下一次 enter 必须自行完整配置。 */
    int (*enter)(void *ctx, vb_pm_mode_t mode, uint32_t wake_mask, uint32_t timeout_ms,
                 uint32_t *out_wake);
} vb_pm_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_PM_H */
