import base64
import contextlib
import http.client
import json
from pathlib import Path
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest


FIXTURE = sys.argv.pop(1)
HOST = "127.0.0.1"
GRPC_SERVICE = "/openpressod.OpenpressoDaemon/"


def frame(payload, flags=0):
    return struct.pack(">BI", flags, len(payload)) + payload


REQUEST = frame(b"")
OK = frame(b"grpc-status: 0\r\n", flags=128)
METRICS_REQUEST = frame(b"\x0a\x02\x08\x02")  # Sample once every two seconds.


def unused_port():
    with socket.socket() as sock:
        sock.bind((HOST, 0))
        return sock.getsockname()[1]


class HttpServerTest(unittest.TestCase):
    def setUp(self):
        # Keep the Unix socket path short enough for sockaddr_un.
        self.temp = tempfile.TemporaryDirectory(prefix="openpressod-http-", dir="/tmp")
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.socket_path = self.directory / "native.sock"
        self.assets = self.directory / "web"
        self.port = unused_port()

    def config(self, *, http_enable=True, **overrides):
        values = {
            "socket_enable": False,
            "socket_path": str(self.socket_path),
            "http_bind_address": f"{HOST}:{self.port}",
            "ui_assets_folder": str(self.assets),
        }
        if http_enable is not None:
            values["http_enable"] = http_enable
        values.update(overrides)
        path = self.directory / "openpressod.conf"
        path.write_text("[service]\n" + "".join(f"{key} = {json.dumps(value)}\n" for key, value in values.items()))
        return path

    @contextlib.contextmanager
    def server(self, **overrides):
        process = subprocess.Popen(
            [FIXTURE, self.config(**overrides)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            bufsize=0,
        )
        try:
            readable, _, _ = select.select([process.stdout], [], [], 5)
            if not readable or process.stdout.readline() != b"ready\n":
                process.kill()
                _, errors = process.communicate()
                self.fail(f"Service failed to start: {errors.decode()}")
            yield process
            _, errors = process.communicate(b"\n", timeout=5)
            self.assertEqual(process.returncode, 0, errors.decode())
        finally:
            if process.poll() is None:
                process.kill()
                process.communicate()

    def request(self, method, path, *, body=None, headers=None):
        with contextlib.closing(http.client.HTTPConnection(HOST, self.port, timeout=5)) as connection:
            connection.request(method, path, body=body, headers=headers or {})
            response = connection.getresponse()
            return response.status, {name.lower(): value for name, value in response.getheaders()}, response.read()

    def grpc_web(self, method, content_type, body):
        return self.request("POST", GRPC_SERVICE + method, body=body, headers={"Content-Type": content_type})

    def read_event(self, response):
        header = response.read(5)
        self.assertEqual(len(header), 5, "Event stream closed")
        flags, size = struct.unpack(">BI", header)
        self.assertEqual(flags, 0)
        event = response.read(size)
        self.assertEqual(len(event), size)
        return event

    @contextlib.contextmanager
    def events_stream(self):
        with contextlib.closing(http.client.HTTPConnection(HOST, self.port, timeout=5)) as connection:
            connection.request("POST", GRPC_SERVICE + "events", body=REQUEST,
                               headers={"Content-Type": "application/grpc-web+proto"})
            with connection.getresponse() as response:
                self.assertEqual(response.status, 200)
                # Power, brew, steam, heater, active profile, and user settings.
                for tag in (0x0A, 0x32, 0x1A, 0x3A, 0x2A, 0x22):
                    self.assertTrue(self.read_event(response).startswith(bytes([tag])))
                self.assertEqual(self.read_event(response), b"\x42\x00")  # Profiles generation 0
                self.assertEqual(self.read_event(response), b"\x4a\x02\x08\x01")  # History generation 1
                yield connection, response

    def wait_for_event_stream_release(self, process):
        deadline = time.monotonic() + 5
        while select.select([process.stderr], [], [], max(0, deadline - time.monotonic()))[0]:
            line = process.stderr.readline()
            if not line:
                break
            if b"Events stream released" in line:
                return
        self.fail("The backend did not release the disconnected event stream while it was idle")

    def assert_unix_listening(self):
        with socket.socket(socket.AF_UNIX) as sock:
            sock.settimeout(5)
            sock.connect(str(self.socket_path))

    def test_http_only_unary_binary_and_stream_text(self):
        with self.server():
            self.assertFalse(self.socket_path.exists())
            profile = frame(b"\x0a\x04Test")
            status, headers, body = self.grpc_web("addPersistentBrewProfile", "application/grpc-web+proto", profile)
            self.assertEqual(status, 200)
            self.assertEqual(headers["content-type"], "application/grpc-web+proto")
            self.assertEqual(body, frame(b"\x08\x01") + OK)

            brew_id = base64.b64encode(frame(b"\x08\x01"))
            status, headers, body = self.grpc_web("getBrewHistoryEntry", "application/grpc-web-text+proto", brew_id)
            self.assertEqual(status, 200)
            self.assertEqual(headers["content-type"], "application/grpc-web-text+proto")
            flags, size = struct.unpack(">BI", base64.b64decode(body[:8])[:5])
            self.assertEqual(flags, 0)
            start_size = (5 + size + 2) // 3 * 4
            start = base64.b64decode(body[:start_size], validate=True)
            self.assertEqual(len(start), 5 + size)
            self.assertEqual(start[5], 0x0A)  # BrewHistoryStart
            stop = base64.b64encode(frame(b"\x1a\x02\x08\x01"))  # BrewHistoryStop, generation 1
            self.assertEqual(body[start_size:], stop + base64.b64encode(OK))
            self.assertEqual(self.request("GET", "/")[0], 404)

    def test_native_only_with_http_disabled_by_default(self):
        tcp_port = unused_port()
        while tcp_port == self.port:
            tcp_port = unused_port()
        with self.server(socket_enable=True, http_enable=None, tcp_enable=True, tcp_bind_address=f"{HOST}:{tcp_port}"):
            self.assert_unix_listening()
            with socket.create_connection((HOST, tcp_port), timeout=5):
                pass
            with self.assertRaises(ConnectionRefusedError):
                self.request("GET", "/")

    def test_combined_and_all_disabled(self):
        with self.server(socket_enable=True, http_bind_address=f"{HOST}:00{self.port}"):
            self.assert_unix_listening()
            self.assertEqual(self.grpc_web("getPowerState", "application/grpc-web+proto", REQUEST)[2], REQUEST + OK)

        with self.server(http_enable=False, ui_enable=True, http_bind_address="invalid"):
            self.assertFalse(self.socket_path.exists())
            with self.assertRaises(ConnectionRefusedError):
                self.request("GET", "/")

    def test_invalid_or_occupied_http_address(self):
        for address in ("invalid", "localhost:80", "::1:80", "[::1]:80", "127.0.0.1", "127.0.0.1:0",
                        "127.0.0.1:65536", "127.0.0.1:8080x"):
            with self.subTest(address=address):
                process = subprocess.run(
                    [FIXTURE, self.config(http_bind_address=address)], input=b"", capture_output=True, timeout=5
                )
                self.assertEqual(process.returncode, 1)
                self.assertIn(b"Invalid http binding port", process.stderr)

        invalid_address = "256.0.0.1:8080"
        process = subprocess.run([FIXTURE, self.config(http_bind_address=invalid_address)],
                                 input=b"", capture_output=True, timeout=5)
        self.assertEqual(process.returncode, 1)
        self.assertIn(f"Failed to start HTTP server on {invalid_address}".encode(), process.stderr)

        with socket.socket() as occupied:
            occupied.bind((HOST, 0))
            occupied.listen()
            address = f"{HOST}:{occupied.getsockname()[1]}"
            process = subprocess.run([FIXTURE, self.config(socket_enable=True, http_bind_address=address)],
                                     input=b"", capture_output=True, timeout=5)
            self.assertEqual(process.returncode, 1)
            self.assertIn(f"Failed to start HTTP server on {address}".encode(), process.stderr)
            self.assertFalse(self.socket_path.exists())

    def test_enabled_ui_requires_valid_root(self):
        regular_file = self.directory / "file.html"
        regular_file.touch()
        for root in ("", str(self.assets), str(regular_file)):
            with self.subTest(root=root):
                process = subprocess.run(
                    [FIXTURE, self.config(ui_enable=True, ui_assets_folder=root)], input=b"", capture_output=True, timeout=5
                )
                self.assertEqual(process.returncode, 1)
                self.assertIn(b"Invalid service.ui_assets_folder", process.stderr)

        with self.server(ui_enable=False, ui_assets_folder=""):
            self.assertEqual(self.request("GET", "/")[0], 404)

    def test_ui_root_is_canonicalized_at_startup(self):
        self.assets.mkdir()
        (self.assets / "index.html").write_bytes(b"original")
        replacement = self.directory / "replacement"
        replacement.mkdir()
        (replacement / "index.html").write_bytes(b"replacement")
        root_link = self.directory / "current"
        root_link.symlink_to(self.assets, target_is_directory=True)

        with self.server(ui_enable=True, ui_assets_folder=str(root_link)):
            self.assertEqual(self.request("GET", "/")[2], b"original")
            root_link.unlink()
            root_link.symlink_to(replacement, target_is_directory=True)
            self.assertEqual(self.request("GET", "/")[2], b"original")

    def test_ui_assets(self):
        assets = self.assets / "assets"
        assets.mkdir(parents=True)
        (self.assets / "index.html").write_bytes(b"<h1>OpenPresso</h1>")
        (assets / "app script.js").write_bytes(b"export {};")
        (assets / "app+script.js").write_bytes(b"export const plus = 1;")
        (assets / "app\\script.js").write_bytes(b"export const backslash = 1;")
        (assets / "café.js").write_bytes(b"export {};")
        (assets / "app.css").write_bytes(b"")
        (assets / "icon.svg").write_bytes(b"<svg/>")
        (assets / "inside.svg").symlink_to("icon.svg")
        sibling = self.directory / "web-other"
        sibling.mkdir()
        outside = sibling / "outside.html"
        outside.write_bytes(b"outside the document root")
        (self.assets / "outside.html").symlink_to(outside)
        (self.assets / "other").symlink_to(sibling, target_is_directory=True)

        with self.server(ui_enable=True):
            self.assertEqual(self.grpc_web("getPowerState", "application/grpc-web+proto", REQUEST)[2], REQUEST + OK)
            for path, mime, expected in (
                ("/", "text/html; charset=utf-8", b"<h1>OpenPresso</h1>"),
                ("/assets/app%20script.js?v=2", "text/javascript; charset=utf-8", b"export {};"),
                ("/assets/app+script.js", "text/javascript; charset=utf-8", b"export const plus = 1;"),
                ("/assets/app%2Bscript.js", "text/javascript; charset=utf-8", b"export const plus = 1;"),
                ("/assets/app%5Cscript.js", "text/javascript; charset=utf-8", b"export const backslash = 1;"),
                ("/assets/caf%C3%A9.js", "text/javascript; charset=utf-8", b"export {};"),
                ("/assets/app.css", "text/css; charset=utf-8", b""),
                ("/assets/inside.svg", "image/svg+xml", b"<svg/>"),
            ):
                with self.subTest(path=path):
                    status, headers, body = self.request("GET", path)
                    self.assertEqual((status, headers["content-type"], body), (200, mime, expected))
                    self.assertTrue(headers["date"].endswith(" GMT"))
                    status, headers, body = self.request("HEAD", path)
                    self.assertEqual((status, headers["content-type"], headers["content-length"], body),
                                     (200, mime, str(len(expected)), b""))
                    self.assertTrue(headers["date"].endswith(" GMT"))

            for path in ("/missing", "/assets", "/../web-other/outside.html", "/%2e%2e%2fweb-other/outside.html",
                         "/assets/../index.html", "/assets/%2e%2e/index.html", "/outside.html", "/other/outside.html"):
                self.assertEqual(self.request("GET", path)[0], 404, path)
            for path in ("/bad%2", "/bad%E2%82"):
                with self.assertRaises(http.client.RemoteDisconnected):
                    self.request("GET", path)
            self.assertEqual(self.request("GET", "/bad%00")[0], 400)
            self.assertEqual(self.request("GET", "/bad%1F")[0], 400)
            self.assertEqual(self.request("GET", "/bad%7F")[0], 400)
            self.assertEqual(self.request("POST", "/index.html")[0], 404)
            self.assertEqual(self.request("GET", GRPC_SERVICE + "getPowerState")[0], 404)

        with self.server(ui_enable=False):
            self.assertEqual(self.request("GET", "/")[0], 404)
            with self.assertRaises(http.client.RemoteDisconnected):
                self.request("GET", "/bad%2")

    def test_idle_event_stream_is_released_after_disconnect(self):
        with self.server() as process, self.events_stream() as (_, remaining):
            for reset in (False, True):
                with self.events_stream() as (connection, _):
                    if reset:
                        connection.sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
                self.wait_for_event_stream_release(process)

            # Emit the first new event only after both disconnected streams have been released.
            status, _, body = self.grpc_web("setSteamModeState", "application/grpc-web+proto", frame(b"\x08\x01"))
            self.assertEqual((status, body), (200, REQUEST + OK))
            self.assertEqual(self.read_event(remaining), b"\x1a\x02\x08\x01")

    def test_shutdown_cancels_an_active_stream(self):
        with contextlib.closing(http.client.HTTPConnection(HOST, self.port, timeout=5)) as connection:
            with self.server():
                connection.request("POST", GRPC_SERVICE + "metrics", body=METRICS_REQUEST,
                                   headers={"Content-Type": "application/grpc-web+proto"})
                response = connection.getresponse()
                self.assertEqual(response.status, 200)
                self.assertEqual(response.getheader("Content-Type"), "application/grpc-web+proto")
                flags, size = struct.unpack(">BI", response.read(5))
                self.assertEqual(flags, 0)
                self.assertEqual(len(response.read(size)), size)


if __name__ == "__main__":
    unittest.main()
