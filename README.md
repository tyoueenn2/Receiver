# Receiver

[![Build and tests](https://github.com/tyoueenn2/Receiver/actions/workflows/receiver.yml/badge.svg)](https://github.com/tyoueenn2/Receiver/actions/workflows/receiver.yml)

Receiver is an AI-powered aim alignment tool for players with disabilities who
find precise mouse input difficult. It uses on-screen detections to provide
optional mouse assistance. The project was inspired by [Aimmy](https://github.com/Babyhamsta/Aimmy).

[Downloads](https://github.com/tyoueenn2/Receiver/releases) · [Getting started](docs/GETTING_STARTED.md) · [Build from source](docs/technical/BUILD.md) · [All guides](docs/README.md)

Use [Mouse control → RCS](docs/RCS.md) to create timed tracking offsets from a screenshot or video.

![Receiver RCS editor](docs/images/rcs.png)

## Try the Windows demo

1. Extract a Windows ZIP from [Releases](https://github.com/tyoueenn2/Receiver/releases) or download the **Receiver-windows-2022** artifact from a successful [Actions run](https://github.com/tyoueenn2/Receiver/actions/workflows/receiver.yml) and unpack the ZIP inside.
2. Install Python 3.12 or newer and double-click **Start Demo.cmd** in the app folder.
3. Select **Show preview**. Try changing the overlay or search for a setting in the sidebar.

The demo uses sample video and a simulated mouse. It starts disarmed and leaves your real cursor alone. Close the app to stop the simulator.

## Choose your setup

| Capability | Windows | Linux |
| --- | --- | --- |
| Interface | Desktop | Desktop (SDL2/OpenGL) or [headless](docs/technical/HEADLESS.md) |
| Video input | [Local display](docs/technical/LOCAL_CAPTURE.md) or UDP | UDP |
| Mouse output | Local Windows mouse, Raspberry Pi or [MAKCU](docs/technical/MAKCU.md) | Raspberry Pi or MAKCU |

Open [Setup](docs/GETTING_STARTED.md#set-up-a-live-session) to choose video, model, mouse output and shortcuts. Select **Start live session (mouse off)** and check the preview before enabling mouse control. Press **Delete** to stop output. On Linux, Receiver must have focus.

- **Network video** — Save the sending PC’s IPv4 address and start the preview. Start [FrameSender](https://github.com/tyoueenn2/Sender) on that PC. Look for **Live** in Receiver. See [network setup](docs/technical/SENDER.md).
- **Mouse output** — For [USB Proxy UDP](https://github.com/tyoueenn2/usb-proxy-udp), choose **Find Raspberry Pi**. Check device readiness after starting the session.
- **Models** — Downloadable builds support native `.pt` models with the [Python runtime](docs/technical/YOLO_OMNI.md). ONNX and `.engine` models require a [TensorRT build](docs/technical/BUILD.md).

## Build the Linux desktop app

Use Git, CMake 3.24+, Python 3.12+, a C++20 compiler and an X11 or Wayland desktop. From the repository root on Debian or Ubuntu, run

```bash
sudo apt-get install build-essential cmake ninja-build libsdl2-dev libgl-dev libssl-dev
cmake --preset linux-gui
cmake --build --preset linux-gui
./build/linux-gui/receiver
```

For the simulated session, run `python3 tools/ui_demo.py` instead of launching the binary directly.

## Optional video transport

BGRA remains the default. Choose RGB565 or JPEG 98 in FrameSender or use
`--pixel-format rgb565` or `--pixel-format jpeg98`. Receiver accepts both automatically.
For encoded replay, pass `--rgb565` or `--jpeg98` with `--raw FILE` to tools/test_sender.py.
Upgrade Receiver first. With an older peer Sender uses BGRA until it receives
the session capability. Both options are lossy. Check color masks and model
accuracy with your actual images.

The native builds fetch pinned libjpeg-turbo 3.1.3 and link it statically.
Install NASM on x86 for SIMD acceleration. To build offline, set
`-DUVF_TURBO_SOURCE=/path/to/libjpeg-turbo-3.1.3` to an extracted source tree.
This software is based in part on the work of the Independent JPEG Group.
See [libjpeg-turbo notices](docs/libjpeg-turbo-LICENSE.md).

See [YOLO26 compatibility and CPU regression results](docs/yolo26-compatibility.md) for the raw one-to-many path, supported environment, export commands, and verification limits.

## Spike Tracker on Windows

Choose **Session → Spike Tracker** to open the independent HUD for FrameSender audio. See [setup, controls, privacy and latency](docs/SPIKE_TRACKER.md). The Windows GUI build produces spike_tracker.exe and signatures.txt alongside receiver.exe.
