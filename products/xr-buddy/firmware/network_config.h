#ifndef VB_XR872_HW_NETWORK_CONFIG_H
#define VB_XR872_HW_NETWORK_CONFIG_H
/* Copy network_local.example.h to ignored network_local.h for your AP and
 * endpoint. Never put AP credentials in git or build-command arguments. */
#if __has_include("network_local.h")
#include "network_local.h"
#endif
#ifndef VB_NETWORK_SSID
#define VB_NETWORK_SSID ""
#endif
#ifndef VB_NETWORK_PASS
#define VB_NETWORK_PASS ""
#endif
#ifndef VB_NETWORK_HOST
#define VB_NETWORK_HOST "192.0.2.1"
#endif
#ifndef VB_NETWORK_PORT
#define VB_NETWORK_PORT 18082
#endif
#ifndef VB_NETWORK_PATH
#define VB_NETWORK_PATH "/healthz"
#endif
#ifndef VB_NETWORK_HOLD_MS
#define VB_NETWORK_HOLD_MS 0u
#endif
#define VB_NETWORK_MONITOR_FOREVER 1
#endif
