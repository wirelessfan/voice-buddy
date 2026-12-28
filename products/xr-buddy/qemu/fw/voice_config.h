/* voice_config.h — voice app defaults for the QEMU regression (VB_APP=voice).
 *
 * The QEMU runner starts the local gateway (products/linux-buddy/vps-gateway)
 * on 127.0.0.1:18082 with VB_ASR_MODE=stub VB_MODEL_MODE=echo; the guest
 * reaches it as 10.0.2.2:18082 through QEMU user-mode networking. Overrides
 * come from the build command line (VB_VOICE_URL / VB_VOICE_TOKEN /
 * VB_VOICE_ROUNDS / VB_VOICE_CA_FILE), never from this file's defaults.
 */
#ifndef VB_XR872_VOICE_CONFIG_H
#define VB_XR872_VOICE_CONFIG_H

#ifndef VB_VOICE_SSID
#define VB_VOICE_SSID "voice-buddy-qemu"
#endif
#ifndef VB_VOICE_PASS
#define VB_VOICE_PASS ""
#endif
#ifndef VB_VOICE_GATEWAY_URL
#define VB_VOICE_GATEWAY_URL "http://10.0.2.2:18082"
#endif
#ifndef VB_VOICE_DEVICE_ID
#define VB_VOICE_DEVICE_ID "qemu-voice-0001"
#endif
#ifndef VB_VOICE_SESSION_ID
#define VB_VOICE_SESSION_ID "qemu-voice-s1"
#endif
#ifndef VB_VOICE_DEVICE_TOKEN
#define VB_VOICE_DEVICE_TOKEN ""
#endif
#ifndef VB_VOICE_SERVER_NAME
#define VB_VOICE_SERVER_NAME NULL   /* SNI/hostname override; NULL = URL host */
#endif
#ifndef VB_VOICE_TARGET_ANSWERS
#define VB_VOICE_TARGET_ANSWERS 100u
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
#define VB_VOICE_MAX_FRAMES 300u     /* 3 s cap: fixture speech is ~1.8 s */
#endif
#ifndef VB_VOICE_TRIGGER_GAP_MS
#define VB_VOICE_TRIGGER_GAP_MS 10u  /* free-running loop */
#endif
#ifndef VB_VOICE_TIMEOUT_MS
#define VB_VOICE_TIMEOUT_MS 4000u
#endif
#ifndef VB_VOICE_MAX_RUN_MS
#define VB_VOICE_MAX_RUN_MS 600000u  /* 10 min upper bound for the 100-round run */
#endif
#ifndef VB_VOICE_IDLE_SLEEP_MS
#define VB_VOICE_IDLE_SLEEP_MS 0u   /* 0 = idle sleep disabled; QEMU 100-round runs keep it 0 */
#endif
#ifndef VB_VOICE_WS_REPLY_TIMEOUT_MS
#define VB_VOICE_WS_REPLY_TIMEOUT_MS 20000u /* utterance_end -> tts_end budget (WS) */
#endif
#ifndef VB_VOICE_NTP_SERVER
#define VB_VOICE_NTP_SERVER NULL     /* default pool.ntp.org; QEMU sets it */
#endif

#endif /* VB_XR872_VOICE_CONFIG_H */
