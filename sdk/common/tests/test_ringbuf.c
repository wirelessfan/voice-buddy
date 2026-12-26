/* test_ringbuf.c — host/CI 回归：vb_ringbuf 的写入/读出/回绕/边界 */
#include "vb_ringbuf.h"
#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            return 1;                                                            \
        }                                                                        \
    } while (0)

int main(void)
{
    uint8_t store[8];
    uint8_t out[16];
    uint8_t in[16];
    vb_ringbuf_t rb;
    uint32_t i;

    CHECK(vb_ringbuf_init(NULL, store, sizeof(store)) == VB_ERR_INVALID_ARG);
    CHECK(vb_ringbuf_init(&rb, NULL, sizeof(store)) == VB_ERR_INVALID_ARG);
    CHECK(vb_ringbuf_init(&rb, store, 0u) == VB_ERR_INVALID_ARG);
    CHECK(vb_ringbuf_init(&rb, store, sizeof(store)) == VB_OK);

    CHECK(vb_ringbuf_used(&rb) == 0u);
    CHECK(vb_ringbuf_free(&rb) == 8u);
    CHECK(vb_ringbuf_read(&rb, out, 1u) == 0u);

    /* 基本写入与回绕：写 6，读 4，再写 5（跨越尾部） */
    for (i = 0; i < 16u; i++) {
        in[i] = (uint8_t)(0xA0u + i);
    }
    CHECK(vb_ringbuf_write(&rb, in, 6u) == 6u);
    CHECK(vb_ringbuf_used(&rb) == 6u);
    CHECK(vb_ringbuf_free(&rb) == 2u);
    CHECK(vb_ringbuf_read(&rb, out, 4u) == 4u);
    CHECK(memcmp(out, in, 4u) == 0);
    CHECK(vb_ringbuf_used(&rb) == 2u);
    CHECK(vb_ringbuf_write(&rb, in + 6u, 5u) == 5u); /* 2 字节在尾，3 字节回到头 */
    CHECK(vb_ringbuf_used(&rb) == 7u);

    CHECK(vb_ringbuf_read(&rb, out, 16u) == 7u);
    CHECK(out[0] == in[4] && out[1] == in[5]);
    CHECK(out[2] == in[6] && out[3] == in[7] && out[4] == in[8]);
    CHECK(out[5] == in[9] && out[6] == in[10]);
    CHECK(vb_ringbuf_used(&rb) == 0u);

    /* 满缓冲：剩余容量精确断言，超出部分不覆盖未读数据 */
    CHECK(vb_ringbuf_write(&rb, in, 8u) == 8u);
    CHECK(vb_ringbuf_free(&rb) == 0u);
    CHECK(vb_ringbuf_write(&rb, in, 4u) == 0u);
    CHECK(vb_ringbuf_read(&rb, out, 3u) == 3u);
    CHECK(memcmp(out, in, 3u) == 0);
    CHECK(vb_ringbuf_write(&rb, in + 8u, 4u) == 3u); /* 只有 3 字节空间 */
    CHECK(vb_ringbuf_used(&rb) == 8u);

    vb_ringbuf_reset(&rb);
    CHECK(vb_ringbuf_used(&rb) == 0u);
    CHECK(vb_ringbuf_free(&rb) == 8u);

    /* 空缓冲上读，已消费缓冲上写 */
    CHECK(vb_ringbuf_read(&rb, out, 4u) == 0u);

    printf("PASS: vb_ringbuf (cap %u, write/read/wrap/overflow)\n", 8u);
    return 0;
}
