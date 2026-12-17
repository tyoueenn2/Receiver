# Spike Tracker for Windows x64

Extract into a new, writable folder. Keep receiver.exe, spike_tracker.exe and signatures.txt together. These unsigned builds are for testing. Use a native Windows SDK build for Windows Graphics Capture. TensorRT remains optional.

## Connect the PCs

1. On the display PC open **Receiver/receiver.exe**. Choose **Session → Spike Tracker**. It opens an independent topmost window. Receiver can stay on another tab. No video model, arming or input connection is needed for the tracker.
2. Check **Sender IPv4** in the tab. This must be the gaming PC's address. If it shows 127.0.0.1 for a two-PC setup, click **Close pop-out**, wait for it to stop, replace the address and choose **Open pop-out**. The default comes from Receiver's sender_ip setting. An edit on this page lasts for this Receiver run.
3. On the gaming PC run **Sender/frame_sender_gui.exe**. Enter the display PC's IPv4 address, leave the video port at 5000 or another unused port, check **Send all playback audio**, and click **Start sending**. The CLI option is `--audio`. Sender must have a valid display and capture method. The audio worker starts before video crop negotiation finishes.
4. Allow incoming UDP 39572 for spike_tracker.exe on the private network from the gaming PC only. No router forwarding is needed. Play sound through Windows' default console playback device. Look for **Receiving** and waveform activity. If the endpoint produces no packets during silence, the status can return to waiting. A detected gap suppresses definitive time wins.
5. To stop transmission, stop Sender. Closing the pop-out stops listening only. Hiding it or switching tabs leaves it running. Quitting Receiver also closes its pop-out.

The stream is unencrypted and includes all default playback audio, including calls and notifications. IPv4 filtering is not authentication. Use only on a trusted LAN. The tracker supplies display information only. No cues connect to Receiver's movement or click systems. Check applicable game policies before use.

## HUD and tests

**Show HUD settings** reopens the drawer. Ctrl+F6 unlocks dragging, Ctrl+F7 toggles visibility, Ctrl+F8 toggles settings and Ctrl+F9 toggles simulation. Use the Global hotkeys section to resolve conflicts or disable shortcuts. Avoid running the original standalone HUD at the same time.

Use **Start simulation**, then F6 to plant and F7 for a full tap. With ample fuse time and the default 500 ms lead, expect PEEK HALF at 3.00 seconds and PEEK NOW at 6.50. Silence leaves progress running. Elapsed time alone never confirms half. A halved re-tap or F9 confirms the checkpoint. F8 simulates a halved tap. F10 clears the attempt and F11 resets the round. Simulation keeps incoming audio separate from the simulated timeline and does not stop transmission.

The drawer's audio section shows scores and lets you record or import WAV clips, trim references and replay detections. Public profiles are on by default. See SIGNATURES.md for limitations. Keep live coverage trust off until validated. Settings are written to spike-settings.ini alongside the tracker.

## Reading the four bars

The fuse counts down with permanent 7.0 s and 3.5 s cutoff ticks. A tap adds a shrinking defuse bar, a moving dot approaching the red peek window, and a shrinking final peek countdown. A confirmed time win hides the peek rows. Round end hides all attempt rows.

The final peek deadline is the earlier of the synchronized fuse deadline minus the attempt duration and the tap time plus that duration, minus the configured movement lead once. A deadline already passed at the tap displays NOW. An unsynchronized fuse uses the attempt deadline alone. A full tap with ten seconds on the fuse gives 2.50 seconds until peek at the default lead. A halved tap with ten seconds left gives 3.00 seconds. The optional PEEK HALF warning is separate.

Set Peek lead in Ctrl+F8 between 400 and 1200 ms. Existing saved settings take priority over the new 500 ms default.

## Interpreting latency

Each 520-byte SUA1 UDP datagram contains 240 signed PCM16 mono samples at 48 kHz (5 ms). At continuous playback this is about 0.83 Mbps before UDP/IP framing. There is no intentional playout delay or retransmission. A bounded capture ring decouples processing from drawing. Late and duplicate packets are discarded. Missing counts sequence gaps, including packets that later arrive out of order.

Audio age estimates the time from the first sample in a block to its arrival at Receiver. It includes capture buffering. The independent audio clock exchange estimates the offset from a round-trip midpoint and refreshes approximately once per second. Until it syncs, the initial estimate excludes transit time. RTT includes scheduling time. These values exclude classification, rendering and display time. The four tap clips took 250–265 ms for classification in offline replay. The HUD uses the estimated original onset. No end-to-end Windows LAN benchmark has been performed.

## Source verification

Build each repository normally with its Windows CMake instructions. Building the Receiver GUI also builds the pop-out and copies signatures.txt. The audio protocol header is mirrored between the two source trees. Keep them identical when updating the format.

From Receiver/spike on Linux, run `g++ -std=c++20 -O2 tests/wire.cpp -o wire-test` and `./wire-test`. To add local UDP replay pass a directory with full.wav, half.wav, defuse_start_1.wav, defuse_start_2.wav and valorant_spike_plant_full.wav as the first argument. See SIGNATURES.md for recordings. The replay uses local sockets and controlled timestamps. It checks correctness, not network latency.
