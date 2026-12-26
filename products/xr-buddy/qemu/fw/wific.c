/*
 * wific.c — XR872 virtual WIFIC driver and lwIP netif for the QEMU "xr872"
 * machine.
 *
 * Register / descriptor contract: see hw/misc/xr872_wific.c.  The controller
 * lives at WIFIC_BASE (0x4000D000) with IRQ 29 (WIFIC_IRQn), RX/TX rings
 * in SRAM and plain Ethernet frames on the QEMU NetClientState backend.
 * lwIP runs unmodified on top of the "wl" netif (DHCP or 10.0.2.15/24).
 */
#include <stdio.h>
#include <string.h>

#include "driver/chip/chip.h"
#include "driver/chip/hal_nvic.h"
#include "kernel/os/os.h"

#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"
#include "lwip/netifapi.h"
#include "netif/etharp.h"
#include "lwip/dhcp.h"
#include "lwip/ip_addr.h"

#include "wific.h"

#ifndef WIFIC_BASE
#define WIFIC_BASE (0x40000000u + 0x0000D000u)
#endif

/* Register offsets (must match hw/misc/xr872_wific.c) */
#define WIFIC_REG_ID            0x000
#define WIFIC_REG_VERSION       0x004
#define WIFIC_REG_CTRL          0x008
#define WIFIC_REG_STATUS        0x00c
#define WIFIC_REG_IRQ_STATUS    0x010
#define WIFIC_REG_IRQ_ENABLE    0x014
#define WIFIC_REG_MAC_LO        0x018
#define WIFIC_REG_MAC_HI        0x01c
#define WIFIC_REG_RX_BASE       0x020
#define WIFIC_REG_RX_COUNT      0x024
#define WIFIC_REG_RX_HEAD       0x028
#define WIFIC_REG_RX_TAIL       0x02c
#define WIFIC_REG_RX_DROP       0x030
#define WIFIC_REG_TX_BASE       0x040
#define WIFIC_REG_TX_COUNT      0x044
#define WIFIC_REG_TX_HEAD       0x048
#define WIFIC_REG_TX_TAIL       0x04c
#define WIFIC_REG_TX_DROP       0x050
#define WIFIC_REG_CMD           0x060
#define WIFIC_REG_CMD_RESULT    0x064

#define WIFIC_ID_MAGIC          0x58525749u /* "XRWI" */
#define WIFIC_VERSION_MAJOR     1u

#define WIFIC_CTRL_RESET        (1u << 0)
#define WIFIC_CTRL_RX_EN        (1u << 1)
#define WIFIC_CTRL_TX_EN        (1u << 2)
#define WIFIC_CTRL_IRQ_EN       (1u << 3)

#define WIFIC_STATUS_LINK_UP    (1u << 0)
#define WIFIC_STATUS_CONNECTED  (1u << 1)

#define WIFIC_INT_RX_DONE       (1u << 0)
#define WIFIC_INT_TX_DONE       (1u << 1)
#define WIFIC_INT_LINK_CHANGE   (1u << 2)
#define WIFIC_INT_CMD_DONE      (1u << 3)
#define WIFIC_INT_RX_OVERFLOW   (1u << 4)
#define WIFIC_INT_ALL           (0x1fu)

#define WIFIC_CMD_SCAN          (1u << 0)
#define WIFIC_CMD_CONNECT       (1u << 1)
#define WIFIC_CMD_DISCONNECT    (1u << 2)

#define WIFIC_DESC_DONE         (1u << 0)
#define WIFIC_DESC_ERR          (1u << 1)

#define WIFIC_RX_COUNT          32u
#define WIFIC_TX_COUNT          32u
#define WIFIC_RX_BUFLEN         2048u
#define WIFIC_TX_BUFLEN         1600u
#define WIFIC_MAX_FRAME         1514u

struct wific_desc {
    uint32_t addr;
    uint32_t len;
    uint32_t ctrl;
    uint32_t status;
};

