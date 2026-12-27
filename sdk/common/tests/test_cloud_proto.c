#include <stdio.h>
#include <string.h>

#include "vb_cloud_proto.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL:%d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void)
{
    vb_cloud_chat_request_t req = {"xr-qemu", "session-1", 7u, "孩子说\"你好\"\n"};
    vb_cloud_chat_result_t result;
    vb_cloud_voice_result_t voice_result;
    char json[512];
    char long_response[512];
    uint16_t len = 0;
    FILE *fixture;
    size_t i;
    size_t voice_len;
    const char response[] =
        "{\"version\":1,\"type\":\"chat_result\","
        "\"session_id\":\"session-1\",\"seq\":7,"
        "\"answer\":\"你好呀，今天想聊什么？\"}";
    char voice_response[VB_CLOUD_VOICE_JSON_MAX];


    CHECK(vb_cloud_chat_build(&req, json, sizeof(json), &len) == VB_OK);
    CHECK(strstr(json, "\\\"你好\\\"") != NULL);
    CHECK(strstr(json, "\"seq\":7") != NULL);
    CHECK(vb_cloud_chat_parse_result(response, (uint16_t)strlen(response), &result) == VB_OK);
    CHECK(strcmp(result.session_id, "session-1") == 0);
    CHECK(result.seq == 7u);
    CHECK(strcmp(result.answer, "你好呀，今天想聊什么？") == 0);
    {
        size_t used = (size_t)snprintf(long_response, sizeof(long_response),
            "{\"version\":1,\"type\":\"chat_result\",\"session_id\":\"s\",\"seq\":1,\"answer\":\"");
        for (i = 0u; i < 96u; i++) {
            memcpy(long_response + used, "你", 3u);
            used += 3u;
        }
        memcpy(long_response + used, "\"}", 3u);
        used += 2u;
        CHECK(vb_cloud_chat_parse_result(long_response, (uint16_t)used, &result) == VB_OK);
        CHECK(strlen(result.answer) == 288u);
    }
    fixture = fopen("../../tests/fixtures/voice-p0/voice_result.json", "rb");
    CHECK(fixture != NULL);
    voice_len = fread(voice_response, 1u, sizeof(voice_response) - 1u, fixture);
    fclose(fixture);
    voice_response[voice_len] = '\0';
    CHECK(voice_len > 0u);
    CHECK(vb_cloud_voice_parse_result(voice_response, (uint16_t)voice_len,
          &voice_result) == VB_OK);
    CHECK(strcmp(voice_result.session_id, "session-1") == 0);
    CHECK(voice_result.seq == 8u);
    CHECK(strcmp(voice_result.transcript, "今天天气怎么样") == 0);
    CHECK(strcmp(voice_result.answer, "我可以帮你看看。") == 0);
    /* Standard JSON with spaces after colons (e.g. Python default json.dumps) */
    {
        const char spaced_voice[] =
            "{\n  \"version\": 1, \"type\": \"voice_result\",\n"
            "  \"session_id\": \"session-2\", \"seq\": 9,\n"
            "  \"transcript\": \"测试\", \"answer\": \"收到\"\n}";
        CHECK(vb_cloud_voice_parse_result(spaced_voice,
              (uint16_t)strlen(spaced_voice), &voice_result) == VB_OK);
        CHECK(strcmp(voice_result.session_id, "session-2") == 0);
        CHECK(voice_result.seq == 9u);
        CHECK(strcmp(voice_result.transcript, "测试") == 0);
        CHECK(strcmp(voice_result.answer, "收到") == 0);
    }
    CHECK(vb_cloud_chat_parse_result("{\"version\":2}", 15u, &result) != VB_OK);
    printf("PASS: vb_cloud_proto (request %u bytes, 96-CJK answer=288 bytes)\n", len);
    return 0;
}
