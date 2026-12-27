/* Board/build configuration only. User networking is default; bridge/TAP gets
 * its own DHCP lease, so VB_NETWORK_HOST must then name a reachable endpoint.
 */
#ifndef VB_XR872_NETWORK_CONFIG_H
#define VB_XR872_NETWORK_CONFIG_H
#ifndef VB_NETWORK_SSID
#define VB_NETWORK_SSID "voice-buddy-qemu"
#endif
#ifndef VB_NETWORK_PASS
#define VB_NETWORK_PASS ""
#endif
#ifndef VB_NETWORK_HOST
#define VB_NETWORK_HOST "10.0.2.2"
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
#ifndef VB_NETWORK_MONITOR_FOREVER
#define VB_NETWORK_MONITOR_FOREVER 0
#endif
#endif
