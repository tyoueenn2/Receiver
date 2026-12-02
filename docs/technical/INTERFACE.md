# Using the Receiver interface

Receiver groups settings under **Session**, **Controls**, and **Tools**. Use
**Search settings** to open a matching page. Press **Q** or **E** to cycle
through pages while Receiver has focus and you are outside a text field.

## Mouse control

An advanced session starts with mouse control disabled. Use **Enable mouse
control** to allow output. Select **Disable mouse control** or press **Delete**
while Receiver has focus to stop it.

- **When it runs** selects Aim assist or Flick Aim and sets activation buttons.
- **Movement** contains sensitivity, smoothing, and calibration.
- **Triggerbot** sets automatic clicks when a target lines up with the crosshair.
- **Silent Aim** configures the tap-to-aim, click, and return mode. Search also
  accepts the previous “move, click, and return” name.

## Preview and window preferences

In an advanced session, **Show preview** opens or restores the separate, resizable
video window. Adjust detection boxes, confidence labels, and other overlays in
**Preview**. Closing the window turns off **Show video window**.

Use **App settings** to adjust the accent color, keep Receiver on top, or
change the model-switch shortcut. Switching models disarms assistance. See
[model workflows](MODEL_WORKFLOWS.md) for how model selection and reload work.

## Profiles

Use **Profiles** to save or load a Receiver settings profile. **Import Aimmy
config...** reads supported values from an Aimmy `.cfg` file and shows conversion
notes. It keeps the current connections and model path. Save the result as a
Receiver JSON profile. See [saved preferences](MODEL_WORKFLOWS.md#saved-preferences-and-libraries).

## Save images

Use **Save images** to opt in to saving frames and choose a folder and save
interval. Receiver writes RGB PPM images to `images/` and optional YOLO text
labels to `labels/`. Collection can run with assistance disarmed. Generated
labels contain model predictions, so review the labels and class IDs before
using them for training. Collection can reduce throughput, and write errors
appear on the **Save images** page.
