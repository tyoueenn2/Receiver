# Using the Receiver interface

Receiver groups settings under **Session**, **Controls**, and **Tools**. Use
**Search settings** to open a matching page. By default, press **Q** or **E** to cycle
through pages while Receiver has focus and you are outside a text field.
Hover over a control for help with its behavior or why it is disabled.

## Mouse control

An advanced session starts with mouse control disabled. Use **Enable mouse
control** to allow output. Select **Disable mouse control** or press **Delete**
while Receiver has focus to stop it.

The top-right summary shows whether assistance is armed, the video source,
the mouse output, and the aim method. Preview-only setup keeps mouse output
and aim off. Look in **Diagnostics** for performance numbers and counters.

- **Targets → Target tracking → Keep current target** follows the same object
  between frames. Assistance pauses for up to 80 ms while looking for a fresh
  match after a missed detection.
- **When it runs** selects Aim assist or Flick Aim and sets activation buttons.
  In Flick Aim, clear **Require activation button** and re-enable mouse control
  to flick automatically on eligible detections. The configured cooldown still applies.
- **Movement** contains sensitivity, smoothing, and calibration.
- [**RCS**](../RCS.md) lets you build, save and replay timed offsets for tracking.
- **Triggerbot** sets automatic clicks when a target lines up with the crosshair.
- **Silent Aim** configures the tap-to-aim, click, and return mode. Search also
  accepts the previous “move, click, and return” name.

## Preview and window preferences

In an advanced session, **Show preview** opens or restores the separate, resizable
video window. Adjust detection boxes, confidence labels, and other overlays in
**Preview**. Closing the window turns off **Show video window**.

Use **App settings** to adjust the accent color, keep Receiver on top, or
edit **Keyboard shortcuts**. While disarmed, click **Set keys** beside an
action and press a combination within ten seconds. Use any two or all three
of Ctrl, Alt and Shift with A–Z, 0–9, F1–F11 or backslash. Press Escape to
cancel. You can also use the dropdowns. Choose **Off** to unassign an action.

Turn off **Allow single-key shortcuts** if you only want page and model keys
to work with modifiers. This also lets you reuse a key with different modifiers.
Delete always stops mouse control on Receiver (focus required on Linux).

**Save shortcuts** writes
user-settings/hotkeys.txt independently of session profiles. **Undo changes**
discards edits and **Restore defaults** fills the editor with the original
bindings. Save to confirm. Shortcut examples below use the defaults.
[Sender shortcuts](REMOTE_SHORTCUTS.md) are configured separately.
Switching models disarms assistance. See
[model workflows](MODEL_WORKFLOWS.md) for how model selection and reload work.

**Model** shows the active runtime, input size, and compatible model file types.
**Diagnostics** shows detection rate, p95 capture-to-detection time, and counts
of stale or incomplete frames above the detailed checks.

## Profiles

Use **Profiles** to save or load a Receiver settings profile. **Import Aimmy
config...** reads supported values from an Aimmy `.cfg` file and shows conversion
notes. It keeps the current connections and model path. Save the result as a
Receiver JSON profile. See [saved preferences](MODEL_WORKFLOWS.md#saved-preferences-and-libraries).

## Capture and replay

Open **Capture and replay** and choose a **Capture mode**. New profiles
start with capture off.

- **Off** keeps the live feed available for detection and preview.
- **On hotkey** saves one new frame when you press **Ctrl+Alt+C** or click
  **Save next frame**.
- **Instant replay** retains up to 12 seconds, 15 frames per second, and
  64 MiB in memory. Press **Ctrl+Alt+C** or click **Play instant replay**
  to review the buffered frames. Playback disarms mouse control. Use the
  playback slider to seek or **Save replay frames** to write the images,
  frame timing, and class names in a replay folder.
- **Record on hotkey** starts a bounded clip with **Ctrl+Alt+C**. Press it
  again to finish and play the clip. Frame buffering begins when you press
  the hotkey and stops at the duration or memory limit.
- **Interval** saves frames on the configured interval during a live session.

The hotkey also works from a paired FrameSender. Image output uses RGB PPM
and can include YOLO labels derived from model predictions. Review labels
before using them for training. Capture errors appear on the collection page.
