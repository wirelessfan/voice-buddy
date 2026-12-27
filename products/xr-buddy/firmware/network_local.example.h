/* Example only; network_local.h is ignored. Test endpoint must be reachable
 * from the actual Wi-Fi LAN, not QEMU's host alias 10.0.2.2. */
#define VB_NETWORK_SSID "your-test-ap"
#define VB_NETWORK_PASS ""
#define VB_NETWORK_HOST "192.0.2.1"
#define VB_NETWORK_PORT 18082
#define VB_NETWORK_PATH "/healthz"
