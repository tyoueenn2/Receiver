# Using the Receiver interface

Receiver groups settings in a sidebar and starts with assistance disarmed.
Use **Find a setting** to open the matching page. Press **Q** or **E** to cycle
through pages while Receiver has focus and you are outside a text field. Select
**Disarm** or press **Delete** to stop assistance. The Linux shortcut requires
Receiver to have focus.

## Preview and window preferences

Open **Preview → Enable preview window** for a separate, resizable video
window. You can adjust the appearance of detection boxes and confidence labels
in **Preview**. Closing the preview turns off its toggle. **Bring preview to
front** restores a minimized preview.

Use **App preferences** to adjust the accent color, keep Receiver on top, or
change the model-switch shortcut. Switching models disarms assistance. See
[model workflows](MODEL_WORKFLOWS.md) for how model selection and reload work.

## Profiles

Use **Profiles** to save or load a Receiver settings profile. **Import Aimmy
config...** reads supported values from an Aimmy `.cfg` file and shows conversion
notes. It keeps the current connections and model path. Save the result as a
Receiver JSON profile. See [saved preferences](MODEL_WORKFLOWS.md#saved-preferences-and-libraries).

## Data capture

Use **Data capture** to opt in to saving frames and choose a folder and save
interval. Receiver writes RGB PPM images to `images/` and optional YOLO text
labels to `labels/`. Collection can run with assistance disarmed. Generated
labels contain model predictions, so review the labels and class IDs before
using them for training. Collection can reduce throughput, and write errors
appear on the **Data capture** page.
