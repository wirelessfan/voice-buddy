/* vb_log.h — 统一日志接口：经 OSAL 注入的 sink 输出，公共代码不直接 printf */
#ifndef VB_LOG_H
#define VB_LOG_H

#include "vb_types.h"
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum vb_log_level {
    VB_LOG_DEBUG = 0,
    VB_LOG_INFO = 1,
    VB_LOG_WARN = 2,
    VB_LOG_ERROR = 3
} vb_log_level_t;

/* sink 在平台初始化早期注册一次，参数 ap 由 vb_log_write 提供；可在任务上下文调用。
 * 所有权：sink 指向平台持有的函数，sdk 仅保存指针，不拥有其生命周期。 */
typedef void (*vb_log_sink_t)(vb_log_level_t level, const char *tag, const char *fmt, va_list ap);

void vb_log_set_sink(vb_log_sink_t sink);
void vb_log_write(vb_log_level_t level, const char *tag, const char *fmt, ...);

/* 编译期裁剪：构建时定义 VB_LOG_LEVEL 为所需最低级别（默认 INFO）。 */
#ifndef VB_LOG_LEVEL
#define VB_LOG_LEVEL VB_LOG_INFO
#endif

#define VB_LOG(level, tag, fmt, ...)                                       \
    do {                                                                   \
        if ((level) >= VB_LOG_LEVEL) {                                     \
            vb_log_write((level), (tag), (fmt), ##__VA_ARGS__);            \
        }                                                                  \
    } while (0)

#ifdef __cplusplus
}
#endif

#endif /* VB_LOG_H */
