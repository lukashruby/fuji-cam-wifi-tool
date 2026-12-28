# fuji-cam-wifi-tool

[![CI](https://github.com/lukashruby/fuji-cam-wifi-tool/actions/workflows/ci.yml/badge.svg)](https://github.com/lukashruby/fuji-cam-wifi-tool/actions/workflows/ci.yml)

Remote control for Fujifilm X series cameras over Wi-Fi, from the browser, a
shell or scripts. The protocol has been reverse-engineered.

- live view with histogram, focus peaking, clipping warning and click to focus
- exposure, ISO, film simulation, white balance and other settings
- time-lapse and exposure bracketing
- download of pictures in full size (JPEG)
- reconnects when the connection is lost

This is a fork of [hkr/fuji-cam-wifi-tool](https://github.com/hkr/fuji-cam-wifi-tool)
ported to C++23.

## Status

Developed with an X-T100. Connecting and the live view have been tried with the
real camera. Everything else has only been tested with a simulated one so far,
the download in particular follows [libfuji](https://github.com/petabyt/libfuji).
Run `selftest` to find out what works with your camera; it takes five pictures.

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

## Usage

1. Start wireless communication on the camera and join its Wi-Fi network.
2. Run `./build/tool/fuji_cam_wifi_tool serve` and open http://127.0.0.1:8899/
3. Confirm the connection on the camera, which is only needed the first time.
   The tool calls itself "HackedClient".

The space bar takes a picture. Downloaded pictures are stored in `./pictures`,
use `--pictures <dir>` to change that. They are only in full size if RESIZE
IMAGE FOR SMARTPHONE is turned off in the connection settings of the camera. The web interface is only available on
this computer and not on Windows.

While `serve` is running, other programs can send commands:

    fuji_cam_wifi_tool shutter
    fuji_cam_wifi_tool film_simulation classic chrome
    fuji_cam_wifi_tool timelapse 100 10
    fuji_cam_wifi_tool bracket 3 1

Without a command the tool starts an interactive shell with the same commands,
completed with tab; `live` starts the web interface there. `--help` lists
everything.

VLC and OBS can open the live view as http://127.0.0.1:8899/stream

## Use it from your home network or anywhere

A spare router with OpenWrt, MikroTik or DD-WRT can join the camera's Wi-Fi and
forward it to your network, so that your computer stays online:

    FCWT_CAMERA_IP=<address of the router> ./build/tool/fuji_cam_wifi_tool serve

With a VPN or SSH this works from anywhere. See [docs/bridge.md](docs/bridge.md)
for the setup. Do not forward the camera's ports from the internet, it has no
password.

## Why not USB?

The X-T100 only offers its pictures over USB. Fujifilm does not list it for any
of its tethering programs and libgphoto2 does not know it either, while other
models such as the X-T3 can be controlled that way.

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
camera. They need the ports 55740-55742 and 18899 to be free. Format the code
with clang-format, the CI checks it. To try the tool without a camera:

    python3 tests/fake_camera.py picture.jpg &
    FCWT_CAMERA_IP=127.0.0.1 ./build/tool/fuji_cam_wifi_tool serve

## Wireshark debugging

To dump control messages (excluding `info`) set the following wireshark filter:

    ip.dst == 192.168.0.1 && len(data.data) > 0 && !(data.data[6:2] == 15:10)

To capture the jpeg start of all streamed images use:

    ip.src == 192.168.0.1 && tcp.port == 55742 && data.data[18:2] == ff:d8

protocol is to look under data section of wireshark, first 4 bytes are the
size, next 2 bytes are 01 00, then comes 2 byte command (reversed, network
format ) eg 15 10 = 0x1015 = `single_part` message.
