/* host_defaults.h — host-buddy 的默认音频参数（M1 起统一 16 kHz / 10 ms 帧） */
#ifndef HOST_DEFAULTS_H
#define HOST_DEFAULTS_H

#define VB_HOST_SAMPLE_RATE 16000u
#define VB_HOST_FRAME_MS 10u
#define VB_HOST_FRAME_SAMPLES 160u /* 10 ms @ 16 kHz 单声道 int16 */
#define VB_HOST_AEC_TAPS 64u
#define VB_HOST_ROOM_TAPS 32u

#endif /* HOST_DEFAULTS_H */
