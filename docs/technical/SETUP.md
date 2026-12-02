# Connect video and mouse devices

## Video input

- On Windows, choose **Setup → Video input → Local desktop capture (Windows)**
  and select the display.
  See [Local desktop capture](LOCAL_CAPTURE.md) for system and display requirements.
- For video from another PC, follow the [FrameSender setup](SENDER.md#automatic-capture-size).
  Allow inbound UDP on Receiver's configured frame port. Use **Find Receiver** in
  FrameSender to discover the video address and port on the local network.
  See [LAN discovery](DISCOVERY.md).

## Mouse output

- On Windows, choose **Setup → Mouse output → Local Windows mouse**
  to use the local mouse.
- For Raspberry Pi output, install and run the separate
  [USB proxy](https://github.com/tyoueenn2/usb-proxy-udp) with output enabled.
  Confirm the [supported proxy versions](PI_COMPATIBILITY.md). In Receiver,
  stop the session and select **Setup → Mouse output → Find Raspberry Pi** to discover
  and save its address. For manual setup, set `pi_ip` and `pi_port` in
  `user-settings/setup.json` and reload it under **Setup → Network and runtime settings**. If the Pi
  sets `USB_PROXY_PEER`, use the Receiver computer's IPv4 address.
- For MAKCU, follow the [USB serial setup](MAKCU.md).

## Start and verify

Choose a model and start the session. The first TensorRT engine build can take
several minutes. Check video and connection status with assistance disarmed.
Use **Diagnostics → Setup checks** to run software checks if video or mouse
output is unavailable.

Stop the session before changing connections or reloading the
[machine setup file](MACHINE_SETUP.md). Supported model and input-size changes
can be applied during a session. See [model workflows](MODEL_WORKFLOWS.md).
