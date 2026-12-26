/* vb_platform.h — 平台能力聚合注册入口（register + callback 解耦的总装配点） */
#ifndef VB_PLATFORM_H
#define VB_PLATFORM_H

#include "vb_types.h"
#include "vb_log.h"
#include "vb_osal.h"
#include "vb_wifi.h"
#include "vb_net.h"
#include "vb_audio.h"
#include "vb_aec.h"
#include "vb_pm.h"
#include "vb_ota.h"
#include "vb_cloud.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VB_COMMON_VERSION "0.2.0"

/* 扩展错误码：在 vb_types.h 分段基址上偏移，避免污染通用码 */
#define VB_ERR_PLATFORM_ALREADY_REGISTERED (VB_ERR_PLATFORM_BASE - 1)
#define VB_ERR_PLATFORM_NOT_REGISTERED     (VB_ERR_PLATFORM_BASE - 2)
#define VB_ERR_PLATFORM_UNSUPPORTED        (VB_ERR_PLATFORM_BASE - 3)

/* 平台在 products/<platform>-buddy/port/ 中实现一次聚合注册。
 * 每个 ops 第一参数为该模块自己的 ctx，可由 platform_ctx 派生；未支持的模块传 NULL。
 * 注册后不可替换 ops；ctx 的所有权归平台，sdk 仅保存指针且生命周期须覆盖固件运行期。 */
typedef struct vb_platform_ops {
    const vb_osal_ops_t  *osal;
    const vb_wifi_ops_t  *wifi;
    const vb_net_ops_t   *net;
    const vb_audio_ops_t *audio;
    const vb_aec_ops_t   *aec;
    const vb_pm_ops_t    *pm;
    const vb_ota_ops_t   *ota;
    const vb_cloud_ops_t *cloud; /* 可选：不提供时由平台无关公共层实现网关传输 */
} vb_platform_ops_t;

int vb_platform_register(const vb_platform_ops_t *ops, void *ctx);
uint32_t vb_platform_has(void); /* 返回 vb_cap_t 位图 */
const vb_platform_ops_t *vb_platform_ops(void);
void *vb_platform_ctx(void);
const char *vb_common_version(void);

/* 统一初始化入口：等价于 vb_platform_register()（当前只做注册与能力固化，
 * 后续扩展公共组件初始化时无需改变调用方）。 */
int vb_common_init(const vb_platform_ops_t *ops, void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* VB_PLATFORM_H */