static struct wific_desc rx_ring[WIFIC_RX_COUNT] __attribute__((aligned(16)));
static struct wific_desc tx_ring[WIFIC_TX_COUNT] __attribute__((aligned(16)));
static uint8_t rx_buf[WIFIC_RX_COUNT][WIFIC_RX_BUFLEN] __attribute__((aligned(16)));
static uint8_t tx_buf[WIFIC_TX_COUNT][WIFIC_TX_BUFLEN] __attribute__((aligned(16)));

static volatile uint8_t tx_free[WIFIC_TX_COUNT];
static volatile uint32_t wific_irqs;
static volatile uint32_t wific_rx_irqs;
static volatile uint32_t wific_tx_irqs;
static volatile uint32_t wific_link_irqs;

static uint32_t rx_done;    /* descriptors processed by the guest */
static uint32_t rx_tail;    /* descriptors posted by the guest */
static uint32_t tx_done;    /* descriptors completed by the device */
static uint32_t tx_tail;    /* descriptors queued by the guest */

static struct netif wific_netif;
static uint8_t wific_mac[6];
static OS_Thread_t wific_thread;
static int wific_inited;
static int wific_ready;
static int wific_thread_started;
static int wific_use_dhcp;

static inline uint32_t wific_rd(uint32_t off)
{
    return *(volatile uint32_t *)(uintptr_t)(WIFIC_BASE + off);
}

static inline void wific_wr(uint32_t off, uint32_t val)
{
    *(volatile uint32_t *)(uintptr_t)(WIFIC_BASE + off) = val;
}

static inline void wific_mb(void)
{
    __sync_synchronize();
}

static void wific_irq_handler(void)
{
    uint32_t st = wific_rd(WIFIC_REG_IRQ_STATUS);

    if (!st) {
        return;
    }
    wific_wr(WIFIC_REG_IRQ_STATUS, st);
    wific_irqs++;
    if (st & WIFIC_INT_RX_DONE) {
        wific_rx_irqs++;
    }
    if (st & WIFIC_INT_TX_DONE) {
        wific_tx_irqs++;
    }
    if (st & WIFIC_INT_LINK_CHANGE) {
        wific_link_irqs++;
    }
}

static err_t wific_linkoutput(struct netif *nif, struct pbuf *p);
static void wific_rx_poll(void);
static void wific_tx_reclaim(void);

static err_t wific_netif_init(struct netif *nif)
{
    nif->name[0] = 'w';
    nif->name[1] = 'l';
    nif->output = etharp_output;
    nif->linkoutput = wific_linkoutput;
    nif->mtu = 1500;
    nif->hwaddr_len = 6;
    memcpy(nif->hwaddr, wific_mac, 6);
    nif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP |
                 NETIF_FLAG_ETHERNET;
    return ERR_OK;
}

static err_t wific_linkoutput(struct netif *nif, struct pbuf *p)
{
    uint32_t slot;
    struct wific_desc *d;

    (void)nif;
    if (p->tot_len > WIFIC_MAX_FRAME) {
        return ERR_IF;
    }
    slot = tx_tail % WIFIC_TX_COUNT;
    if (!tx_free[slot]) {
        return ERR_MEM;
    }
    tx_free[slot] = 0;

    d = &tx_ring[slot];
    d->addr = (uint32_t)(uintptr_t)tx_buf[slot];
    d->len = p->tot_len;
    d->ctrl = 0;
    d->status = 0;
    pbuf_copy_partial(p, tx_buf[slot], p->tot_len, 0);
    wific_mb();
    tx_tail++;
    wific_wr(WIFIC_REG_TX_TAIL, tx_tail);
    return ERR_OK;
}

