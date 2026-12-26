/* vb_log.c — 轻量日志分发：不直接访问串口，由平台注入 sink
 *
 * 单一实例说明：g_sink 是本模块唯一全局函数指针，初始化早期设置一次，
 * 生命周期由平台保证；未设置时静默丢弃，不产生任何输出或分配。
 */
#include "vb_log.h"

static vb_log_sink_t g_sink;

void vb_log_set_sink(vb_log_sink_t sink)
{
    g_sink = sink;
}

void vb_log_write(vb_log_level_t level, const char *tag, const char *fmt, ...)
{
    va_list ap;
    if (g_sink == NULL || fmt == NULL) {
        return;
    }
    va_start(ap, fmt);
    g_sink(level, tag != NULL ? tag : "vb", fmt, ap);
    va_end(ap);
}
