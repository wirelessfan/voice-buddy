#include "xr872_network.h"
int vb_xr872_network_backend_setup(vb_xr872_network_t *ctx)
{
    return vb_xr872_wifi_setup(&ctx->wifi, vb_xr872_wifi_qemu_backend(),
                               &ctx->wlan.qemu);
}

void vb_xr872_network_finish(int result)
{
    /* SYS_EXIT_EXTENDED takes {reason, status}; 32-bit SYS_EXIT instead takes
     * the reason value directly and would misleadingly return host exit 1. */
    register uint32_t op __asm__("r0") = 0x20u;
    uint32_t block[2] = { 0x20026u, result == VB_OK ? 0u : 1u };
    register uint32_t arg __asm__("r1") = (uint32_t)block;
    __asm__ volatile("bkpt 0xab" : "+r"(op) : "r"(arg) : "memory");
}
