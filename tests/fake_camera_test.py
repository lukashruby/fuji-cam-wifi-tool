"""Runs the tool against a fake camera."""

import http.client
import json
import os
import pathlib
import signal
import subprocess
import sys
import tempfile
import time

from fake_camera import JPEG, FakeCamera

PORT = 18899


def wait_until(condition, what, timeout=15):
    deadline = time.monotonic() + timeout
    while not (result := condition()):
        if time.monotonic() > deadline:
            raise AssertionError(f"timed out: {what}")
        time.sleep(0.05)
    return result


def request(method, path, body=None, **headers):
    connection = http.client.HTTPConnection("127.0.0.1", PORT, timeout=20)
    headers = {name.replace("_", "-"): value for name, value in headers.items()}
    connection.request(method, path, body, headers)
    response = connection.getresponse()
    return response.status, response.read()


def status():
    code, body = request("GET", "/api/status")
    assert code == 200
    return json.loads(body)


class Tests:
    def __init__(self, tool, directory):
        self.tool = tool
        self.directory = directory
        self.environment = {**os.environ, "FCWT_CAMERA_IP": "127.0.0.1", "HOME": str(directory)}
        self.camera = FakeCamera()

    def command(self, *words, ok=True):
        result = subprocess.run(
            [self.tool, "--port", str(PORT), *map(str, words)],
            env=self.environment, capture_output=True, text=True, timeout=60,
        )  # fmt: skip
        assert (result.returncode == 0) == ok, f"{words}: {result}"
        return result.stdout + result.stderr

    def shell(self):
        commands = (
            "info", "connect", "connect", "set_iso abc", "set_iso 800",
            "set_exposure_compensation 1", "film_simulation classic chrome", "nonsense",
        )  # fmt: skip
        result = subprocess.run(
            [self.tool], input="".join(f"{c}\n" for c in commands), cwd=self.directory,
            env=self.environment, capture_output=True, text=True, timeout=60,
        )  # fmt: skip
        assert result.returncode == 0, result
        for expected in (
            "Not connected, use connect first",
            "refused the registration",
            "Classic Chrome (11)",
            "Usage: set_iso <iso>",
            "ISO:    800",
            "Exposure Compensation: 1.0",
            "Film Simulation: Classic Chrome",
            "Unrecognized command: nonsense",
        ):
            assert expected in result.stdout, f"missing in output: {expected}\n{result.stdout}"
        kinds = [kind for kind, _ in self.camera.requests]
        assert self.camera.exposure == 3, "steps from -0.7 to +1.0"
        assert kinds[-1] == 0x1003, "the tool has to say goodbye"

    def security(self):
        ok = {"Host": f"127.0.0.1:{PORT}"}
        token = (self.directory / f".fuji-cam-wifi-tool-{PORT}").read_text()
        taken = len(self.camera.exposures)
        for headers in (
            {},
            {"X-Token": "wrong"},
            {"X-Token": token, "Host": "evil.example"},
            {"X-Token": token, "Origin": "http://evil.example"},
        ):
            assert request("POST", "/api/command", "shutter", **{**ok, **headers})[0] == 403, headers
        assert request("GET", "/api/command?shutter")[0] == 405
        assert request("GET", "/api/frame", Sec_Fetch_Site="cross-site")[0] == 403
        assert request("GET", "/", Host="evil.example")[0] == 403
        assert request("POST", "/api/command", X_Token=token, Content_Length="70000")[0] == 413
        assert len(self.camera.exposures) == taken, "a forbidden request took a picture"
        code, page = request("GET", "/")
        assert code == 200 and token.encode() in page

    def live(self):
        code, frame = request("GET", "/api/frame")
        assert code == 200 and frame == JPEG
        connection = http.client.HTTPConnection("127.0.0.1", PORT, timeout=5)
        connection.request("GET", "/stream")
        assert connection.getresponse().read(len(JPEG) * 3).count(JPEG) >= 1

    def pictures(self):
        self.command("shutter")
        assert request("GET", "/api/preview") == (200, JPEG)
        path = pathlib.Path(self.command("download").strip())
        assert path.read_bytes() == self.camera.pictures[-1], "wrong picture"
        assert self.command("download").strip() == str(path), "downloaded twice"
        self.command("save_pictures", "on")
        self.command("shutter")
        self.command("save_pictures", "off")
        newest = self.directory / "pictures" / f"DSCF{len(self.camera.pictures):04}.JPG"
        assert newest.read_bytes() == self.camera.pictures[-1]
        assert not list((self.directory / "pictures").glob("*.part"))

        self.command("set_iso", 400)  # keeps the camera busy for a moment
        self.command("shutter")
        assert self.camera.busy_answers > 0

        self.camera.focus_fails = True
        assert "cannot focus" in self.command("shutter", ok=False)
        self.camera.focus_fails = False

    def bracketing(self):
        before = len(self.camera.exposures)
        original = self.camera.exposure
        self.command("bracket", 5, 1)
        assert [e - original for e in self.camera.exposures[before:]] == [0, -3, 3, -6, 6]
        assert self.camera.exposure == original, "compensation has not been restored"
        assert "range" in self.command("bracket", 9, 2, ok=False)
        self.camera.focus_fails = True
        self.command("bracket", 3, 1, ok=False)
        self.camera.focus_fails = False
        assert self.camera.exposure == original

    def timelapse(self):
        before = len(self.camera.exposures)
        self.command("timelapse", 3, 1)
        self.command("timelapse", 3, 1, ok=False)
        wait_until(lambda: not status()["timelapse"]["active"], "time-lapse")
        assert len(self.camera.exposures) == before + 3
        self.command("timelapse", 100, 1)
        self.command("cancel")
        assert not status()["timelapse"]["active"]

    def reconnect(self):
        self.command("timelapse", 5, 1)
        time.sleep(0.5)
        connections = self.camera.connections
        self.camera.drop()
        wait_until(lambda: self.camera.connections > connections, "reconnect")
        wait_until(lambda: status()["state"] == "connected", "connected again")
        assert request("GET", "/api/frame")[0] == 200, "live view after reconnecting"
        wait_until(lambda: not status()["timelapse"]["active"], "time-lapse after reconnecting")
        assert status()["timelapse"]["taken"] >= 2

        self.command("disconnect")
        assert status()["state"] == "disconnected"
        assert self.camera.requests[-1][0] == 0x1003
        self.command("connect")

    def silence(self):
        """A camera that stops answering must not block the tool forever."""
        self.camera.silent = True
        started = time.monotonic()
        self.command("shutter", ok=False)
        assert time.monotonic() - started < 25
        self.camera.silent = False
        wait_until(lambda: status()["state"] == "connected", "connected after silence")

    def run(self):
        self.shell()
        assert "Not running" in self.command("shutter", ok=False)
        server = subprocess.Popen(
            [self.tool, "--port", str(PORT), "--no-browser", "serve"],
            cwd=self.directory, env=self.environment, stdout=(self.directory / "log").open("w"),
            stderr=subprocess.STDOUT, text=True,
        )  # fmt: skip
        os.chdir(self.directory)
        try:
            token = self.directory / f".fuji-cam-wifi-tool-{PORT}"
            wait_until(token.exists, "web interface")
            assert token.stat().st_mode & 0o077 == 0, "others can read the token"
            wait_until(lambda: status()["state"] == "connected", "connection")
            assert status()["settings"]["iso"]["value"] == 800
            for test in (
                self.security, self.live, self.pictures, self.bracketing,
                self.timelapse, self.reconnect, self.silence,
            ):  # fmt: skip
                started = time.monotonic()
                test()
                print(f"{test.__name__}: ok ({time.monotonic() - started:.1f} s)", flush=True)
            server.send_signal(signal.SIGTERM)
            assert server.wait(15) == 0, "exit code"
            assert not token.exists()
        except BaseException:
            server.kill()
            print("\n".join((self.directory / "log").read_text().splitlines()[-60:]))
            raise


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as name:
        Tests(str(pathlib.Path(sys.argv[1]).resolve()), pathlib.Path(name).resolve()).run()
        os.chdir("/")
