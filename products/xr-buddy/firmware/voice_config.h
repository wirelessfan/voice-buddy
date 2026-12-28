/* voice_config.h — voice app configuration for the hardware build (VB_APP=voice).
 *
 * Values that must not be committed (AP credentials, device token, the CA
 * bundle path) come from the ignored voice_local.h, same pattern as
 * network_local.h (see network_local.example.h):
 *
 *   #define VB_VOICE_SSID "your-ap"
 *   #define VB_VOICE_PASS "..."
 *   #define VB_VOICE_GATEWAY_URL "https://your-host/voice-buddy"
 *   #define VB_VOICE_DEVICE_TOKEN "..."
 *   #define VB_VOICE_SERVER_NAME "your-host"     (only if different from URL host)
 *
 * Without voice_local.h the build keeps the safe defaults below: no AP, no
 * credentials, an unreachable placeholder URL. The app then reports the Wi-Fi
 * connect failure; it never invents a connection.
 */
#ifndef VB_XR872_HW_VOICE_CONFIG_H
#define VB_XR872_HW_VOICE_CONFIG_H

#if __has_include("voice_local.h")
#include "voice_local.h"
#endif

#ifndef VB_VOICE_SSID
#define VB_VOICE_SSID ""
#endif
#ifndef VB_VOICE_PASS
#define VB_VOICE_PASS ""
#endif
#ifndef VB_VOICE_GATEWAY_URL
#define VB_VOICE_GATEWAY_URL "http://192.0.2.1:18082/voice-buddy"
#endif
#ifndef VB_VOICE_DEVICE_ID
#define VB_VOICE_DEVICE_ID "xr872-voice-0001"
#endif
#ifndef VB_VOICE_SESSION_ID
#define VB_VOICE_SESSION_ID "xr872-voice-s1"
#endif
#ifndef VB_VOICE_DEVICE_TOKEN
#define VB_VOICE_DEVICE_TOKEN ""
#endif
#ifndef VB_VOICE_SERVER_NAME
#define VB_VOICE_SERVER_NAME NULL
#endif
#ifndef VB_VOICE_TARGET_ANSWERS
#define VB_VOICE_TARGET_ANSWERS 0u      /* run until reset/power loss */
#endif
#ifndef VB_VOICE_CANCEL_EVERY
#define VB_VOICE_CANCEL_EVERY 0u
#endif
#ifndef VB_VOICE_SAMPLE_RATE
#define VB_VOICE_SAMPLE_RATE 16000u
#endif
#ifndef VB_VOICE_VAD_RMS
#define VB_VOICE_VAD_RMS 500u
#endif
#ifndef VB_VOICE_MAX_FRAMES
#define VB_VOICE_MAX_FRAMES 800u        /* 8 s P0 cap */
#endif
#ifndef VB_VOICE_TRIGGER_GAP_MS
#define VB_VOICE_TRIGGER_GAP_MS 10u
#endif
#ifndef VB_VOICE_TIMEOUT_MS
#define VB_VOICE_TIMEOUT_MS 8000u
#endif
#ifndef VB_VOICE_MAX_RUN_MS
#define VB_VOICE_MAX_RUN_MS 0xffffffffu /* hardware: loop until reset */
#endif
#ifndef VB_VOICE_IDLE_SLEEP_MS
#define VB_VOICE_IDLE_SLEEP_MS 0u   /* 0 = idle sleep disabled; QEMU 100-round runs keep it 0 */
#endif
#ifndef VB_VOICE_WS_REPLY_TIMEOUT_MS
#define VB_VOICE_WS_REPLY_TIMEOUT_MS 20000u /* utterance_end -> tts_end budget (WS) */
#endif
#ifndef VB_VOICE_NTP_SERVER
#define VB_VOICE_NTP_SERVER NULL
#endif

#endif /* VB_XR872_HW_VOICE_CONFIG_H */
