#include <stdio.h>
#include <string.h>

#include "vb_ws.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL:%d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void)
{
    /* 1. RFC 6455 Section 1.3 official test vector */
    {
        char accept[VB_WS_ACCEPT_LEN + 1u];
        CHECK(vb_ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==", accept, sizeof(accept)) == VB_OK);
        CHECK(strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);
    }

    /* 2. Handshake request build & 101 response parse (including coalesced WS frame) */
    {
        char req[512];
        uint16_t req_len = 0u;
        const char *key = "dGhlIHNhbXBsZSBub25jZQ==";
        const char *resp =
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: keep-alive, Upgrade\r\n"
            "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n"
            "EXTRA";
        uint16_t consumed = 0u;

        CHECK(vb_ws_build_handshake("gw.example.com", 18082u, 0, "/v1/ws",
                                    "tok123", key, req, sizeof(req), &req_len) == VB_OK);
        CHECK(strstr(req, "GET /v1/ws HTTP/1.1\r\n") != NULL);
        CHECK(strstr(req, "Host: gw.example.com:18082\r\n") != NULL);
        CHECK(strstr(req, "Authorization: Bearer tok123\r\n") != NULL);

        /* Partial response -> VB_ERR_NOT_READY */
        CHECK(vb_ws_parse_handshake_resp(resp, 40u, key, &consumed) == VB_ERR_NOT_READY);

        /* Complete response -> VB_OK, consumed stops right before "EXTRA" */
        CHECK(vb_ws_parse_handshake_resp(resp, (uint16_t)strlen(resp), key, &consumed) == VB_OK);
        CHECK(strcmp(resp + consumed, "EXTRA") == 0);

        /* Bad accept key -> VB_ERR_IO */
        CHECK(vb_ws_parse_handshake_resp(resp, (uint16_t)strlen(resp),
                                         "AAAAAAAAAAAAAAAAAAAAAA==", &consumed) == VB_ERR_IO);
    }

    /* 3. Frame encode/decode: small masked text, 16-bit extended binary, partial read */
    {
        static uint8_t wire[2048];
        uint32_t wire_len = 0u;
        uint32_t consumed = 0u;
        vb_ws_frame_t frame;
        const uint8_t mask[4] = {0x37u, 0xFAu, 0x21u, 0x3Du};
        const char *msg = "hello world!";
        uint8_t big[1608];
        uint32_t i;

        /* Masked text frame */
        CHECK(vb_ws_encode_frame(VB_WS_OPCODE_TEXT, (const uint8_t *)msg,
                                 (uint32_t)strlen(msg), mask,
                                 wire, sizeof(wire), &wire_len) == VB_OK);
        CHECK(wire_len == 2u + 4u + 12u);
        /* Partial buffer -> VB_ERR_NOT_READY */
        CHECK(vb_ws_decode_frame(wire, wire_len - 1u, &frame, &consumed) == VB_ERR_NOT_READY);
        CHECK(vb_ws_decode_frame(wire, wire_len, &frame, &consumed) == VB_OK);
        CHECK(consumed == wire_len);
        CHECK(frame.fin == 1u && frame.opcode == VB_WS_OPCODE_TEXT && frame.masked == 1u);
        CHECK(frame.payload_len == 12u && memcmp(frame.payload, msg, 12u) == 0);

        /* Unmasked 1608-byte binary frame (16-bit extended length) */
        for (i = 0u; i < sizeof(big); i++) big[i] = (uint8_t)(i * 3u + 7u);
        CHECK(vb_ws_encode_frame(VB_WS_OPCODE_BINARY, big, sizeof(big), NULL,
                                 wire, sizeof(wire), &wire_len) == VB_OK);
        CHECK(wire_len == 4u + sizeof(big));
        CHECK(vb_ws_decode_frame(wire, wire_len, &frame, &consumed) == VB_OK);
        CHECK(consumed == wire_len && frame.opcode == VB_WS_OPCODE_BINARY);
        CHECK(frame.payload_len == sizeof(big) && memcmp(frame.payload, big, sizeof(big)) == 0);
    }

    /* 4. 8-byte little-endian binary audio header */
    {
        vb_ws_audio_hdr_t in = {
            VB_WS_AUDIO_TYPE_UPLINK,
            VB_WS_AUDIO_FLAG_FIRST,
            0x0102u,
            0x0304u,
            1600u
        };
        vb_ws_audio_hdr_t out;
        uint8_t raw[VB_WS_AUDIO_HDR_LEN];

        CHECK(vb_ws_audio_hdr_encode(&in, raw) == VB_OK);
        CHECK(raw[0] == 0x01u && raw[1] == 0x01u);
        CHECK(raw[2] == 0x02u && raw[3] == 0x01u); /* little-endian turn_id */
        CHECK(raw[4] == 0x04u && raw[5] == 0x03u); /* little-endian seq */
        CHECK(raw[6] == 0x40u && raw[7] == 0x06u); /* 1600 = 0x0640 */

        CHECK(vb_ws_audio_hdr_decode(raw, &out) == VB_OK);
        CHECK(out.frame_type == in.frame_type && out.flags == in.flags &&
              out.turn_id == in.turn_id && out.seq == in.seq &&
              out.payload_len == in.payload_len);
    }

    printf("PASS: vb_ws (RFC 6455 SHA-1/Accept, handshake, masked/extended frames, 8B audio hdr)\n");
    return 0;
}