static void wific_rx_poll(void)
{
    uint32_t head = wific_rd(WIFIC_REG_RX_HEAD);

    while (rx_done != head) {
        uint32_t slot = rx_done % WIFIC_RX_COUNT;
        struct wific_desc *d = &rx_ring[slot];

        if ((d->status & WIFIC_DESC_DONE) &&
            !(d->status & WIFIC_DESC_ERR) &&
            d->len > 0 && d->len <= WIFIC_MAX_FRAME) {
            struct pbuf *pb = pbuf_alloc(PBUF_RAW, (u16_t)d->len, PBUF_POOL);

            if (pb != NULL) {
                pbuf_take(pb, rx_buf[slot], (u16_t)d->len);
                if (wific_netif.input(pb, &wific_netif) != ERR_OK) {
                    pbuf_free(pb);
                }
            }
        }
        d->addr = (uint32_t)(uintptr_t)rx_buf[slot];
        d->len = WIFIC_RX_BUFLEN;
        d->ctrl = 0;
        d->status = 0;
        wific_mb();
        rx_done++;
        rx_tail++;
        wific_wr(WIFIC_REG_RX_TAIL, rx_tail);
    }
}

static void wific_tx_reclaim(void)
{
    uint32_t head = wific_rd(WIFIC_REG_TX_HEAD);

    while (tx_done != head) {
        tx_free[tx_done % WIFIC_TX_COUNT] = 1;
        tx_done++;
    }
}

static void wific_thread_entry(void *arg)
{
    (void)arg;
    while (1) {
        wific_rx_poll();
        wific_tx_reclaim();
        OS_MSleep(1);
    }
}

static void wific_lwip_init(void)
{
    static int done;

    if (!done) {
        tcpip_init(NULL, NULL);
        done = 1;
    }
}

