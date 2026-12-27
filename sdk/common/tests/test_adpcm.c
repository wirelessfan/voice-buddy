#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vb_adpcm.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL:%d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void)
{
    const int16_t pcm[] = {0, 1000, -1000, 32767, -32768};
    uint8_t reference[3] = {0u, 0u, 0u};
    FILE *fixture;
    char line[128];
    uint32_t sample_count = 0u;
    int16_t decoded[5];
    uint8_t encoded[3];
    uint32_t bytes = 0u;
    vb_adpcm_state_t state;

    fixture = fopen("../../tests/fixtures/voice-p0/ima_vector.txt", "r");
    CHECK(fixture != NULL);
    while (fgets(line, sizeof(line), fixture) != NULL) {
        if (strncmp(line, "adpcm=", 6u) == 0) {
            unsigned int a, b, c;
            CHECK(sscanf(line + 6, "%2x%2x%2x", &a, &b, &c) == 3);
            reference[0] = (uint8_t)a;
            reference[1] = (uint8_t)b;
            reference[2] = (uint8_t)c;
        } else if (strncmp(line, "sample_count=", 13u) == 0) {
            sample_count = (uint32_t)strtoul(line + 13, NULL, 10);
        }
    }
    fclose(fixture);
    CHECK(sample_count == 5u);

    vb_adpcm_reset(&state);
    CHECK(vb_adpcm_encode(&state, pcm, 3u, encoded, sizeof(encoded), &bytes) == VB_OK);
    CHECK(bytes == 1u && encoded[0] == 0x07u);
    CHECK(vb_adpcm_encode(&state, pcm + 3, 2u, encoded + bytes,
                          sizeof(encoded) - bytes, &bytes) == VB_OK);
    CHECK(bytes == 1u);
    {
        uint32_t tail = 0u;
        CHECK(vb_adpcm_finish(&state, encoded + 2u, 1u, &tail) == VB_OK);
        CHECK(tail == 1u);
    }
    CHECK(memcmp(encoded, reference, sizeof(reference)) == 0);

    vb_adpcm_reset(&state);
    CHECK(vb_adpcm_decode(&state, reference, sizeof(reference), 5u,
                          decoded, 5u) == VB_OK);
    CHECK(decoded[0] == 0 && decoded[1] == 11 && decoded[2] == -19);
    CHECK(vb_adpcm_decode(&state, reference, sizeof(reference), 5u,
                          decoded, 4u) == VB_ERR_INVALID_ARG);
    printf("PASS: vb_adpcm (IMA nibble order, cross-frame state, odd padding)\n");
    return 0;
}
