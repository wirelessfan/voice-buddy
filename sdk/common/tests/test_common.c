/* test_common.c — host/CI 最小回归：平台注册、能力位、降级与日志分发 */
#include "vb_platform.h"
#include <stdio.h>
#include <string.h>

static int g_sink_calls;
static void test_log_sink(vb_log_level_t level, const char *tag, const char *fmt, va_list ap)
{
    (void)level;
    (void)tag;
    (void)fmt;
    (void)ap;
    g_sink_calls++;
}

static uint32_t mock_millis(void *ctx) { (void)ctx; return 1234u; }

static const vb_osal_ops_t g_mock_osal = {
    .millis = mock_millis
};

static const vb_wifi_ops_t g_mock_wifi = {
    .get_state = NULL /* 仅验证注册与能力位，不触发实际连接 */
};

static const vb_audio_ops_t g_mock_audio = {
    .start = NULL
};

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            return 1;                                                          \
        }                                                                      \
    } while (0)

int main(void)
{
    int platform_ctx = 7;
    vb_platform_ops_t ops;

    CHECK(vb_common_version() != NULL);
    CHECK(vb_platform_ops() == NULL);
    CHECK(vb_platform_has() == 0);
    CHECK(vb_platform_register(NULL, NULL) == VB_ERR_INVALID_ARG);

    memset(&ops, 0, sizeof(ops));
    ops.osal = &g_mock_osal;
    ops.wifi = &g_mock_wifi;
    ops.audio = &g_mock_audio;
    /* net/aec/pm/ota/cloud 故意为 NULL，验证优雅降级 */

    CHECK(vb_common_init(&ops, &platform_ctx) == VB_OK);
    CHECK(vb_platform_ctx() == &platform_ctx);
    CHECK(vb_platform_ops() == &ops);
    CHECK(vb_platform_has() == (VB_CAP_OSAL | VB_CAP_WIFI | VB_CAP_AUDIO));
    CHECK(vb_platform_ops()->ota == NULL);
    CHECK(vb_platform_register(&ops, &platform_ctx) == VB_ERR_PLATFORM_ALREADY_REGISTERED);

    vb_log_set_sink(test_log_sink);
    VB_LOG(VB_LOG_INFO, "test", "common framework %s", vb_common_version());
    CHECK(g_sink_calls == 1);

    printf("PASS: sdk/common framework (version %s, caps 0x%02lx)\n",
           vb_common_version(), (unsigned long)vb_platform_has());
    return 0;
}
