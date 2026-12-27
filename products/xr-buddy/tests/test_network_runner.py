import argparse
import json
from pathlib import Path
import runpy
import socketserver
import threading
import unittest

runner = runpy.run_path(str(Path(__file__).resolve().parents[1] / "qemu/run-network.py"))


class NetworkRunnerTest(unittest.TestCase):
    def args(self, **kwargs):
        values = dict(qemu="qemu-system-arm", rom="test-rom.bin", firmware="test.axf",
                      network="user", net_options="")
        values.update(kwargs)
        return argparse.Namespace(**values)

    def test_default_connects_guest_nic_to_real_user_network(self):
        cmd = runner["command"](self.args(), 12345)
        self.assertEqual(cmd[cmd.index("-netdev") + 1], "user,id=net0")
        self.assertIn("xr872-wific,id=vbwifi,netdev=net0", cmd)
        self.assertNotIn("mock_ai.py", " ".join(cmd))
        self.assertIn("tcp:127.0.0.1:12345,server=on,wait=off", cmd)

    def test_explicit_tap_does_not_fall_back_to_nat(self):
        cmd = runner["command"](self.args(network="tap", net_options="ifname=tap0,script=no"), 12345)
        self.assertEqual(cmd[cmd.index("-netdev") + 1], "tap,id=net0,ifname=tap0,script=no")

    def test_netdev_identifier_cannot_be_overridden(self):
        with self.assertRaises(ValueError):
            runner["command"](self.args(net_options="id=wrong"), 1)

    def test_qmp_ignores_events_and_matches_command_ids(self):
        seen = []

        class Handler(socketserver.StreamRequestHandler):
            def handle(self):
                self.wfile.write(b'{"QMP":{"version":{}}}\r\n')
                self.wfile.flush()
                for line in self.rfile:
                    message = json.loads(line)
                    seen.append(message)
                    self.wfile.write(b'{"event":"NIC_RX_FILTER_CHANGED"}\r\n')
                    self.wfile.write(b'{"return":{},"id":99999}\r\n')
                    self.wfile.write(json.dumps({"return": {}, "id": message["id"]}).encode() + b'\r\n')
                    self.wfile.flush()

        with socketserver.TCPServer(("127.0.0.1", 0), Handler) as server:
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            qmp = runner["QMP"](server.server_address[1])
            try:
                qmp.link(False)
                qmp.link(True)
            finally:
                qmp.close()
                server.shutdown()
                thread.join()
        self.assertEqual([x["execute"] for x in seen], ["qmp_capabilities", "set_link", "set_link"])
        self.assertEqual(seen[1]["arguments"], {"name": "vbwifi", "up": False})
        self.assertEqual(seen[2]["arguments"], {"name": "vbwifi", "up": True})


if __name__ == "__main__":
    unittest.main()
