#include "xr872_network.h"
int vb_xr872_network_backend_setup(vb_xr872_network_t *ctx)
{
    return vb_xr872_wifi_setup(&ctx->wifi, vb_xr872_wifi_hw_backend(),
                               &ctx->wlan.hw);
}

void vb_xr872_network_finish(int result)
{
    (void)result;
    /* Hardware keeps running; semihosting traps exist only in QEMU backend. */
}
