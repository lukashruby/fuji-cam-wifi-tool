"""A fake camera that replays replies recorded from an X-T100.

Run it directly to try the tool without a camera:
    python3 tests/fake_camera.py [picture.jpg]
    FCWT_CAMERA_IP=127.0.0.1 fuji_cam_wifi_tool serve
"""

import pathlib
import socket
import struct
import sys
import threading
import time

DATA = pathlib.Path(__file__).parent / "data"
CONTROL, EVENTS, STREAM = 55740, 55741, 55742
JPEG = b"\xff\xd8" + bytes(range(256)) * 40 + b"\xff\xd9"  # opaque to the tool
CAPABILITIES = bytes.fromhex((DATA / "x-t100-capabilities.hex").read_text())
STATUS = bytes.fromhex((DATA / "x-t100-status.hex").read_text())
OBJECT_INFO = bytes.fromhex((DATA / "object-info.hex").read_text())

REMOTE, GALLERY = 5, 11


def u32(value):
    return struct.pack("<I", value & 0xFFFFFFFF)


class FakeCamera:
    """Newer pictures have lower numbers, as on the X-T100."""

    def __init__(self, jpeg=JPEG, refuse_first=True):
        self.jpeg = jpeg
        self.status = bytearray(STATUS)
        self.exposure = -2  # in thirds, as recorded
        self.requests = []
        self.events = None
        self.connections = 0
        self.refuse_first = refuse_first
        self.mode = None
        self.remote = None  # id of the open remote control
        self.pictures = [bytes([n]) * (1_500_000 + n) for n in range(3)]
        self.exposures = []  # compensation of every picture taken
        self.focus_fails = False
        self.busy_until = 0.0  # after changing a setting
        self.busy_answers = 0
        self.silent = False  # do not answer any more
        self.connection = None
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
        connection.sendall(u32(len(payload) + 4) + payload)

    @staticmethod
    def receive(connection):
        prefix = connection.recv(4, socket.MSG_WAITALL)
        if len(prefix) < 4:
            return None
        return connection.recv(struct.unpack("<I", prefix)[0] - 4, socket.MSG_WAITALL)

    def drop(self):
        """Cuts the connection like a camera that is switched off."""
        self.connection.shutdown(socket.SHUT_RDWR)

    def get_property(self, code):
        for offset in range(10, len(self.status), 6):
            if struct.unpack_from("<H", self.status, offset)[0] == code:
                return struct.unpack_from("<I", self.status, offset + 2)[0]
        return None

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
                self.send(connection, struct.pack("<II", 0, number) + bytes(6) + self.jpeg)
                number += 1
                time.sleep(0.03)

    def object_info(self, number):
        info = bytearray(OBJECT_INFO)
        struct.pack_into("<I", info, 16, len(self.pictures[-number]))
        age = len(self.pictures) + 1 - number
        name = f"DSCF{age:04}.JPG".encode("utf-16-le")
        info[61 : 61 + len(name)] = name
        day = f"{age:02}".encode("utf-16-le")
        info[88 + 12 : 88 + 16] = day  # the day of 20160102T...
        return bytes(info[8:])

    def control(self, connection):
        self.connections += 1
        self.connection = connection
        self.mode = self.remote = None
        with connection:
            self.receive(connection)  # hello
            if self.connections == 1 and self.refuse_first:  # not confirmed by the user yet
                self.send(connection, struct.pack("<II", 5, 0x2019))
                return
            self.send(connection, u32(2) + bytes(60))
            code = None
            while (request := self.receive(connection)) is not None and len(request) >= 8:
                index, kind, number = struct.unpack_from("<HHI", request)
                payload = request[8:]
                self.requests.append((kind, payload))
                if self.silent:
                    continue
                if kind == 0x1016 and index == 1:
                    code = struct.unpack_from("<H", payload)[0]
                    continue
                data, result = self.answer(kind, number, payload, code)
                if data is not None:
                    self.send(connection, struct.pack("<HHI", 2, kind, number) + data)
                # the size of a download is confirmed
                extra = u32(len(data)) if kind == 0x101B and data is not None else b""
                self.send(connection, struct.pack("<HHI", 3, result, number) + extra)
                if kind == 0x100E and result == 0x2001:
                    self.send(self.events, b"event 1")
                    self.send(self.events, b"event 2")
                if kind == 0x9022:
                    self.send(self.events, b"event 3")

    def answer(self, kind, number, payload, code):
        ok, refused = 0x2001, 0x2002
        remote_only = (0x100E, 0x9020, 0x9021, 0x9022, 0x9026, 0x9027, 0x902C, 0x902D, 0x902E)
        if kind in remote_only and (self.mode != REMOTE or self.remote is None):
            return None, refused
        if kind in (0x1008, 0x101B) and self.mode != GALLERY:
            return None, refused
        if kind in (0x100E, 0x902C, 0x902D, 0x902E) and time.monotonic() < self.busy_until:
            self.busy_answers += 1
            return None, 0x2019
        if kind == 0x1016:
            if code < 0xDF00:
                self.busy_until = time.monotonic() + 0.4
            value = int.from_bytes(payload, "little")
            if code == 0xDF01:
                if value == GALLERY and self.remote is not None:
                    return None, refused
                self.mode = value
            self.set_property(code, value)
        elif kind == 0x101C:
            self.remote = number
        elif kind == 0x1018:
            if struct.unpack("<I", payload)[0] != self.remote:
                return None, refused
            self.remote = None
        elif kind == 0x902E:
            self.exposure = max(-15, min(15, self.exposure + (1 if payload[0] else -1)))
            self.set_property(0x5010, round(self.exposure * 1000 / 3))
        elif kind == 0x9026:
            self.set_property(0xD17C, 0x03020000 | payload[1] << 8 | payload[0])
            self.set_property(0xD209, 1)
        elif kind == 0x9027:
            self.set_property(0xD209, 0)
        elif kind == 0x902B:
            return CAPABILITIES[8:], ok
        elif kind == 0x1015:
            code = struct.unpack_from("<H", payload)[0]
            if code == 0xD212:
                status = bytes(self.status[8:])
                if self.mode == GALLERY:  # also reports the number of pictures
                    count = struct.unpack_from("<H", status)[0] + 1
                    status = struct.pack("<H", count) + status[2:] + struct.pack("<HI", 0xD222, len(self.pictures))
                return status, ok
            return u32(0x00020003), ok
        elif kind == 0x100E:
            if self.focus_fails:
                return None, refused
            self.exposures.append(self.exposure)
            self.pictures.append(bytes([len(self.pictures)]) * (1_500_000 + len(self.pictures)))
        elif kind == 0x9022:
            return self.jpeg, ok
        elif kind == 0x1008:
            picture = struct.unpack("<I", payload)[0]
            if picture == len(self.pictures) - 1:  # seen with a picture from another camera
                return None, 0x2013
            return self.object_info(picture), ok
        elif kind == 0x101B:
            picture, offset, size = struct.unpack("<III", payload)
            return self.pictures[-picture][offset : offset + size], ok
        return None, ok


if __name__ == "__main__":
    FakeCamera(pathlib.Path(sys.argv[1]).read_bytes() if len(sys.argv) > 1 else JPEG)
    print("fake camera is running, stop with Ctrl-C")
    threading.Event().wait()
