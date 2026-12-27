import json
import struct
import threading
import unittest
import urllib.error
import urllib.request
from http.server import ThreadingHTTPServer
from pathlib import Path
from unittest.mock import patch

import voice_gateway


class GatewayAnswerContractTest(unittest.TestCase):
    def test_default_chinese_answer_fits_device_decoder(self):
        answer = voice_gateway.short_text("你" * 96)
        self.assertEqual(answer, "你" * 96)
        self.assertEqual(len(answer.encode("utf-8")), 288)

    def test_configured_answer_never_exceeds_device_byte_limit(self):
        with patch.dict("os.environ", {"VB_ANSWER_MAX_CHARS": "192"}):
            answer = voice_gateway.short_text("你" * 192)
        self.assertLessEqual(len(answer.encode("utf-8")), 384)
        self.assertEqual(answer.encode("utf-8").decode("utf-8"), answer)


class GatewayAudioHttpTest(unittest.TestCase):
    def setUp(self):
        self.env = patch.dict("os.environ", {"VB_DEVICE_TOKEN": "test-token", "VB_ASR_MODE": "stub"})
        self.env.start()
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), voice_gateway.Handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.url = "http://127.0.0.1:%d/v1/audio" % self.server.server_port

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=2)
        self.env.stop()

    def post_audio(self, sample_rate, profile, payload=b"\x07\xf7\xf0", sample_count=5,
                   token="test-token", seq=7):
        body = payload
        headers = {
            "Authorization": "Bearer " + token,
            "Content-Type": "audio/x-ima-adpcm",
            "Content-Length": str(len(body)),
            "Connection": "close",
            "X-VB-Version": "1",
            "X-VB-Device-Id": "device-test",
            "X-VB-Session-Id": "session-test",
            "X-VB-Seq": str(seq),
            "X-VB-Codec": "ima_adpcm",
            "X-VB-Profile": profile,
            "X-VB-Sample-Rate": str(sample_rate),
            "X-VB-Channels": "1",
            "X-VB-Duration-Ms": str(voice_gateway.sample_duration_ms(sample_count, sample_rate)),
            "X-VB-Sample-Count": str(sample_count),
        }
        request = urllib.request.Request(self.url, data=body, method="POST", headers=headers)
        try:
            with urllib.request.urlopen(request, timeout=3) as response:
                return response.status, json.loads(response.read().decode("utf-8"))
        except urllib.error.HTTPError as error:
            return error.code, json.loads(error.read().decode("utf-8"))

    def test_shared_adpcm_fixture_decodes_to_reference_samples(self):
        fixture_path = Path(__file__).resolve().parents[3] / "tests" / "fixtures" / "voice-p0" / "ima_vector.txt"
        values = dict(line.split("=", 1) for line in fixture_path.read_text(encoding="utf-8").splitlines()
                      if "=" in line)
        samples = voice_gateway.decode_ima_adpcm(bytes.fromhex(values["adpcm"]),
                                                  int(values["sample_count"]))
        self.assertEqual(samples, [0, 11, -19, 44, -92])

    def test_shared_voice_result_fixture(self):
        fixture_path = Path(__file__).resolve().parents[3] / "tests" / "fixtures" / "voice-p0" / "voice_result.json"
        fixture = json.loads(fixture_path.read_text(encoding="utf-8"))
        self.assertEqual(fixture["type"], "voice_result")
        self.assertEqual(fixture["seq"], 8)
        self.assertLessEqual(len(fixture["transcript"].encode("utf-8")), 384)
        self.assertLessEqual(len(fixture["answer"].encode("utf-8")), 384)

    def test_8k_and_16k_use_stub_asr_and_return_voice_result(self):
        observed = []

        def transcribe(pcm16, rate, channels, request_context):
            samples = list(struct.unpack("<%dh" % (len(pcm16) // 2), pcm16))
            observed.append((samples, rate))
            return "今天天气怎么样", "stub-contract", 1

        with patch.object(voice_gateway, "transcribe", side_effect=transcribe), \
             patch.object(voice_gateway, "model_answer", return_value="我可以帮你看看。"):
            for rate, profile in ((8000, "low_cost"), (16000, "standard")):
                status, result = self.post_audio(rate, profile)
                self.assertEqual(status, 200)
                self.assertEqual(result["type"], "voice_result")
                self.assertEqual(result["session_id"], "session-test")
                self.assertEqual(result["seq"], 7)
                self.assertEqual(result["transcript"], "今天天气怎么样")
        self.assertEqual(observed, [([0, 11, -19, 44, -92], 8000),
                                    ([0, 11, -19, 44, -92], 16000)])

    def test_100_sequential_audio_mock_rounds_preserve_sequence(self):
        with patch.object(voice_gateway, "transcribe", return_value=("你好", "stub-contract", 1)), \
             patch.object(voice_gateway, "model_answer", return_value="我在听。"):
            for seq in range(1, 101):
                status, result = self.post_audio(8000, "low_cost", seq=seq)
                self.assertEqual(status, 200)
                self.assertEqual(result["session_id"], "session-test")
                self.assertEqual(result["seq"], seq)
                self.assertEqual(result["type"], "voice_result")

    def test_rejects_unauthorized_and_bad_sample_count(self):
        status, result = self.post_audio(8000, "low_cost", token="wrong")
        self.assertEqual((status, result["error"]), (401, "unauthorized"))
        status, result = self.post_audio(8000, "low_cost", sample_count=8)
        self.assertEqual((status, result["error"]), (400, "bad_audio_request"))


if __name__ == "__main__":
    unittest.main()
