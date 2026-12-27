#include <stdio.h>
#include <string.h>

#include "vb_pipe.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL:%d: %s\n", __LINE__, #x); return 1; } } while (0)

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

    CHECK(vb_pipe_init(&pipe, &cfg, output, 1u) == VB_OK);
    CHECK(vb_pipe_start(&pipe) == VB_OK);
    CHECK(vb_pipe_process(&pipe, voice, 160u) == VB_OK);
    CHECK(vb_pipe_process(&pipe, voice, 160u) == VB_ERR_NO_MEM);
    CHECK(pipe.state == VB_PIPE_FAILED);
    printf("PASS: vb_pipe (10ms frames, onset/tail trim, 8s cap, overflow abort)\n");
    return 0;
}
