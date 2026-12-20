<div align="center">

# Receiver

**AI-powered aim assistance built with accessibility in mind.**

[![Build](https://github.com/tyoueenn2/Receiver/actions/workflows/receiver.yml/badge.svg)](https://github.com/tyoueenn2/Receiver/actions/workflows/receiver.yml)
![Windows](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D6?logo=windows)
![Linux](https://img.shields.io/badge/Linux-Supported-FCC624?logo=linux&logoColor=black)
![C++](https://img.shields.io/badge/C++-20-00599C?logo=cplusplus)

[**Download**](https://github.com/tyoueenn2/Receiver/releases) · [Getting Started](docs/GETTING_STARTED.md) · [Documentation](docs/README.md) · [Report an Issue](https://github.com/tyoueenn2/Receiver/issues)

</div>

## About

Receiver is an AI-powered aim assistance application designed to make gaming more accessible to players with disabilities, limited mobility, or difficulties with precise mouse movements.

Using real-time computer vision, Receiver identifies on-screen objects and provides configurable mouse assistance tailored to the individual needs of each player.

Inspired by [Aimmy](https://github.com/Babyhamsta/Aimmy), Receiver expands on the concept of accessible aim assistance with flexible hardware configurations, customizable movement controls, and support for both single-PC and dual-PC environments.

You control how and when assistance is applied, with adjustable settings, saved profiles, and real-time visual feedback.

## Preview

### Windows

Receiver in practice mode with a simulated mouse and mouse control disarmed. Select a screenshot to view it at full size.

| Preview | Movement | Diagnostics |
| :---: | :---: | :---: |
| [![Preview settings for detection boxes, labels and overlay colors](docs/images/windows-preview.png)](docs/images/windows-preview.png) | [![Movement controls for sensitivity, smoothing and correction limits](docs/images/windows-movement.png)](docs/images/windows-movement.png) | [![Diagnostics showing session performance and available setup checks](docs/images/windows-diagnostics.png)](docs/images/windows-diagnostics.png) |

### Linux

<p>
  <a href="docs/images/practice-controls.png"><img src="docs/images/practice-controls.png" width="65%" alt="Receiver in practice mode showing target filters, aim area and tracking settings"></a>
  <a href="docs/images/practice-preview.png"><img src="docs/images/practice-preview.png" width="33%" alt="Disarmed preview with the simulated target outlined inside the search area"></a>
</p>

Practice mode with a simulated mouse and sample target. Select either screenshot for the full-size view.

## Features

### Object detection and tracking

- Real-time AI-powered object detection.
- Support for native PyTorch, ONNX, and TensorRT models.
- Automatic model input resolution selection.
- Model switching during active sessions.
- Configurable detection confidence and targeting regions.
- Target prioritization, class preferences, and tracking.
- HSV color detection and model-assisted color targeting.

### Mouse assistance

- Adjustable sensitivity, smoothing, and movement limits.
- Configurable activation buttons and continuous assistance.
- Customizable movement paths and prediction.
- Automatic clicking with configurable timing.
- [Recoil Control System (RCS)](docs/RCS.md) with a built-in pattern editor.
- Movement calibration and verification.

### Capture and connectivity

- Local desktop capture on Windows.
- Network video streaming through [FrameSender](https://github.com/tyoueenn2/Sender).
- Automatic network device discovery.
- Multiple video transport formats.
- Raspberry Pi USB proxy and MAKCU support.
- [Remote keyboard shortcuts](docs/technical/REMOTE_SHORTCUTS.md).

### Interface and customization

- Real-time preview with customizable overlays.
- Searchable settings and keyboard shortcuts.
- Individual model preferences and saved profiles.
- Aimmy configuration import.
- Built-in performance monitoring and diagnostics.
- Image collection and YOLO dataset labeling.
- Optional [Spike Tracker](docs/SPIKE_TRACKER.md) with a standalone HUD on Windows.

## How it works

Receiver processes video frames from a local display or a separate computer running FrameSender. The selected detection model analyzes each frame, and Receiver applies the configured assistance through the selected mouse output.

### Single-PC setup

Run everything on one Windows computer without additional hardware.

```text
Desktop capture → Receiver → Local mouse output
```

### Dual-PC setup

Run video capture and AI processing on separate computers. This example uses an external mouse device.

```text
┌───────────────────┐        ┌───────────────────┐
│    Gaming PC      │        │   Processing PC   │
│                   │        │                   │
│    FrameSender    │──LAN──▶│     Receiver      │
└───────────────────┘        └───────────────────┘
          ▲                            │
          │       Mouse output         │
          └────────────────────────────┘
                Raspberry Pi / MAKCU
```

Both configurations use the same Receiver application and settings interface.

## Compatibility

### Operating systems

| Feature | Windows | Linux |
|---|:---:|:---:|
| Desktop interface | ✅ | ✅ |
| Local desktop capture | ✅ | ❌ |
| Network video capture | ✅ | ✅ |
| Local mouse output | ✅ | ❌ |
| Raspberry Pi output | ✅ | ✅ |
| MAKCU output | ✅ | ✅ |
| Spike Tracker | ✅ | ❌ |
| Headless operation | — | ✅ |

### Model formats

| Format | Runtime | Requirements |
|---|---|---|
| `.pt` | PyTorch | Python model runtime |
| `.onnx` | TensorRT | Compatible NVIDIA GPU and TensorRT build |
| `.engine` | TensorRT | Compatible NVIDIA GPU and TensorRT build |
| HSV color detection | Native | No model required |

Model compatibility depends on the architecture, export settings, and installed runtime.

See the [model documentation](docs/technical/MODEL_WORKFLOWS.md) and [YOLO26 compatibility guide](docs/yolo26-compatibility.md) for supported models and configuration.

## Getting started

### 1. Download Receiver

Download a compatible build from the [Releases](https://github.com/tyoueenn2/Receiver/releases) page.

Development builds are also available through [GitHub Actions](https://github.com/tyoueenn2/Receiver/actions/workflows/receiver.yml).

### 2. Install dependencies

- Install [Python 3.12 or newer](https://www.python.org/downloads/).
- Extract Receiver to a folder of your choice.
- Install the appropriate [model runtime](docs/technical/YOLO_OMNI.md) if required.

### 3. Try practice mode

On Windows, double-click **Start Demo.cmd** to explore Receiver using sample video and simulated mouse output. On Linux, [build the desktop interface](docs/technical/BUILD.md) and run `python3 tools/ui_demo.py` from the repository root.

Practice mode lets you explore the interface without a trained model, additional hardware, or a second computer.

### 4. Configure Receiver

Launch **Start Receiver.cmd** on Windows or `./build/linux-gui/receiver` on Linux and open **Setup**.

1. Select your video source.
2. Choose your detection model.
3. Configure your mouse output.
4. Verify your keyboard shortcuts.
5. Start a session and check the live preview.

Mouse assistance starts disabled. Press **Delete** to stop it. On Linux, Receiver must have focus.

For detailed instructions, see the [Getting Started guide](docs/GETTING_STARTED.md).

## Companion applications

Install only the components required for your configuration.

| Project | Description | Required for |
|---|---|---|
| [Receiver](https://github.com/tyoueenn2/Receiver) | Object detection, tracking, and mouse assistance | All configurations |
| [FrameSender](https://github.com/tyoueenn2/Sender) | Windows desktop capture and network video streaming | Dual-PC video capture |
| [USB Proxy UDP](https://github.com/tyoueenn2/usb-proxy-udp) | Raspberry Pi-based USB mouse proxy | Raspberry Pi configurations |

## Documentation

| Guide | Description |
|---|---|
| [Getting Started](docs/GETTING_STARTED.md) | Installation and initial configuration |
| [Interface Guide](docs/technical/INTERFACE.md) | Application controls and customization |
| [Model Management](docs/technical/MODEL_WORKFLOWS.md) | Loading, switching, and configuring models |
| [Network Setup](docs/technical/SENDER.md) | Connecting FrameSender |
| [MAKCU Setup](docs/technical/MAKCU.md) | Configuring a MAKCU device |
| [Performance](docs/technical/PERFORMANCE.md) | Performance monitoring and troubleshooting |
| [Building from Source](docs/technical/BUILD.md) | Compilation instructions and dependencies |

[View all documentation →](docs/README.md)

## Support

If you encounter a problem, please [open an issue](https://github.com/tyoueenn2/Receiver/issues) and include the following information where applicable.

- Operating system and hardware specifications.
- Receiver version and model format.
- Video source and mouse output configuration.
- Steps to reproduce the problem.
- Relevant logs or screenshots.

Please remove any sensitive information before submitting logs or screenshots.

## Responsible use

Receiver was developed with accessibility in mind. Users are responsible for ensuring that their use complies with the rules and terms of service of the applications, games, and platforms they interact with.

## Credits and acknowledgements

Special thanks to [Babyhamsta](https://github.com/Babyhamsta) and the contributors behind [Aimmy](https://github.com/Babyhamsta/Aimmy) for inspiring this project and their work towards making gaming more accessible.

Receiver also makes use of third-party software and libraries. See the [third-party acknowledgements](docs/technical/THIRD_PARTY.md) for additional information.

This software is based in part on the work of the Independent JPEG Group. See the [libjpeg-turbo notices](docs/libjpeg-turbo-LICENSE.md).

---

<div align="center">

**Receiver**

[Download](https://github.com/tyoueenn2/Receiver/releases) · [Documentation](docs/README.md) · [Issues](https://github.com/tyoueenn2/Receiver/issues)

</div>
