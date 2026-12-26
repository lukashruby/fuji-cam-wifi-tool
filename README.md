# fuji-cam-wifi-tool

[![CI](https://github.com/lukashruby/fuji-cam-wifi-tool/actions/workflows/ci.yml/badge.svg)](https://github.com/lukashruby/fuji-cam-wifi-tool/actions/workflows/ci.yml)

Remote control for Fujifilm X series cameras over Wi-Fi: change settings, take
pictures and watch the live view in a browser or VLC. The protocol has been
reverse-engineered.

This is a fork of [hkr/fuji-cam-wifi-tool](https://github.com/hkr/fuji-cam-wifi-tool)
with a live view that works without OpenCV, ported to C++23. Pictures are not
downloaded in full resolution, only their previews.

## Build instructions

Needs CMake 3.25 and a C++23 compiler (GCC 13, a recent Clang or Xcode).

```
git clone --recurse-submodules https://github.com/lukashruby/fuji-cam-wifi-tool
cd fuji-cam-wifi-tool
cmake -B build
cmake --build build
```

To build with OpenCV, which adds the `stream_cv` command:
```
cmake -B build -DWITH_OPENCV=yes
cmake --build build
```

## Run the tool

The tool fuji_cam_wifi_tool is an interactive shell (based on [linenoise](https://github.com/arangodb/linenoise-ng)) that can be used to send commands to the camera.
Press tab to complete commands; a command with wrong arguments prints its usage.
Use `-l 0` to `-l 5` to set the log level, the default 5 logs all traffic.

```
./build/tool/fuji_cam_wifi_tool
```
Steps to connect the tool to the camera:
- Start wireless communication on the camera (the X-T10 has a button for it)
- Connect your computer to the camera's Wifi Access Point (in ad-hoc mode)
- Send the `connect` command.
- Press the `OK (Change)` button (only needed the first time, `fuji_cam_wifi_tool` connects as "HackedClient", see main.cpp)
- On success the tool should print a lot of debug data and the current camera settings
- Try taking a picture by sending "shutter"

The camera is expected at 192.168.0.1, set `FCWT_CAMERA_IP` to use another address, e.g. of a machine that forwards ports 55740-55742 to the camera.

## Live view

`live` serves the live view on http://127.0.0.1:8899/ (no OpenCV needed, not available on Windows). To watch it in VLC open

    http://127.0.0.1:8899/stream

`stream` stores every frame in the directory `out` instead. `stream_cv` opens a window; this does not work on macOS, where windows have to be created on the main thread.

## Using live preview as a linux webcam

    modprobe v4l2loopback

See what device this created eg /dev/video2

Then running the command (having built with opencv):

    ./build/tool/fuji_cam_wifi_tool
    fcwt> connect
    fcwt> stream_cv /dev/video2

Opening up the v4l device in chrome or vlc should now show the same output, but without any focus overlays:

    vlc v4l2:///dev/video2

## Tests

    ctest --test-dir build --output-on-failure

The tests parse replies recorded from an X-T100 and run the tool against a fake
camera. They need the ports 55740-55742 and 8899 to be free. Format the code
with clang-format, the CI checks it.

## Wireshark debugging

To dump control messages (excluding `info`) set the following wireshark filter:

    ip.dst == 192.168.0.1 && len(data.data) > 0 && !(data.data[6:2] == 15:10)

To capture the jpeg start of all streamed images use:

    ip.src == 192.168.0.1 && tcp.port == 55742 && data.data[18:2] == ff:d8

protocol is to look under data section of wireshark, first 4 bytes are the
size, next 2 bytes are 01 00, then comes 2 byte command (reversed, network
format ) eg 15 10 = 0x1015 = `single_part` message.