int vb_wific_init(void)
{
    uint32_t id, ver, lo, hi, i;
    ip_addr_t ip, mask, gw;

    if (wific_inited) {
        return wific_ready ? 0 : -1;
    }
    wific_inited = 1;

    id = wific_rd(WIFIC_REG_ID);
    ver = wific_rd(WIFIC_REG_VERSION);
    if (id != WIFIC_ID_MAGIC || (ver >> 16) != WIFIC_VERSION_MAJOR) {
        printf("[wific] no virtual WIFIC at 0x%08x (id=0x%08x ver=0x%08x)\n",
               (unsigned)WIFIC_BASE, (unsigned)id, (unsigned)ver);
        return -1;
    }

    wific_wr(WIFIC_REG_CTRL, WIFIC_CTRL_RESET);
    wific_mb();

    memset(rx_ring, 0, sizeof(rx_ring));
    memset(tx_ring, 0, sizeof(tx_ring));
    for (i = 0; i < WIFIC_RX_COUNT; i++) {
        rx_ring[i].addr = (uint32_t)(uintptr_t)rx_buf[i];
        rx_ring[i].len = WIFIC_RX_BUFLEN;
        rx_ring[i].ctrl = 0;
        rx_ring[i].status = 0;
    }
    for (i = 0; i < WIFIC_TX_COUNT; i++) {
        tx_free[i] = 1;
    }
    rx_done = 0;
    rx_tail = WIFIC_RX_COUNT;
    tx_done = 0;
    tx_tail = 0;

    wific_wr(WIFIC_REG_RX_BASE, (uint32_t)(uintptr_t)rx_ring);
    wific_wr(WIFIC_REG_RX_COUNT, WIFIC_RX_COUNT);
    wific_wr(WIFIC_REG_TX_BASE, (uint32_t)(uintptr_t)tx_ring);
    wific_wr(WIFIC_REG_TX_COUNT, WIFIC_TX_COUNT);
    wific_mb();
    wific_wr(WIFIC_REG_RX_TAIL, rx_tail);
    wific_wr(WIFIC_REG_TX_TAIL, tx_tail);

    lo = wific_rd(WIFIC_REG_MAC_LO);
    hi = wific_rd(WIFIC_REG_MAC_HI);
    wific_mac[0] = (uint8_t)(lo);
    wific_mac[1] = (uint8_t)(lo >> 8);
    wific_mac[2] = (uint8_t)(lo >> 16);
    wific_mac[3] = (uint8_t)(lo >> 24);
    wific_mac[4] = (uint8_t)(hi);
    wific_mac[5] = (uint8_t)(hi >> 8);

    HAL_NVIC_ConfigExtIRQ(WIFIC_IRQn, wific_irq_handler,
                          NVIC_PERIPH_PRIO_DEFAULT);
    wific_wr(WIFIC_REG_IRQ_ENABLE, WIFIC_INT_ALL);
    wific_mb();
    wific_wr(WIFIC_REG_CTRL, WIFIC_CTRL_RX_EN | WIFIC_CTRL_TX_EN |
                             WIFIC_CTRL_IRQ_EN);
    wific_mb();

    /* lwIP: TCP/IP thread + "wl" netif */
    wific_lwip_init();
    IP4_ADDR(&ip, 0, 0, 0, 0);
    IP4_ADDR(&mask, 0, 0, 0, 0);
    IP4_ADDR(&gw, 0, 0, 0, 0);
    memset(&wific_netif, 0, sizeof(wific_netif));
    if (netifapi_netif_add(&wific_netif, &ip, &mask, &gw, NULL,
                           wific_netif_init, tcpip_input) != ERR_OK) {
        printf("[wific] netif_add failed\n");
        return -1;
    }
    netifapi_netif_set_default(&wific_netif);
    netifapi_netif_set_link_up(&wific_netif);
    netifapi_netif_set_up(&wific_netif);

    if (!wific_thread_started) {
        if (OS_ThreadCreate(&wific_thread, "wific", wific_thread_entry, NULL,
                            OS_THREAD_PRIO_DRV_RX, 2048) != OS_OK) {
            printf("[wific] thread create failed\n");
            return -1;
        }
        wific_thread_started = 1;
    }

    /* DHCP first (QEMU user net serves 10.0.2.15), static fallback */
    wific_use_dhcp = 0;
    if (netifapi_dhcp_start(&wific_netif) == ERR_OK) {
        for (i = 0; i < 300; i++) {
            if (wific_netif.ip_addr.addr != 0) {
                wific_use_dhcp = 1;
                break;
            }
            OS_MSleep(10);
        }
    }
    if (!wific_use_dhcp) {
        netifapi_dhcp_stop(&wific_netif);
        IP4_ADDR(&ip, 10, 0, 2, 15);
        IP4_ADDR(&mask, 255, 255, 255, 0);
        IP4_ADDR(&gw, 10, 0, 2, 2);
        netifapi_netif_set_addr(&wific_netif, &ip, &mask, &gw);
    }
    printf("[wific] netif wl: ip=%s %s, mac=%02x:%02x:%02x:%02x:%02x:%02x, "
           "link=%d connected=%d\n",
           ipaddr_ntoa(&wific_netif.ip_addr),
           wific_use_dhcp ? "(dhcp)" : "(static)",
           wific_mac[0], wific_mac[1], wific_mac[2],
           wific_mac[3], wific_mac[4], wific_mac[5],
           vb_wific_link_up(), vb_wific_connected());

    wific_ready = 1;
    return 0;
}

struct netif *vb_wific_netif(void)
{
    return &wific_netif;
}

const uint8_t *vb_wific_mac(void)
{
    return wific_mac;
}

unsigned int vb_wific_irq_count(void)
{
    return (unsigned int)wific_irqs;
}

int vb_wific_link_up(void)
{
    return (wific_rd(WIFIC_REG_STATUS) & WIFIC_STATUS_LINK_UP) ? 1 : 0;
}

int vb_wific_connected(void)
{
    return (wific_rd(WIFIC_REG_STATUS) & WIFIC_STATUS_CONNECTED) ? 1 : 0;
}

int vb_wific_cmd_scan(void)
{
    wific_wr(WIFIC_REG_CMD, WIFIC_CMD_SCAN);
    return (int)wific_rd(WIFIC_REG_CMD_RESULT);
}

int vb_wific_cmd_connect(void)
{
    wific_wr(WIFIC_REG_CMD, WIFIC_CMD_CONNECT);
    return (int)wific_rd(WIFIC_REG_CMD_RESULT);
}

int vb_wific_cmd_disconnect(void)
{
    wific_wr(WIFIC_REG_CMD, WIFIC_CMD_DISCONNECT);
    return (int)wific_rd(WIFIC_REG_CMD_RESULT);
}
