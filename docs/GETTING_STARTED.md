# Getting started

## Try practice mode

On Windows, install Python 3.12 or newer. Open the extracted or built app folder
and double-click **Start Demo.cmd**. On Linux, build the
[desktop interface](technical/BUILD.md#linux-desktop-interface) and run
`python3 tools/ui_demo.py` from the repository root.

The demo opens Receiver with sample video and a simulated mouse device. In the
default demo setup, **Arm practice assistance** sends output to the simulator
and leaves your mouse alone. Select **Disarm** to stop assistance. Closing
Receiver also stops the demo helpers.

Use **Preview → Enable preview window** to check the incoming video in a
separate, resizable window. The sidebar's **Find a setting** field can help you
find options such as preview, profiles, or diagnostics. See the
[interface guide](technical/INTERFACE.md) for keyboard shortcuts and saved settings.

## Check live video in preview only

Open **Connections** and save the sending computer's **Sender IPv4 address**.
Select **Start preview**, then start FrameSender with Receiver as its
destination. **Waiting** means a complete frame has yet to arrive. **Live**
means frames are arriving. **Stale** marks the last received image after updates
stop. Preview only opens the video connection with assistance off.

## Start a live session

1. Stop the preview if it is running. In **Connections → Session settings**,
   select **Switch to advanced session**, then choose **Use connected devices**.
2. Under **Video source**, select **UDP sender** or **Local desktop capture
   (Windows)**. For local capture, choose **Capture display**. For video from
   another PC, follow the [FrameSender setup](technical/SENDER.md#automatic-capture-size).
3. Choose your mouse output in **Connections**. Windows can use **This computer's
   Windows mouse**. For a Raspberry Pi or MAKCU device, follow the
   [device setup guide](technical/SETUP.md).
4. In **Model**, choose a compatible model. Downloadable builds support native
   `.pt` models after installing the [Python model runtime](technical/YOLO_OMNI.md).
   ONNX and `.engine` models require a [TensorRT build](technical/BUILD.md#with-cuda-and-tensorrt).
5. Select **Start session** and check the video preview and connection status before
   enabling assistance.

Assistance starts off each time you launch Receiver. Use the session's
**Arm** control to enable mouse output. With the default activation settings,
hold your configured mouse button when you want assistance. Select **Disarm**
or press **Delete** to stop it. On Linux, the **Delete** shortcut works while
Receiver has focus.

To change addresses, ports, or the Python executable, see the
[machine setup file](technical/MACHINE_SETUP.md). For display requirements, see
[Local desktop capture](technical/LOCAL_CAPTURE.md).

## Check your setup

Open **Diagnostics → Setup checks** to run checks and view the saved logs.
**Live status and timing** shows connection and performance information. See
[Test Hub](technical/TEST_HUB.md) for check requirements.

See [model workflows](technical/MODEL_WORKFLOWS.md) for model switching and
saved preferences, or [headless operation](technical/HEADLESS.md) to use Receiver
from a terminal.
