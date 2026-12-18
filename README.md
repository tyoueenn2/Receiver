# Receiver

Receiver is an AI-powered aim alignment tool for players with disabilities who
find precise mouse input difficult. It uses on-screen detections to provide
optional mouse assistance. The project was inspired by [Aimmy](https://github.com/Babyhamsta/Aimmy).

Receiver starts with assistance off. You can check the video preview before
enabling assistance and stop it at any time with **Disarm**.

Use [Mouse control → RCS](docs/RCS.md) to create timed tracking offsets from a screenshot or video.

## Try it on Windows

1. Download a Windows package from a successful [GitHub Actions run](https://github.com/tyoueenn2/Receiver/actions/workflows/receiver.yml).
2. Extract it, open the app folder, and install Python 3.12 or newer.
3. Double-click **Start Demo.cmd** to try Receiver with sample video and simulated mouse output.

The demo lets you try the controls without moving your actual mouse. For a live
session with your own model, follow [Getting started](docs/GETTING_STARTED.md).

## Build the Linux interface

On Debian or Ubuntu, install `build-essential cmake ninja-build libsdl2-dev libgl-dev libssl-dev`.
Then run:

```bash
cmake --preset linux-gui
cmake --build --preset linux-gui
./build/linux-gui/receiver
```

Run `python3 tools/ui_demo.py` to try the Linux interface with simulated video
and device feedback. Linux receives video over UDP and supports Raspberry Pi and
MAKCU mouse output. Windows also supports local desktop capture and local mouse
output.

## Documentation

See the [documentation index](docs/README.md) for practice mode, video and
device setup, model support, builds, and diagnostics.

Downloadable builds support practice mode and native `.pt` models with the
Python runtime installed. ONNX and `.engine` models require a TensorRT build.
For YOLO26 model requirements and verification results, see
[YOLO26 compatibility](docs/yolo26-compatibility.md).

## Repository layout

```text
docs/           Getting started, technical documentation and licenses
include/        C++ headers
src/            Receiver application and processing code
tools/          Model workers, device simulators and utilities
tests/          Automated checks and test fixtures
models/         Sample model and metadata
profiles/       Example settings
integrations/   Raspberry Pi integration assets
```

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
