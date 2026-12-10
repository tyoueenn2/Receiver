# Getting started

## Try practice mode

On Windows, install Python 3.12 or newer. Open the extracted or built app folder
and double-click **Start Demo.cmd**. On Linux, build the
[desktop interface](technical/BUILD.md#linux-desktop-interface) and run
`python3 tools/ui_demo.py` from the repository root.

The demo opens Receiver with sample video and a simulated mouse device. In the
default demo setup, **Enable mouse control** sends output to the simulator
and leaves your mouse alone. Select **Disable mouse control** to stop output. Closing
Receiver also stops the demo helpers.

Use **Show preview** to check the incoming video in a separate, resizable
window. The sidebar's **Search settings** field can help you
find options such as preview, profiles, or diagnostics. See the
[interface guide](technical/INTERFACE.md) for keyboard shortcuts and saved settings.

## Set up a live session

Open **Setup** and follow the four steps. You can move between the steps with
the keyboard. Setup shows the first blocking step and keeps mouse control off.

1. **Video:** Choose **Local desktop capture** and a display on Windows, or
   **Network video** and save the sending PC's IPv4 address. Select **Start
   preview** and, for network video, start FrameSender. **Waiting** means no
   complete frame has arrived; **Live** means frames are arriving; **Stale**
   means the last frame is still shown. Preview only does not load a model
   or connect a mouse device.
2. **Model:** Select a compatible file. Downloadable builds support native
   `.pt` models after installing the [Python model runtime](technical/YOLO_OMNI.md).
   ONNX and `.engine` models require a [TensorRT build](technical/BUILD.md#with-cuda-and-tensorrt).
3. **Mouse output:** Select the local Windows mouse, a Raspberry Pi, or
   MAKCU. Enter the device details here, or use **Find Raspberry Pi** on the
   same network. The connection is checked after the session starts.
4. **Shortcuts:** Press **Delete** here to confirm that Receiver sees the key
   without starting mouse output. If you're using two PCs, pair FrameSender
   and use **Test shortcuts** there to confirm the link. Select **Start live
   session (mouse off)**, then check video, model, and the device status
   before enabling assistance.

Choose **Advanced settings** from Setup for the original device and session
controls, including practice mode. To return, stop the session and select
**Open guided setup**.

Mouse control starts disabled. Select **Enable mouse control**, then use the
configured activation button. **Disable mouse control** stops output, as
does **Delete** during a running Windows session, even when Receiver is not
focused. On Linux, Delete works while Receiver has focus.

For more connection and runtime settings, see the
[machine setup file](technical/MACHINE_SETUP.md). For display requirements, see
[Local desktop capture](technical/LOCAL_CAPTURE.md).

## Start from a saved session preset

In **Setup**, open **Save or manage session presets**, enter a name like
**This PC** or **Sender + Pi**, and save the current settings. Receiver
remembers the video source, connections, model, and aim settings locally.

Next time you open Receiver, select **Start [name]** at the top of Setup.
The session starts disarmed. After you stop it, Receiver returns to your
previous setup. A preset does not change `setup.json` or start image
collection. To keep tuning changes, use **Update preset from current
settings**. Start FrameSender separately if the setup uses network video.

## Use Receiver shortcuts from the FrameSender PC

1. In Receiver's **Setup → Shortcuts**, select **Pair a Sender for shortcuts**
   and copy the pairing key. Keep the key private.
2. In FrameSender, point to the Receiver PC, paste the key, and enable
   **Control Receiver from this PC**. This is separate from video streaming.
3. Select **Test shortcuts** in FrameSender. Look for Receiver's acknowledgement
   before relying on the hotkeys. To check background hotkeys without enabling
   mouse output, focus another window on the FrameSender PC and press
   **Ctrl+Alt+U** to open Receiver's status page. See **App settings → Keyboard
   shortcuts** for the full list.

Use **Ctrl+Alt+A** to arm and **Ctrl+Alt+F10** to disarm from the FrameSender PC.
Both go through the same Receiver controls as the corresponding local actions.
Losing the shortcut connection disarms assistance that was armed remotely;
reconnecting never arms it. Pairing lasts until Receiver closes or you stop
shortcut control. If blocked by a firewall, allow inbound UDP 39571 on the
Receiver PC for the trusted LAN. Leave video streaming unchanged.

## Check your setup

Open **Diagnostics → Setup checks** to run checks and view the saved logs.
**Live status and timing** shows connection and performance information. See
[Test Hub](technical/TEST_HUB.md) for check requirements.

See [model workflows](technical/MODEL_WORKFLOWS.md) for model switching and
saved preferences, or [headless operation](technical/HEADLESS.md) to use Receiver
from a terminal.
