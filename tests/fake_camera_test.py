"""Runs the tool against a fake camera that replays X-T100 replies."""

import os
import pathlib
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request

DATA = pathlib.Path(__file__).parent / "data"
CONTROL, EVENTS, STREAM = 55740, 55741, 55742
JPEG = b"\xff\xd8" + bytes(range(256)) * 40 + b"\xff\xd9"  # opaque to the tool
CAPABILITIES = bytes.fromhex((DATA / "x-t100-capabilities.hex").read_text())
STATUS = bytes.fromhex((DATA / "x-t100-status.hex").read_text())
THIRDS = range(-15, 16)


class FakeCamera:
    def __init__(self):
        self.status = bytearray(STATUS)
        self.exposure = -2  # in thirds, as recorded
        self.requests = []
        self.events = None
        self.connections = 0
        for port, handler in (
            (CONTROL, self.control),
            (EVENTS, self.accept_events),
            (STREAM, self.stream),
        ):
            server = socket.create_server(("127.0.0.1", port))
            threading.Thread(target=self.serve, args=(server, handler), daemon=True).start()

    @staticmethod
    def serve(server, handler):
        while True:
            connection, _ = server.accept()
            try:
                handler(connection)
            except OSError:
                pass

    @staticmethod
    def send(connection, payload):
        connection.sendall(struct.pack("<I", len(payload) + 4) + payload)

    @staticmethod
    def receive(connection):
        prefix = connection.recv(4, socket.MSG_WAITALL)
        if len(prefix) < 4:
            return None
        return connection.recv(struct.unpack("<I", prefix)[0] - 4, socket.MSG_WAITALL)

    def set_property(self, code, value):
        for offset in range(10, len(self.status), 6):
            if struct.unpack_from("<H", self.status, offset)[0] == code:
                struct.pack_into("<I", self.status, offset + 2, value & 0xFFFFFFFF)

    def accept_events(self, connection):
        self.events = connection

    def stream(self, connection):
        with connection:
            number = 0
            while True:
                self.send(connection, struct.pack("<II", 0, number) + bytes(6) + JPEG)
                number += 1
                time.sleep(0.02)

    def control(self, connection):
        self.connections += 1
        with connection:
            self.receive(connection)  # hello
            if self.connections == 1:  # the user has not confirmed the client yet
                self.send(connection, struct.pack("<II", 5, 0x2019))
                return
            self.send(connection, struct.pack("<I", 2) + bytes(60))
            code = None
            while (request := self.receive(connection)) is not None and len(request) >= 8:
                index, kind, number = struct.unpack_from("<HHI", request)
                payload = request[8:]
                self.requests.append((kind, payload))
                data = struct.pack("<HHI", 2, kind, number)
                if kind == 0x1016 and index == 1:
                    code = struct.unpack_from("<H", payload)[0]
                    continue
                if kind == 0x1016 and len(payload) == 4:
                    self.set_property(code, struct.unpack("<I", payload)[0])
                elif kind == 0x902E:
                    self.exposure += 1 if payload[0] else -1
                    assert self.exposure in THIRDS
                    self.set_property(0x5010, round(self.exposure * 1000 / 3))
                elif kind == 0x902B:
                    self.send(connection, data + CAPABILITIES[8:])
                elif kind == 0x1015:
                    is_status = payload[:2] == b"\x12\xd2"
                    self.send(connection, data + (bytes(self.status[8:]) if is_status else bytes(4)))
                elif kind == 0x100E:
                    self.send(self.events, b"event 1")
                    self.send(self.events, b"event 2")
                elif kind == 0x9022:
                    self.send(connection, data + JPEG)
                self.send(connection, struct.pack("<HHI", 3, 0x2001, number))
                if kind == 0x9022:
                    self.send(self.events, b"event 3")


def wait_until(condition, what, timeout=10):
    deadline = time.monotonic() + timeout
    while not condition():
        if time.monotonic() > deadline:
            raise AssertionError(f"timed out: {what}")
        time.sleep(0.05)


def main():
    tool = str(pathlib.Path(sys.argv[1]).resolve())
    camera = FakeCamera()
    with tempfile.TemporaryDirectory() as name:
        directory = pathlib.Path(name)
        output_path = directory / "output.txt"
        with output_path.open("wb") as output:
            process = subprocess.Popen(
                [tool],
                cwd=directory,
                stdin=subprocess.PIPE,
                stdout=output,
                stderr=subprocess.STDOUT,
                env={**os.environ, "FCWT_CAMERA_IP": "127.0.0.1"},
            )
            commands = (
                "info", "connect", "connect", "set_iso abc", "set_iso 800",
                "set_exposure_compensation 1", "shutter", "nonsense", "live",
            )  # fmt: skip
            process.stdin.write("".join(f"{c}\n" for c in commands).encode())
            process.stdin.flush()
            try:
                wait_until(lambda: b"live view: http" in output_path.read_bytes(), "live view")
                with urllib.request.urlopen("http://127.0.0.1:8899/stream", timeout=5) as stream:
                    assert stream.read(len(JPEG) * 3).count(JPEG) >= 1, "no intact frame"
                process.stdin.close()
                assert process.wait(20) == 0, f"exit code {process.returncode}"
            except BaseException:
                process.kill()
                print(output_path.read_text(errors="replace"))
                raise

        text = output_path.read_text()
        for expected in (
            "Not connected, use connect first",
            "Camera refused the registration",
            "Classic Chrome (11)",
            "Usage: set_iso <iso>",
            "ISO:    800",
            "Exposure Compensation: 1.0",
            "Unrecognized command: nonsense",
        ):
            assert expected in text, f"missing in output: {expected}\n{text}"
        assert (directory / "thumb.jpg").read_bytes() == JPEG, "thumbnail differs"

    kinds = [kind for kind, _ in camera.requests]
    assert kinds.count(0x902E) == 5, "steps from -0.7 to +1.0"
    assert kinds[-1] == 0x1003, "the tool has to say goodbye"
    print("all tests passed")


if __name__ == "__main__":
    main()
