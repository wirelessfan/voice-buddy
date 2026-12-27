/*
 * wific.h — XR872 virtual WIFIC driver (QEMU "xr872-wific" device).
 *
 * The QEMU xr872 machine exposes a virtual Wi-Fi controller at WIFIC_BASE
 * (0x4000D000) with IRQ 29 (WIFIC_IRQn): RX/TX descriptor rings, interrupt
 * status/enable, MAC address, link state and scan/connect commands.  This
 * driver brings the controller up and registers an lwIP netif named "wl",
 * so the SDK lwIP stack (ARP, IPv4, DHCP, TCP, UDP, sockets) runs on top of
 * the virtual WLAN path just like on the product.
 */
#ifndef VB_WIFIC_H
#define VB_WIFIC_H

#include <stdint.h>

#include "lwip/netif.h"

/* Probe the virtual WIFIC, start lwIP and bring the "wl" netif up.
 * DHCP starts only after CONNECT. No static-IP fallback is installed.
 * Returns 0 on success. */
int vb_wific_init(void);

struct netif *vb_wific_netif(void);
const uint8_t *vb_wific_mac(void);
unsigned int vb_wific_irq_count(void);
int vb_wific_link_up(void);
int vb_wific_connected(void);
int vb_wific_ipv4_ready(void);

/* Wi-Fi control plane (the virtual device always succeeds). */
int vb_wific_cmd_scan(void);
int vb_wific_cmd_connect(void);
int vb_wific_cmd_disconnect(void);

#endif /* VB_WIFIC_H */
