/* vb_ringbuf.c — 定长字节环形缓冲实现（无锁 SPSC，读写不分配） */
#include "vb_ringbuf.h"
#include <string.h>

int vb_ringbuf_init(vb_ringbuf_t *rb, void *storage, uint32_t cap)
{
    if (rb == NULL || storage == NULL || cap == 0u) {
        return VB_ERR_INVALID_ARG;
    }
    rb->storage = (uint8_t *)storage;
    rb->cap = cap;
    rb->head = 0u;
    rb->tail = 0u;
    rb->used = 0u;
    return VB_OK;
}

uint32_t vb_ringbuf_write(vb_ringbuf_t *rb, const void *src, uint32_t len)
{
    uint32_t avail, first;

    if (rb == NULL || src == NULL || len == 0u || rb->cap == 0u) {
        return 0u;
    }
    if (len > rb->cap - rb->used) {
        len = rb->cap - rb->used;
    }
    if (len == 0u) {
        return 0u;
    }

    avail = rb->cap - rb->head;
    first = (len < avail) ? len : avail;
    memcpy(rb->storage + rb->head, src, (size_t)first);
    if (len > first) {
        memcpy(rb->storage, (const uint8_t *)src + first, (size_t)(len - first));
    }
    rb->head = (rb->head + len) % rb->cap;
    rb->used += len;
    return len;
}

uint32_t vb_ringbuf_read(vb_ringbuf_t *rb, void *dst, uint32_t len)
{
    uint32_t avail, first;

    if (rb == NULL || dst == NULL || len == 0u || rb->used == 0u) {
        return 0u;
    }
    if (len > rb->used) {
        len = rb->used;
    }

    avail = rb->cap - rb->tail;
    first = (len < avail) ? len : avail;
    memcpy(dst, rb->storage + rb->tail, (size_t)first);
    if (len > first) {
        memcpy((uint8_t *)dst + first, rb->storage, (size_t)(len - first));
    }
    rb->tail = (rb->tail + len) % rb->cap;
    rb->used -= len;
    return len;
}

uint32_t vb_ringbuf_used(const vb_ringbuf_t *rb)
{
    return (rb == NULL) ? 0u : rb->used;
}

uint32_t vb_ringbuf_free(const vb_ringbuf_t *rb)
{
    if (rb == NULL || rb->cap < rb->used) {
        return 0u;
    }
    return rb->cap - rb->used;
}

void vb_ringbuf_reset(vb_ringbuf_t *rb)
{
    if (rb == NULL) {
        return;
    }
    rb->head = 0u;
    rb->tail = 0u;
    rb->used = 0u;
}
