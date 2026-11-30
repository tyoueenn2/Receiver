# Receiver

Receiver processes image frames with YOLO models and sends mouse commands through
a Raspberry Pi USB proxy, MAKCU, or local Windows mouse output. Windows includes a
desktop interface; Linux supports both the desktop interface and command-line operation.

## Features

- Choose UDP video or local Windows desktop capture with a selectable display.
- Find Raspberry Pi proxies from Connections and save their address automatically.
- Let FrameSender discover this Receiver on the local network.
- Switch models during a session, with automatic image sizing.
- Remember settings for each model and restore saved profiles.
- Adjust detection, tracking and movement while viewing a separate, resizable preview window.
- Calibrate desktop/view movement and run one ordered Pi move, click, and return operation.
- Practice Flick Aim or Silent Aim on a calibrated offline target with one mouse tap.
- Prefer a detection class globally or only near the normally selected target.
- Target an HSV color directly, or use color inside a model box to refine aiming.
- Try the interface and run automated checks without a physical device.

## Try it on Windows

1. Download a Windows package from a successful [GitHub Actions run](https://github.com/tyoueenn2/Receiver/actions/workflows/receiver.yml).
2. Extract it, open the app folder, and install Python 3.12 or newer.
3. Double-click **Start Demo.cmd** to try the interface with simulated devices.

The demo starts with movement off and does not move your actual mouse. To use
your own model or connect devices, follow the [getting started guide](docs/GETTING_STARTED.md).

## Build the Linux GUI

On Debian/Ubuntu, install `build-essential cmake ninja-build libsdl2-dev libgl-dev`.
Then run:

```bash
cmake --preset linux-gui
cmake --build --preset linux-gui
./build/linux-gui/receiver
```

For a demo with simulated video and Pi telemetry, run `python3 tools/ui_demo.py`.
The Linux GUI includes the same settings, color targeting, profiles, diagnostics,
and separate preview window. Linux uses SDL2/OpenGL with an X11 or Wayland desktop.
Receive video over UDP and use Pi or MAKCU output; local desktop capture, local
Windows mouse output, and screen-capture exclusion are Windows-only features.

## Documentation

See the [documentation index](docs/README.md) for setup, model runtimes, builds,
protocols, tests and troubleshooting. Downloadable builds support practice mode
and native `.pt` models with the Python runtime installed; ONNX and `.engine`
models require a TensorRT build.

The searchable sidebar separates connections, activation, targeting, movement,
automatic clicking, preview, data capture, profiles and app preferences.
One-time network, serial-port and Python runtime settings live in
[`user-settings/setup.json`](docs/technical/MACHINE_SETUP.md), with a reload button
in Connections. Existing saved settings migrate automatically on first launch.
The interface includes continuous tracking, timed auto trigger and spray, configurable
preview overlays, Aimmy config import, model-switch shortcuts, and local frame collection.
See the [feature guide](docs/technical/AIMMY_FEATURES.md) for setup and compatibility.
See [discrete aim modes](docs/technical/MOVE_ACTION_RETURN.md#flick-aim-and-silent-aim) for offline training setup.

![Receiver settings navigation and targeting controls](docs/images/interface.png)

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

### YOLO26 compatibility

See [YOLO26 compatibility and CPU regression results](docs/yolo26-compatibility.md) for the raw one-to-many path, supported environment, export commands, and verification limits.
