/* vb_ringbuf.h — 定长字节环形缓冲（平台无关，无动态分配，SPSC 无锁使用） */
#ifndef VB_RINGBUF_H
#define VB_RINGBUF_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 存储由调用方提供，sdk 不分配、不释放。cap 必须 > 0，不要求是 2 的幂。
 * 线程模型：单生产者/单消费者（SPSC）可无锁使用；若跨任务并发写同一端，
 * 由调用方用 osal mutex 或关中断保护。读写均不阻塞、不分配。 */
typedef struct vb_ringbuf {
    uint8_t *storage;
    uint32_t cap;  /* 总容量（字节） */
    uint32_t head; /* 写指针 [0, cap) */
    uint32_t tail; /* 读指针 [0, cap) */
    uint32_t used; /* 已用字节数 [0, cap] */
} vb_ringbuf_t;

/* 初始化：rb/storage 非空且 cap>0；不清空 storage 内容（reset 才清指针）。 */
int vb_ringbuf_init(vb_ringbuf_t *rb, void *storage, uint32_t cap);

/* 写入：返回实际写入字节数（<= len）；空间不足时写入能放下的部分，不覆盖未读数据。 */
uint32_t vb_ringbuf_write(vb_ringbuf_t *rb, const void *src, uint32_t len);

/* 读出：返回实际读出字节数（<= len）；数据不足时读出全部已有数据。 */
uint32_t vb_ringbuf_read(vb_ringbuf_t *rb, void *dst, uint32_t len);

uint32_t vb_ringbuf_used(const vb_ringbuf_t *rb);
uint32_t vb_ringbuf_free(const vb_ringbuf_t *rb);

/* 丢弃全部数据（仅复位指针与计数，不触碰存储内容）。 */
void vb_ringbuf_reset(vb_ringbuf_t *rb);

#ifdef __cplusplus
}
#endif

#endif /* VB_RINGBUF_H */
