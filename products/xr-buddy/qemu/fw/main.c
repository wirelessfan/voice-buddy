/*
 * voice-buddy xr-buddy QEMU bring-up firmware.
 *
 * A real xradio SDK application (ROM library, FreeRTOS, HAL, audio manager)
 * for the QEMU "xr872" machine. It brings the platform up exactly like the
 * product will — platform_init(): clocks, UART0 console, sysinfo in flash,
 * internal codec — and then runs the self test of qtest.c.
 *
 * The last line it prints is "EXITCODE=<n>", 0 meaning every check passed.
 * It then leaves through semihosting so a regression gets a deterministic
 * end; without -semihosting the bkpt faults and the SDK's exception handler
 * prints its crash dump instead.
 */
#include <stdio.h>

#include "common/framework/platform_init.h"
#include "kernel/os/os.h"

#include "qtest.h"

/* 32-bit semihosting SYS_EXIT: r0 = operation, r1 = {stop reason, code} */
static void vb_qemu_exit(int code)
{
    register uint32_t r0 __asm__("r0") = 0x18u;
    uint32_t block[2];
    register uint32_t r1 __asm__("r1");

    block[0] = 0x20026u;    /* ADP_Stopped_ApplicationExit */
    block[1] = (uint32_t)code;
    r1 = (uint32_t)block;
    __asm__ volatile("bkpt 0xab" : "+r"(r0) : "r"(r1) : "memory");
}

extern void vb_qtest_osal_setup(void);

int main(void)
{
    int rc;

    platform_init();
    vb_qtest_osal_setup();

    rc = vb_qtest_run();
    printf("\nEXITCODE=%d\n", rc);

    vb_qemu_exit(rc);

    /* only reached without semihosting: park instead of leaving main */
    while (1) {
        OS_Sleep(1000);
    }
}
