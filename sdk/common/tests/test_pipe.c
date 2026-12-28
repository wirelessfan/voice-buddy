#include <stdio.h>
#include <string.h>

#include "vb_pipe.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL:%d: %s\n", __LINE__, #x); return 1; } } while (0)

typedef struct stream_capture {
    uint32_t chunks;
    uint32_t total_bytes;
    uint32_t total_samples;
    uint8_t saw_first;
    uint8_t saw_last;
} stream_capture_t;

static int on_stream_chunk(void *ctx, const uint8_t *data, uint16_t len,
                           uint16_t samples, uint8_t flags)
{
    stream_capture_t *cap = (stream_capture_t *)ctx;
    (void)data;
    if (flags & VB_PIPE_CHUNK_FLAG_FIRST) {
        if (cap->chunks != 0u) return VB_ERR_STATE;
        cap->saw_first = 1u;
    }
    if (flags & VB_PIPE_CHUNK_FLAG_LAST) cap->saw_last = 1u;
    cap->chunks++;
    cap->total_bytes += len;
    cap->total_samples += samples;
    return VB_OK;
}

int main(void)
{
    vb_vad_cfg_t cfg = {16000u, 500u, 2u, 2u, 100u};
    vb_pipe_t pipe;
    vb_pipe_result_t result;
    int16_t voice[160];
    int16_t quiet[160] = {0};
    static uint8_t output[64000];
    uint16_t i;

    for (i = 0u; i < 160u; i++) voice[i] = 2000;
    CHECK(vb_pipe_init(&pipe, &cfg, output, sizeof(output)) == VB_OK);
    CHECK(vb_pipe_start(&pipe) == VB_OK);
    CHECK(vb_pipe_process(&pipe, voice, 160u) == VB_OK);
    CHECK(pipe.started == 0u);
    CHECK(vb_pipe_process(&pipe, voice, 160u) == VB_OK);
    CHECK(pipe.started == 1u);
    CHECK(vb_pipe_process(&pipe, quiet, 160u) == VB_OK);
    CHECK(vb_pipe_process(&pipe, quiet, 160u) == VB_OK);
    CHECK(vb_pipe_result(&pipe, &result) == VB_OK);
    CHECK(result.sample_rate == 16000u);
    CHECK(result.sample_count == 320u); /* both trailing silent frames were trimmed */
    CHECK(result.payload_bytes == 160u);
    CHECK(result.duration_ms == 20u);
    CHECK(vb_pipe_process(&pipe, voice, 160u) == VB_ERR_STATE);

    cfg.max_frames = 800u;
    CHECK(vb_pipe_init(&pipe, &cfg, output, sizeof(output)) == VB_OK);
    CHECK(vb_pipe_start(&pipe) == VB_OK);
    for (i = 0u; i < 800u; i++)
        CHECK(vb_pipe_process(&pipe, voice, 160u) == VB_OK);
    CHECK(vb_pipe_result(&pipe, &result) == VB_OK);
    CHECK(result.sample_count == 128000u);
    CHECK(result.payload_bytes == 64000u && result.duration_ms == 8000u);

    /* 8 kHz full 8 s (800 frames = 64000 samples / 32000 ADPCM bytes) */
    {
        vb_vad_cfg_t cfg8k = {8000u, 500u, 2u, 2u, VB_VAD_MAX_FRAMES};
        CHECK(vb_pipe_init(&pipe, &cfg8k, output, sizeof(output)) == VB_OK);
        CHECK(vb_pipe_start(&pipe) == VB_OK);
        for (i = 0u; i < VB_VAD_MAX_FRAMES; i++)
            CHECK(vb_pipe_process(&pipe, voice, 80u) == VB_OK);
        CHECK(vb_pipe_result(&pipe, &result) == VB_OK);
        CHECK(result.sample_rate == 8000u);
        CHECK(result.sample_count == 64000u);
        CHECK(result.payload_bytes == 32000u && result.duration_ms == 8000u);

        cfg8k.max_frames = VB_VAD_MAX_FRAMES + 1u;
        CHECK(vb_pipe_init(&pipe, &cfg8k, output, sizeof(output)) == VB_ERR_INVALID_ARG);
    }
    cfg.max_frames = VB_VAD_MAX_FRAMES + 1u;
    CHECK(vb_pipe_init(&pipe, &cfg, output, sizeof(output)) == VB_ERR_INVALID_ARG);
    cfg.max_frames = VB_VAD_MAX_FRAMES;

    CHECK(vb_pipe_init(&pipe, &cfg, output, 1u) == VB_OK);
    CHECK(vb_pipe_start(&pipe) == VB_OK);
    CHECK(vb_pipe_process(&pipe, voice, 160u) == VB_OK);
    CHECK(vb_pipe_process(&pipe, voice, 160u) == VB_ERR_NO_MEM);
    CHECK(pipe.state == VB_PIPE_FAILED);

    /* Streaming chunk mode: 2 KB buffer handles 10.5 s (>8 s cap) in 200 ms chunks */
    {
        uint8_t small_buf[2048];
        stream_capture_t cap;
        memset(&cap, 0, sizeof(cap));
        CHECK(vb_pipe_init(&pipe, &cfg, small_buf, sizeof(small_buf)) == VB_OK);
        CHECK(vb_pipe_set_stream(&pipe, on_stream_chunk, &cap, 20u) == VB_OK);
        CHECK(vb_pipe_start(&pipe) == VB_OK);
        for (i = 0u; i < 1050u; i++) {
            CHECK(vb_pipe_process(&pipe, voice, 160u) == VB_OK);
        }
        CHECK(pipe.state == VB_PIPE_CAPTURING); /* did not stop at 8 s */
        CHECK(vb_pipe_process(&pipe, quiet, 160u) == VB_OK);
        CHECK(vb_pipe_process(&pipe, quiet, 160u) == VB_OK);
        CHECK(pipe.state == VB_PIPE_COMPLETE);
        CHECK(cap.saw_first == 1u && cap.saw_last == 1u);
        /* 1050 frames / 20 = 52 full chunks (1600 B each) + 1 last chunk (800 B) = 53 */
        CHECK(cap.chunks == 53u);
        CHECK(cap.total_samples == 1050u * 160u);
        CHECK(cap.total_bytes == 1050u * 80u);
    }

    printf("PASS: vb_pipe (10ms frames, onset/tail trim, 8s cap, overflow abort, 200ms stream mode)\n");
    return 0;
}
