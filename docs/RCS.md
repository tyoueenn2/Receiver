# RCS

Open **Mouse control → RCS**. You can edit and replay a pattern with the session stopped.
To open the simulator directly on this page, use `python tools/ui_demo.py --page rcs`.

![RCS editor with a seven-point test pattern](images/rcs.png)

## Mark a pattern

1. Choose **Upload image or video**. Local media import requires FFmpeg 5.1 or newer with
   both `ffmpeg` and `ffprobe` on PATH. You can also click the empty grid without installing them.
2. For video, set the first and last frames with the sliders or use **Set in** and **Set out**.
   **Confirm clip** keeps both endpoints and opens the last frame. The source stays unchanged.
   Receiver reads frame timestamps, then decodes up to 3,600 selected frames. Long clips use
   a lower preview resolution to limit the decoded buffer to 256 MiB.
3. Click the hits in order. Point 1 sets the origin and starts at 0 ms. Wheel to zoom,
   middle-drag to pan, and Shift-click for overlapping hits. Drag a dot to correct it.
   Right-drag shifts the pattern. You can also choose another origin, scale the pattern,
   reorder dots, insert a dot after the selection or edit coordinates in the table.
4. Enter the default time between hits in milliseconds. **Apply interval to all** replaces
   existing gaps. Edit **Gap ms** for individual intervals. Each gap is relative to the
   preceding point, so changing it also moves later points in time.
5. Use **Lock point to center** and **Reverse** to move the footage under a fixed crosshair.
   Step by frame or scrub. Select a numbered row, then **Set point timing from frame**
   to match its arrival to that frame. The preview speed only affects review. Pattern
   speed affects both the live tracker and the timing check. Unlock to edit the dots.
6. Name the pattern and choose **Save & apply**. The **Active pattern** label identifies
   the live selection. New drafts and point edits stay separate until you save.
   Selecting a library entry applies it immediately. Save before switching drafts.

## Playback

**Enable RCS** is off by default. Under **App settings → Keyboard shortcuts**, set
**Toggle RCS** and save the shortcuts. Choose **Off** to unbind it. It works while
Receiver has focus, outside text entry. On Windows, **Allow toggle without focus**
under **RCS → Playback and hotkey** also enables it in other windows. The playback
button defaults to left mouse. **While held** stops on release. **On click** starts on
one press and stops on the next. The primary and alternate activation buttons and the
second search radius each have their own mode. Disarming clears click states.

With the session armed and input ready, the pattern clock runs from the playback
button even without a target. Movement still requires normal activation and a target.
At the default strengths, right and down are positive. **Reverse X** and **Reverse Y**
independently reverse the live axes. Original image pixels map to received frame pixels
at scale 1. Adjust scale for resized footage. The gold marker shows the tracking center.
The search radius and movement use this center. Triggerbot, calibration and move-and-return
keep their original reference.

By default Receiver interpolates between points and holds the last one. Repeat keeps
the final point for one default interval before restarting. Set return time to zero
for immediate reset or choose a gradual return when playback stops.

## Local library

Receiver saves each new pattern in its own JSON file under `user-settings/rcs/`.
Copy an exported file there to add it to the library. Receiver scans the folder at
launch and when you open the pattern list while disarmed. While armed, it uses the
cached list and defers automatic media loading until you disarm. Invalid entries
are skipped with a warning. If two files use the same pattern name, the first
filename in sorted order wins. Receiver also reads older `user-settings/rcs.json`
libraries. Deleting a library entry removes its local pattern file after confirmation.

Receiver restores the selected pattern by name at startup and keeps the saved
profile snapshot if the file is missing. Loading the library never arms mouse
control. JSON includes the media path and clip bounds, so check the path before
sharing. The source file stays local. Playback works without the original file or
FFmpeg. Keep the original file in place to reopen it in the editor.

## Verification

Run `receiver_rcs_tests --benchmark` from the build folder for a comparison of
disabled playback and a looping 512-point pattern. This measures input updates
in batches, excluding capture, inference, network traffic and the editor.
With integration tests enabled, `ctest -R receiver_rcs --output-on-failure`
also checks tracking and release with a simulated Sender and Pi. The media test
runs when CMake finds FFmpeg and FFprobe.
