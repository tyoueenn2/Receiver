# Receiver technical reference

Receiver is an AI-powered aim aligner for players with disabilities who find
precise mouse input difficult. This reference documents the application
pipeline, assistive input logic, and device contracts for developers and
integrators. For installation and practice mode, see
[Getting started](../GETTING_STARTED.md).

- [Pipeline and timing](#pipeline-and-timing)
- [Builds and runtime settings](#builds-and-runtime-settings)
- [Capture, inference, and model lifecycle](#capture-inference-and-model-lifecycle)
- [Wire protocols](#wire-protocols)
  - [Discovery](#lan-discovery), [video and clock sync](#uvf1-raw-frames-and-clock-synchronization), [crop negotiation](#uvn1-sender-resolution-synchronization), [cursor feedback](#uvp1-and-uvg1-cursor-and-display-feedback)
  - [Movement](#upx1-movement-and-persistent-synthetic-buttons), [click scheduling](#upc1-request-version-2), [release fence](#release-fence), [telemetry](#ups1-ups2-and-ups3-subscriptions)
  - [Capabilities](#upq1-and-upi1-device-capabilities), [ordered transactions](#upm1-and-upr1-ordered-transactions), [mouse history](#pi-mouse-history-protocol), [Python worker](#native-python-worker-protocol), [MAKCU serial](#makcu-serial-protocol)
- [Target selection and HSV matching](#target-selection-and-hsv-matching)
- [Prediction and movement](#prediction-and-movement), including [ABCurves](#abcurves-setup)
- [Activation, output, and automatic clicks](#activation-output-and-automatic-clicks)
- [Calibration and move, click, and return](#calibration-and-move-click-and-return), including [discrete training modes](#flick-aim-and-silent-aim)
- [Settings, preview, and data capture](#settings-preview-and-data-capture)
- [Metrics and diagnostics](#metrics-and-diagnostics)
  - [Timing boundaries](#timing-boundaries), [counters and troubleshooting](#counters-and-troubleshooting)
- [Benchmark procedures and recorded results](#benchmark-procedures-and-recorded-results)
  - [Linux Cloud results](#linux-cloud-loopback-run-2026-12-01), [Windows comparison](#windows-event-driven-comparison-2026-09-10), [detection latency matrix](#yolo11s-capture-to-detection-matrix), [physical deployment measurements](#physical-deployment-measurements)
- [Validation](#validation)

## Pipeline and timing

```text
FrameSender over UDP ─┐
                      ├─> latest complete frame ─> inference and/or HSV mask
Windows DXGI capture ─┘                                 |
                                                        v
           preview and frame collection <── frame + detections/mask
                                                        |
                                                        v
mouse input / Pi telemetry ──────────────> activation, selection, movement
                                                        |
                                                        v
                                     Raspberry Pi | Windows mouse | MAKCU
```

- The UDP receive worker owns the frame socket, reassembles fragments, tracks
  the active sender and its clock, and publishes the newest complete frame.
  Local Desktop Duplication runs inside the inference worker.
- The inference worker consumes the latest available frame at the configured
  FPS cap. It publishes matching frame, detection, and optional color-mask
  data. The output worker evaluates each new result at most once. The frame,
  session and settings epoch, and calculated deadline travel with the result
  so a late result cannot enable output after a transition.
- The output worker owns the long-lived device connection and arbitrates
  pointer movement, button commands, releases, and calibration transactions.
  It wakes for results and input events. Windows uses socket events and
  mouse messages. Linux uses `eventfd` and `poll`. The calibration worker
  handles measurements separately.
- The bounded frame pool has seven maximum-size buffers, including space
  for three incomplete frames. Under load, Receiver replaces pending frames
  and drops input when the pool is exhausted. The interface samples a preview
  at up to 30 Hz independently of the output cadence.

The main worker entry points and freshness checks live in [App](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/app.cpp).
See [timing boundaries](#timing-boundaries) and
[counters and troubleshooting](#counters-and-troubleshooting) for diagnostics.

## Builds and runtime settings

Receiver uses C++20 and CMake 3.24 or newer. Python 3.12 or newer runs the
native model worker and test peers. Windows builds use the Visual Studio 2022
desktop C++ toolchain and a Windows SDK. Linux presets use Ninja.

| Preset | Runtime |
| --- | --- |
| `windows-tests` | Windows desktop UI and headless runner. DirectX presentation, DXGI capture and local Windows input are available. |
| `linux-tests` | Linux headless runner with UDP frames and Pi or MAKCU output. |
| `linux-gui` | Adds the SDL2/OpenGL desktop UI and separate preview to the Linux build. |
| `windows-cuda`, `linux-cuda` | Add the TensorRT 10.x and CUDA backend. The SDKs and the GPU driver are deployed separately. The CUDA presets target the build GPU by default and accept an explicit `RECEIVER_CUDA_ARCHITECTURES` override. |

Use `cmake --preset <name>` followed by `cmake --build --preset <name>` to
build. The non-CUDA presets can use native `.pt` models with the Python
runtime installed. TensorRT builds add ONNX and serialized engine loading.
The Linux TensorRT preset can also build the SDL GUI with
`-DRECEIVER_GUI=ON`. See [platform prerequisites](BUILD.md).

The GUI loads machine-specific values from `user-settings/setup.json`.
`bind_ip` selects the local frame interface, `sender_ip` identifies the
allowed sending PC, and `pi_ip` identifies the proxy. Defaults bind the
receiver to `0.0.0.0`, use loopback peer addresses, and use UDP ports 5000
and 12345. The same file selects `makcu_port` and the `omni_*` Python
runtime settings. Reload machine changes while stopped. Headless reads
profiles and command-line overrides. Simulation with the mock Pi uses
loopback peers. See [setup keys](MACHINE_SETUP.md) and [CLI options](HEADLESS.md).

## Capture, inference, and model lifecycle

| Path | Contract |
| --- | --- |
| Preview only | The default desktop session opens the video receiver without loading a model or opening a mouse backend. It requests a 320×320 automatic crop and shows the last complete frame with Waiting, Live, or Stale status. |
| FrameSender or another UDP sender | UVH1 heartbeats establish the sender session on its configured endpoint. UVF1 carries fragmented packed RGB24 or BGRA32 images. UVC1/UVS1 exchanges bound the sender clock offset. UVN1 asks compatible senders for an exact centered BGRA crop at the active input size. |
| Windows local capture | DXGI Desktop Duplication reads an unscaled square from the selected display. Crop dimensions follow the active input size. Capture timestamps share Receiver's monotonic clock. A pointer-only update can refresh cursor feedback without refreshing the image or detection. |
| Native `.pt` | The YOLO-Omni Python worker loads a supported checkpoint and returns raw FP32 detections over an authenticated loopback socket. Receiver owns worker startup, cancellation, and cleanup. |
| `.onnx` and `.engine` | A TensorRT build creates or reuses an engine from ONNX or loads an existing engine. The input is batch-one square RGB. The decoder expects raw `[1, 4 + classes, candidates]` output and performs box decoding, class filtering, and same-class non-maximum suppression. |
| Practice and HSV-only sessions | Practice can supply a fixed example detection and simulated device input. HSV-only capture bypasses model loading and uses the configured capture size. |

UDP frames have a 20 ms assembly lifetime. The clock-offset bound and local
receive age provide separate checks against stale data. Model coordinates are
mapped back through the letterbox transform before control or preview uses them.
An input-size change is advertised only after the replacement model is validated
and warmed. A failed replacement keeps the previous validated model and crop.
A TensorRT backend can capture a CUDA Graph after warmup. Optional
`tensorrt_pipeline` overlaps two in-flight UDP frames with a separate upload
stream and one ordered execution context. The bounded frame pool can use
CUDA-pinned host memory and falls back to heap storage. See
[TensorRT performance checks](#tensorrt-performance-checks).
Model changes leave assistance disarmed so the user can inspect the new preview.

See the [sender contract](SENDER.md), [wire protocols](#wire-protocols),
[Windows capture guide](LOCAL_CAPTURE.md), [model workflows](MODEL_WORKFLOWS.md),
[YOLO-Omni worker](YOLO_OMNI.md), [TensorRT engine contract](ENGINE_FILES.md), and
[YOLO26 compatibility](../yolo26-compatibility.md).

## Wire protocols

Receiver uses separate capture, device, and worker channels. The frame socket receives capture
traffic. The device socket exchanges telemetry and commands with the Pi.
Native inference and ABCurves workers use separate loopback TCP streams. Local Windows
capture and local Windows or MAKCU mouse output replace the corresponding UDP
channel.

The UDP layouts below use network byte order, two's-complement signed
integers, byte offsets starting at zero, and one message per datagram.
`u8/u16/u32/u64` and `i8/i16/i32/i64` denote unsigned and signed widths.
Reserved bytes are zero. The LAN protocols use configured peers, session
checks, and echoed tokens for correlation. LAN traffic has no cryptographic
authentication or encryption.

| Channel | Default endpoint | Messages |
| --- | --- | --- |
| Video and capture control | Receiver UDP 5000 | `UVH1`, `UVF1`, `UVC1`/`UVS1`, `UVN1`, `UVP1`/`UVG1` |
| FrameSender discovery | Receiver UDP 39570 | `UVDQ`/`UVDA` |
| Pi device and capability discovery | Proxy UDP 12345 | `UPS*`/`UPT*`, `UPX1`, `UPC1`/`UPA1`, `UPQ1`/`UPI1`, `UPM1`/`UPR1`, `UPS3HIS1`/`UPH1`, `UPJ1` |
| Native model worker | Ephemeral Receiver TCP port on `127.0.0.1` | Launch token, length-prefixed JSON, raw frame and tensor payloads |

### Sender endpoint ownership

FrameSender uses one bound IPv4/UDP socket for heartbeats, frame fragments,
and all replies. Only a valid `UVH1` from Receiver's configured sender IP can
establish ownership. Receiver then identifies the peer by IP and port and
requires the current session ID. A healthy endpoint keeps ownership. A new
session or endpoint resets the clock, reassembly, and result state, and a
bounded retirement list rejects recently retired session IDs.

The sender increments its unsigned 32-bit frame sequence once per captured
frame. A candidate is newer when
`1 <= (candidate - previous) mod 2^32 <= 0x7fffffff`. Zero is valid after
wraparound. Each process or capture-session restart needs a new nonzero
session ID. A valid heartbeat is required within 100 ms for live UDP input.
Keep heartbeats and clock replies independent of capture and frame transmission.

```text
Sender                                      Receiver
  |------- UVH1 (establish session) ----------->|
  |<------ UVC1 (t0) ---------------------------|
  |------- UVS1 (t0, t1, t2) ------------------>|
  |<------ UVN1 (validated input dimensions) ---|
  |------- UVF1 (frame fragments) ------------->|
  |<------ UVP1 (cursor/crop query) ------------|
  |------- UVG1 (matching feedback) ----------->|
```

Clock, crop and cursor traffic run independently after ownership is
established. The diagram shows message directions and one possible order.

### LAN discovery

FrameSender sends `UVDQ` to UDP 39570 and Receiver answers with `UVDA` from
the discovery service. A search retries every 300 ms for 1,600 ms. Replies
return to the querying source endpoint. Matching results are deduplicated by
advertised address and service port, with a cap of 32.

| Offset | `UVDQ` query, 16 bytes | `UVDA` reply, 24 bytes |
| ---: | --- | --- |
| 0 | Four-byte magic `UVDQ` | Four-byte magic `UVDA` |
| 4 | Version `u8=1` | Version `u8=1` |
| 5 | Reserved `u8=0` | Reserved `u8=0` |
| 6 | Reserved `u16=0` | Video port `u16`, nonzero |
| 8 | Nonzero nonce `u64` | Echoed nonce `u64` |
| 16 | — | Bound IPv4, four bytes. Zero uses reply source IP. |
| 20 | — | Reserved `u32=0` |

Discovery leaves the configured sender IP and session ownership alone. Pi
discovery sends read-only `UPQ1` probes to the configured proxy port, including
broadcasts on active IPv4 interfaces and loopback. `UPI1` can advertise a
device while its USB endpoint is still unavailable. See [LAN discovery setup](DISCOVERY.md).

### UVF1 raw frames and clock synchronization

UVF1 uses the existing 48-byte header followed by one fragment of the selected payload:

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 4 | ASCII `UVF1` |
| 4 | 1 | Version 1 |
| 5 | 1 | Format: 1 RGB24, 2 BGRA32, 3 RGB565, 4 JPEG 98 |
| 6 | 2 | Header length 48 |
| 8 | 8 | Nonzero sender session |
| 16 | 4 | Frame sequence modulo 2^32 |
| 20 | 8 | Sender monotonic capture time, ns |
| 28 | 2 | Width |
| 30 | 2 | Height |
| 32 | 4 | Complete encoded frame length |
| 36 | 2 | Fragment index |
| 38 | 2 | Fragment count |
| 40 | 4 | Payload byte offset |
| 44 | 2 | Fragment stride |
| 46 | 2 | Reserved, zero |
| 48 | variable | Encoded payload bytes |

Rows are tightly packed, top to bottom, with dimensions from 1 to 1024.
For the original formats, payload size is `width × height × channels`. Pixel format 1 uses three
bytes per pixel in RGB order. Format 2 uses four in BGRA order. Alpha is
carried and ignored by inference.


### Optional compressed frames

The 48-byte UVF1 header and UVN1 crop request stay unchanged. A capable Receiver
also sends a 16-byte UVT1 datagram alongside UVN1 roughly every 250 ms.
Bytes 0–3 are ASCII UVT1, byte 4 is 1, byte 5 is 3 (bits 0 and 1 together),
bytes 6–7 are zero and bytes 8–15 are the current big-endian session ID.
Only this exact advertisement on the connected control endpoint enables extended
transmission for one second. Unrecognized or missing capabilities leave the
Sender on BGRA for either extended selection. Raw selections never change.

- Format 3 is RGB565, two bytes per pixel, little-endian, red in bits 15–11,
  green in 10–5, blue in 4–0. Expand with zero low bits.
- Format 4 is one complete baseline 8-bit JPEG per frame, 4:2:0, Sender quality 98.
  The encoded byte count must be at most 4 MiB. Receiver checks declared dimensions,
  sampling, JPEG boundaries and decoder status. Bad frames do not replace good frames.
- Fragment lengths and counts use encoded bytes. Capture size and timestamp
  describe the original crop. Both formats decode to RGB24 before publication.

The fragment equations use frame length `N`, stride `S` in 1,024–1,352,
and zero-based index `i`.

```text
count          = ceil(N / S)               (at most 4096)
offset         = i * S                     (0 <= i < count)
payload_bytes  = min(S, N - offset)
datagram_bytes = 48 + payload_bytes        (at most 1400)
```

Session, sequence, capture timestamp, format, dimensions, stride, and count
must agree across fragments. The receiver accepts reordered fragments and
identical duplicates. Conflicting duplicate bytes invalidate the assembly.
Incomplete frames expire after 20 ms. There are no frame retransmissions.
Publication of a complete newer frame retires older incomplete assemblies.

For capacity planning, a 320×320 RGB24 frame at stride 1,352 has 307,200
pixel bytes in 228 datagrams. At 120 FPS that is 27,360 datagrams/s and
305.4 Mb/s including the UVF1 headers. The same size in BGRA32 uses 303
datagrams per frame, or 72,720 datagrams/s and 814.4 Mb/s at 240 FPS.
These are calculated UDP payload budgets before IP, UDP, and link overhead.

Auxiliary datagrams

- `UVH1 | reserved:u32=0 | sender_session:u64` (16 bytes), sent every 50 ms.
- `UVC1 | reserved:u32=0 | sender_session:u64 | t0:u64` (24 bytes).
- `UVS1 | reserved:u32=0 | sender_session:u64 | t0:u64 | t1:u64 | t2:u64` (40 bytes).

Receiver sends a clock request every 250 ms. `t0` and `t3` are its send
and receive times. `t1` and `t2` are the sender's request receipt and reply
send times. All four are monotonic nanoseconds. The sender echoes `t0`
and the session. Receiver rejects unmatched replies, invalid timestamp
ordering, or exchanges longer than 50 ms and expires the last valid bound
after two seconds.

For sender clock minus Receiver clock, nonnegative transit times give the
offset interval `[t2 - t3, t1 - t0]`. The UI clock uncertainty is the full
width of that interval. At Receiver time `now`, a frame captured at
sender time `capture` has this upper age estimate:

```text
age_upper = now - capture + (t1 - t0) + drift_since_sync + 100 us
drift_since_sync = (now - last_valid_sync_receipt) * 200 ppm
```

Receiver computes a frame deadline from the configured maximum age
(default 50 ms), the age upper bound, and an additional drift allowance for
that horizon. It separately checks elapsed time from first fragment receipt,
and the output worker rechecks the deadline immediately before submission.
For local capture the timestamps already share Receiver's clock. Preview
and connection status can be present while synchronization or frame age
still prevents assistance.

### UVN1 sender resolution synchronization

After a valid UVH1 establishes the active sender endpoint and the model has loaded,
Receiver sends this exact 24-byte request from the frame socket to that endpoint:

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 4 | ASCII `UVN1` |
| 4 | 1 | Version 1 |
| 5 | 1 | Requested format 2, BGRA32 |
| 6 | 2 | Reserved, zero |
| 8 | 8 | Current nonzero sender session |
| 16 | 2 | Requested width, 1–1024 |
| 18 | 2 | Requested height, 1–1024 |
| 20 | 4 | Reserved, zero |

Both dimensions match the active, validated model input size. Model-free mode uses
the configured capture size. Preview-only sessions request a 320×320 crop. Receiver sends immediately when the active size or
sender session changes, then repeats every 250 ms while heartbeats remain fresh.
A pending or failed model replacement retains the previous size; unvalidated
startup settings are not advertised. Receiver restart establishes a new request
from the next sender heartbeat.

FrameSender follows these requests by default, waiting for the first request
before sending an exact, unscaled BGRA center crop. It validates the connected
Receiver endpoint, session, version, format, length, reserved fields, and size.
UVF1 headers report the actual applied shape and format. Senders that do not
support negotiation or use a manual override may ignore UVN1: Receiver still
accepts their valid RGB24/BGRA32 frames at their chosen dimensions. This request
does not change the inference FPS limit or the sender's manual FPS cap.

### UVP1 and UVG1 cursor and display feedback

Receiver sends `UVP1` about every 20 ms while the sender is present. This
uses the video socket and the current sender session. The request is 24 bytes
with magic at 0, version `u8=1` at 4, three reserved bytes, session `u64` at
8, and a nonzero token `u64` at 16.

| Offset | Bytes | `UVG1` response field |
| ---: | ---: | --- |
| 0 | 4 | ASCII `UVG1` |
| 4, 5 | 1 each | Version 1 and flags. Bits 0–2 mark valid cursor data, cursor visibility, and frame geometry present. |
| 6 | 2 | Reserved |
| 8, 16 | 8 each | Sender session and echoed request token |
| 24 | 8 | Sender monotonic sample time in ns |
| 32, 36 | 4 each | Sample sequence and display/crop generation |
| 40, 44 | 4 each | Cursor X/Y in signed physical desktop pixels |
| 48, 52, 56, 60 | 4 each | Display left/top/width/height as `i32` |
| 64, 68, 72, 76 | 4 each | Crop left/top/width/height as `i32` |
| 80, 84 | 4 each | Associated frame sequence and reserved word |
| 88, 96 | 8 each | Associated frame capture timestamp in ns and display ID |
| 104 | 8 | Reserved |

The reply is 112 bytes. Receiver checks sender endpoint, session, a recent
issued token within 200 ms, valid geometry, and increasing sample sequence.
Desktop control needs fresh cursor feedback within 100 ms. Mapping an image
point onto the desktop also requires a matching frame sequence. Cursor-only
feedback can keep arriving on a static desktop and supports calibration
independently of new image frames.


### UPX1 movement and persistent synthetic buttons

UPX1 is exactly 16 bytes:

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 4 | ASCII `UPX1` |
| 4 | 4 | Sequence modulo 2^32 |
| 8 | 2 | Relative X, signed |
| 10 | 2 | Relative Y, signed |
| 12 | 1 | Wheel, signed |
| 13 | 1 | Horizontal pan, signed |
| 14 | 1 | Complete persistent injected-button mask |
| 15 | 1 | Reserved, zero |

Button usages 1–8 map to bits `1 << (usage - 1)`. The mask is Receiver's entire desired persistent synthetic state, never a delta. Every ordinary movement takes a fresh snapshot and repeats it. Physical UPT buttons are never copied or ORed into the mask; the Pi independently merges physical, persistent, and scheduled-click state.

Every datagram receives a fresh sequence number, including button transitions, zero-motion releases, held-button heartbeats, and release snapshots. Zero is valid after `0xffffffff`. X/Y and wheel/pan respect wire and HID limits.

Receiver can send button transitions with zero movement. A nonzero persistent mask is refreshed by a zero-motion heartbeat every 75 ms from the Pi-output worker. A zero mask with no transition or release pending has no heartbeat.

### UPC1 request version 2

Receiver emits only the public 40-byte version-2 request. The obsolete private 32-byte request is neither emitted nor accepted.

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 4 | ASCII `UPC1` |
| 4 | 1 | Version 2 |
| 5 | 1 | Operation: 1 Schedule, 2 ReleaseAll |
| 6 | 1 | HID usage 1–8; zero for ReleaseAll |
| 7 | 1 | Reserved, zero |
| 8 | 8 | Nonzero random client session |
| 16 | 8 | Nonzero monotonically increasing command ID |
| 24 | 4 | Click count |
| 28 | 4 | Press duration, microseconds |
| 32 | 4 | Release-completion-to-next-press gap, microseconds |
| 36 | 4 | Reserved, zero |

Schedule validation is usage 1–8, count 1–10,000, positive press duration no greater than five seconds, press duration not below the UPT3 endpoint poll interval, and interval zero through 60 seconds. ReleaseAll uses zero for usage, count, and both durations. Version-2 scheduling is rejected locally unless valid, ready UPT3 endpoint timing is known.

Timing is writer-relative: press duration begins only after the Pi USB writer successfully completes the press report, and the interval begins after successful release completion. The Pi maintains scheduled buttons independently of UPX1 persistent state, so movement and hold heartbeats cannot cancel a schedule. A click on a persistently held same button is rejected; different-button holds and schedules may coexist.

### UPA1 response version 2

UPA1 is exactly 48 bytes. The obsolete 32-byte response is rejected as malformed.

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 4 | ASCII `UPA1` |
| 4 | 1 | Version 2 |
| 5 | 1 | Status |
| 6 | 1 | Button usage |
| 7 | 1 | Reserved, zero |
| 8 | 8 | Client session |
| 16 | 8 | Command ID |
| 24 | 4 | Accepted clicks for this command |
| 28 | 4 | Completed clicks for this command |
| 32 | 8 | Nonzero Pi server epoch |
| 40 | 2 | Scheduler queue depth |
| 42 | 2 | Reserved, zero |
| 44 | 4 | Reserved, zero |

Statuses are 1 Accepted, 2 Duplicate, 3 Completed, 4 Busy, 5 QueueFull, 6 UnsupportedButton, 7 Invalid, 8 Cancelled, 9 ButtonActive, 10 NotReady, and 11 StaleCommand.

Receiver constructs immutable request bytes once. Before acceptance, no-response retries use the same bytes and ID after 50 ms. QueueFull retains the same command and backs off 25 ms, 50 ms, then 75 ms capped. After Accepted or Duplicate, Receiver continues same-ID status/lease requests at least every 75 ms until terminal. Command N+1 is not transmitted before N is known Accepted, Duplicate, or Completed. Duplicate/reordered responses cannot double-count transitions, and aggregate telemetry counters are never used to infer command completion.

Responses are accepted only from the configured Pi endpoint, for version 2, the current client session, a known already-sent ID, and the telemetry-confirmed server epoch. Completed means the final release completed successfully in the Pi USB writer. A Schedule `ButtonActive` with zero accepted/completed counts is rejection before acceptance. `ButtonActive` with `accepted == requested` and `completed < accepted` is a legitimate post-acceptance termination caused by physical-button interference. `Cancelled` can likewise retain accepted and partial-completion counts. Receiver preserves the greatest observed progress, counts acceptance once even when the terminal response is the first ACK received, and records post-acceptance `ButtonActive` separately from pre-acceptance rejection. Partial accepted counts, completed greater than accepted, and a failed terminal status claiming every click completed are impossible and fail closed.

Busy, QueueFull, UnsupportedButton, NotReady, Invalid, and StaleCommand are pre-acceptance statuses and require zero counts. Invalid, StaleCommand, malformed responses, and impossible per-command counts trigger Receiver's fail-closed Pi protocol path.

The command statuses refer to different parts of the pipeline.

- **Submitted locally** means Receiver placed the request in its bounded local queue.
- **Accepted by Pi** means the Pi confirmed the request and will deduplicate retries.
- **Completed by USB writer** means the writer reported a successful final release.
- None alone proves that the physical USB link delivered the report or that the destination application consumed it.

### Release fence

Manual ReleaseAll, GUI disarm, shutdown, sender loss/restart, stale or invalid Pi telemetry, Pi socket/protocol error, GPU/inference failure, restart-required configuration change, server-epoch change, and existing fail-closed transitions use the same manager routine. It immediately clears manual/scoped desired ownership, invalidates guards, cancels local clicks, records the reason, wakes the worker, and ensures one version-2 ReleaseAll is fenced. Repeated release triggers coalesce onto the existing obligation and at most one three-snapshot batch; they do not grow an unbounded release queue.

The worker sends ReleaseAll before normal work. No-response timeouts and nonterminal Busy/QueueFull/NotReady responses retry the exact immutable bytes and ID. The audited Pi can cache a terminal `Cancelled` for a release that lost endpoint readiness. Retrying that ID can never succeed, so Receiver atomically replaces it under the still-closed fence with a same-session, strictly higher command ID. Only creation of that replacement supersedes the old obligation. Delayed replies for superseded IDs are ignored and cannot open the fence; only valid Completed for the current replacement can do so. A confirmed server-epoch change instead retires all old-session work and creates a new-session release fence.

The worker also sends three best-effort UPX1 zero-motion, zero-wheel, zero-pan, zero-mask snapshots with fresh sequence numbers. Later presses remain behind the fence. Shutdown gives the worker up to 100 ms to deliver and retry this work. A UPA1 Completed response is the only evidence used to label ReleaseAll completed by the writer; the three UPX1 snapshots are not scheduled-click completion proof. If the socket is unavailable, desired local state remains zero and the Pi's 250 ms watchdog is the final fallback.

### UPS1, UPS2, and UPS3 subscriptions

All subscriptions are 24 bytes:

`magic[4] | reserved:u32=0 | receiver_session:u64 | token:u64`

Both IDs are nonzero. Receiver renews the selected subscription every 20 ms. The Pi subscription lifetime remains 100 ms, while Receiver requires both receipt and an echoed token issued for that exact protocol version within 50 ms. A UPS1 token cannot validate UPT3, and a UPS3 token cannot validate UPT1. Packets must also come from the configured Pi endpoint, echo the current Receiver client session, and satisfy the server-epoch and sequence rules below.

At startup or after confirmed peer loss/server-epoch change, Receiver probes UPS3 for 100 ms and then selects UPS1 if UPT3 is unavailable. While UPS1 is healthy, Receiver keeps renewing it and sends one-shot UPS3 upgrade probes in the background. A probe has a distinct token and a 50 ms response window; failed probes use bounded exponential backoff beginning at 250 ms and capped at 4 seconds. A probe does not reset the UPT1 gate, physical-button state, output flow, or release fence. When UPT1 first recovers after an outage, the next UPS3 attempt is accelerated. Specific unknown/unsupported replies are expected during probing and do not disable UPT1.

Only a valid UPT3 response for the currently outstanding UPS3 token can upgrade a healthy UPT1 session. Delayed responses for older probes, wrong-version token echoes, unexpected peer/client packets, and unsolicited UPT3 packets are rejected. A confirmed upgrade switches renewals to UPS3, resets the physical-motion baseline before consuming the new cumulative sample, and refreshes UPT3 endpoint timing used by scheduled clicks. A server-epoch change still invokes the normal fail-closed release/session-rotation path before telemetry is re-established.

Receiver uses UPT3 for full device telemetry and UPT1 for reduced-capability fallback. Deployed 80-byte UPT2 encoders use conflicting layouts with no wire discriminator.

### UPT1 compatibility

UPT1 remains exactly 56 bytes:

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 4 | ASCII `UPT1` |
| 4 | 1 | Ready flag |
| 5 | 1 | Physical button mask only |
| 6 | 2 | Reserved, zero |
| 8 | 8 | Receiver session |
| 16 | 8 | Pi server epoch |
| 24 | 8 | Echoed token |
| 32 | 4 | Telemetry sequence modulo 2^32 |
| 36 | 4 | Native X minimum, signed |
| 40 | 4 | Native X maximum, signed |
| 44 | 4 | Native Y minimum, signed |
| 48 | 4 | Native Y maximum, signed |
| 52 | 4 | Reserved, zero |

UPT1 provides basic device readiness and button state.

### UPT2 compatibility

The canonical UPT2 is 80 bytes. Bytes 0–55 use the UPT1 layout with magic `UPT2`; offsets 6–7 and 52–55 are reserved and zero. Its extension is:

| Offset | Bytes | Field |
|---:|---:|---|
| 56 | 8 | Mouse endpoint/layout generation |
| 64 | 8 | Pi monotonic sample time, ns |
| 72 | 2 | Last physical relative X, signed |
| 74 | 2 | Last physical relative Y, signed |
| 76 | 4 | Physical motion age, microseconds; `0xffffffff` if none |

The canonical decoder is covered for explicit packet compatibility. Receiver negotiates UPT3 or UPT1 for live telemetry.

`usb-proxy-udp` revision `ef4abe246a614bd22cc21116fd14ecc885edbb60` emits a different 80-byte packet: persistent/scheduled masks at 6–7, physical deltas at 52/56, click counters at 60/64, active/queued counts at 68/70, and generation at 72. That layout is unsupported and representative golden packets are rejected. Because a quiet packet can overlap valid canonical values, packet contents cannot safely identify which same-size layout was intended. Receiver therefore does not guess or request UPT2 from this proxy; it uses that proxy's UPT3 implementation.

Receiver also accepts its legacy 88-byte cumulative UPT2. Bytes 0–55 again match UPT1 except for the magic:

| Offset | Bytes | Field |
|---:|---:|---|
| 56 | 8 | Mouse endpoint/layout generation |
| 64 | 8 | Pi monotonic sample time, ns |
| 72 | 4 | Cumulative physical X modulo 2^32 |
| 76 | 4 | Cumulative physical Y modulo 2^32 |
| 80 | 4 | Physical motion age, microseconds; `0xffffffff` if none |
| 84 | 4 | Reserved, zero |

Packet length distinguishes the two decoder formats. The 88-byte cumulative counters contain physical movement and remain covered for offline compatibility.

### UPT3 full telemetry

UPT3 is exactly 128 bytes:

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 4 | ASCII `UPT3` |
| 4 | 1 | Ready flag |
| 5 | 1 | Physical button mask only |
| 6 | 1 | Applied persistent injected mask |
| 7 | 1 | Applied scheduled-click mask |
| 8 | 8 | Receiver session |
| 16 | 8 | Pi server epoch |
| 24 | 8 | Echoed token |
| 32 | 4 | Telemetry sequence modulo 2^32 |
| 36 | 4 | Native X minimum, signed |
| 40 | 4 | Native X maximum, signed |
| 44 | 4 | Native Y minimum, signed |
| 48 | 4 | Native Y maximum, signed |
| 52 | 4 | Endpoint poll interval, microseconds |
| 56 | 8 | Mouse endpoint/layout generation |
| 64 | 8 | Pi monotonic sample time, ns |
| 72 | 8 | Cumulative physical X, signed |
| 80 | 8 | Cumulative physical Y, signed |
| 88 | 4 | Physical motion age, microseconds; `0xffffffff` if none |
| 92 | 4 | Epoch accepted-click total |
| 96 | 4 | Epoch completed-click total |
| 100 | 2 | Active sequence count |
| 102 | 2 | Queued sequence count |
| 104 | 4 | Physical reports received |
| 108 | 4 | Physical reports submitted |
| 112 | 2 | Endpoint/output queue depth |
| 114 | 2 | Pending synthetic-item depth |
| 116 | 4 | Superseded synthetic movement count |
| 120 | 4 | USB writer failure count |
| 124 | 4 | Reserved, zero |

Receiver validates exact size, reserved bytes, session/token/epoch, readiness-dependent endpoint and generation values, axis ranges, monotonic sequence/sample time, and consistent counters before use. Duplicate/reordered telemetry is rejected by the modulo-2^32 half-range rule.

A telemetry-confirmed server-epoch change discards old pending state, increments the reset metric, clears persistent desired state, treats old ReleaseAll work as fenced by the restart, rotates to a new nonzero random click-client session with command numbering reset, starts a new ReleaseAll fence, and reprobes UPS3. Old click commands are never resubmitted, and delayed old-session/old-epoch responses are ignored.

### Socket ownership and test scope

One long-lived nonblocking UDP socket carries UPS subscriptions, UPT telemetry, UPX1, UPC1/UPA1, and the capability and ordered transaction packets. This preserves the source IP/port used by the Pi ownership lease. Inference, control, GUI, and API callers only validate/enqueue and wake the worker; they do not sleep or perform socket I/O.

The deterministic tests use an independent fake Pi/proxy and virtual-time state-machine checks. They validate Receiver framing, ordering, retry, freshness, state separation, and status accounting. They do not establish Raspberry Pi, Raw Gadget, real-mouse, physical USB, GPU, or destination-application reliability.

### UPQ1 and UPI1 device capabilities

The `UPQ1` query is 24 bytes, with magic and version 1 at offsets 0 and 4,
feature at offset 5, two zero bytes, and nonzero `u64` session and token at
offsets 8 and 16. Feature 0 requests ordered movement, 1 timed movement,
and 2 fixed pixel steps.
The reply describes the Pi process and the current HID endpoint. Receiving it
does not acquire the movement lease.

| Offset | Bytes | `UPI1` response field |
| ---: | ---: | --- |
| 0 | 4 | ASCII `UPI1` |
| 4, 5, 6, 7 | 1 each | Version 1, ready flag, supported-button mask, feature level |
| 8, 16 | 8 each | Echoed session and token |
| 24, 32 | 8 each | Server epoch and endpoint generation |
| 40 | 4 | Endpoint poll interval in microseconds |
| 44, 48, 52, 56 | 4 each | Signed endpoint X min/max and Y min/max |
| 60 | 4 | Reserved |
| 64 | 8 | HID layout fingerprint |
| 72, 76 | 4 each | Maximum segments per direction, 32, and reserved |

An ordered action needs a ready capability sample within 500 ms. Its epoch
and generation bind the command to the current device. A saved calibration
uses the stable layout fingerprint and poll interval to check compatibility.

### UPM1 and UPR1 ordered transactions

`UPM1` executes a movement-only probe or a move, click, and return
transaction. It is distinct from the latest-value `UPX1` movement path and
the scheduled-click `UPC1` path.

| Offset | Bytes | `UPM1` request field |
| ---: | ---: | --- |
| 0 | 4 | ASCII `UPM1` |
| 4, 5, 6, 7 | 1 each | Version, operation, flags, button usage |
| 8, 16, 24, 32 | 8 each | Client session, command ID, expected server epoch, expected generation |
| 40, 44 | 4 each | Signed relative X/Y counts, −32767 through 32767 |
| 48, 52, 56 | 4 each | Settle time, press time, return delay in microseconds. Each is at most one second. |
| 60, 64 | 4 each | Execution budget, 1,000–5,000,000 µs, and midpoint wait limit up to 2,000,000 µs |
| 68 | 4 | Outward movement duration in microseconds for timed movement, up to 200,000 |
| 72 | 8 | Latest admission time on the proxy's monotonic clock in ns for timed movement |
| 80 | 4 | Fractional path step in version 2 only, scaled to `UINT32_MAX` |

Version 1 is 80 bytes and version 2 with fixed steps is 84 bytes.
Operations are Execute 1, Continue 2, Cancel 3, and Query 4. Flag bit 0
requests midpoint wait and requires a positive wait limit. Bit 1 selects
timed movement. For ordinary version 1 movement, offsets 68–79 are zero.
Timed movement requires a nonzero expiry and may use button 0 or 1.
Button 0 means movement only, with timed movement stopping at the written
position. Non-timed transactions accept button usages 0–8. Version 2 supports
up to 1,024 fixed steps.
Retry an unchanged request under the same ID. Continue, Cancel, and Query
change only the operation of the existing command. The proxy checks a shared
command-ID space across `UPM1` and `UPC1`. A timed-out or cancelled midpoint
can skip the click and attempt the bounded return. The whole budget includes
midpoint wait. Retries renew the 250 ms ownership lease.

| Offset | Bytes | `UPR1` response field |
| ---: | ---: | --- |
| 0 | 4 | ASCII `UPR1` |
| 4, 5, 6, 7 | 1 each | Version 1, status, stage, flags |
| 8, 16, 24, 32 | 8 each | Session, command ID, server epoch, endpoint generation |
| 40, 44 | 4 each | Signed outward X/Y counts actually written |
| 48, 52 | 4 each | Signed return X/Y counts actually written |
| 56, 60 | 4 each | Signed residual X/Y counts, outward plus return |
| 64 | 8 | Pi monotonic progress timestamp in ns |
| 72 | 24 | Reserved |

The reply is 96 bytes. Flags 1, 2, and 4 record uncertain in-flight
displacement, successful press, and successful release. Stage values 0–9 are
Idle, Out, Settle, Waiting, Press, Hold, Release, Delay, Return, and Done.
Status values 1–15 are Accepted, Active, Completed, Busy, QueueFull, Invalid,
NotReady, Stale, ButtonActive, Interrupted, Cancelled, Timeout, WriterFailed,
EndpointChanged, and Range. Accepted and Active are the ongoing states.
Busy or QueueFull can reject before admission. Terminal results for admitted
commands are cached under the proxy's bounded retention rules. A late reply
can't restart the transaction.

The proxy reserves movement and release capacity before admission. The
click's hold time starts after the writer completes the press, and the
return delay starts after it completes the release. A writer error, endpoint
change, timeout, physical interruption, or ReleaseAll can leave nonzero or
uncertain residual movement. Interpret the status, residual, and flags together
with independent cursor feedback. See
[proxy usage and writer behavior](https://github.com/tyoueenn2/usb-proxy-udp/blob/main/USAGE.md).

### Pi mouse-history protocol

The Pi history reply contains 164 consecutive one-millisecond physical
mouse delta pairs. It supplies the ABCurves worker's input. The steering
command uses the sample time and current device identity to bound its lifetime.

| Datagram | Layout in network byte order |
| --- | --- |
| `UPS3HIS1` (24 bytes) | Eight-byte magic, client session and token as two `u64` values. |
| `UPH1` (704 bytes) | Four-byte magic, four zero bytes, session, token, epoch, generation and final sample time in ms as five `u64` values, then 164 signed `i16` XY pairs. |
| `UPJ1` (64 bytes) | Four-byte magic, steering angle in hundredths of a degree as `u16`, mode as `u8`, one zero byte, session, token, epoch, generation, sample and expiry in ms as six `u64` values, then signed `i16` aim and tangent XY pairs. |

Steering modes 0, 1, and 2 represent directional, inner, and hold. Ordinary
commands expire within 20 ms of their sample. A zero-angle directional
packet with zero times and vectors clears steering. See
[the codec](https://github.com/tyoueenn2/Receiver/blob/HEAD/include/receiver/mouse_history_protocol.hpp).

### Native Python worker protocol

Receiver launches one Python worker for the active native-model backend.
The worker connects to an ephemeral TCP listener on `127.0.0.1` and sends the
eight-byte big-endian token from its launch arguments. The rest of the control
stream uses UTF-8 JSON objects, each prefixed with a big-endian `u32` byte
count between 1 and 65,536. Read the specified length even when TCP splits
it across reads.

1. Receiver sends a version-1 load request with the checkpoint, optional
   source checkout, input size, automatic-size flag, and device. The worker
   returns ready, native size, class names, backend description, and memory
   figures once the model is loaded and warmed. Load has a 120-second limit.
2. For each inference, Receiver sends JSON with width, height, pixel format,
   and byte count, followed by exactly that many tightly packed RGB24 or BGRA32
   bytes. Image dimensions are 1–1024 per axis.
3. The worker returns JSON with `status=result`, class count, candidate count,
   and `inference_ms`, then the raw tensor as **little-endian FP32** in
   `[1, 4 + classes, candidates]` order. Receiver checks the class count,
   1–100,000 candidates, and a maximum of 16,777,216 output floats.
   A frame exchange has a ten-second limit.
4. A worker error reply carries `status=error` and a message. Receiver
   includes the worker log path in the failure and owns cleanup of the socket
   and process.

See [worker runtime and checkpoint setup](YOLO_OMNI.md) and
[the Python worker](../../tools/yolo_omni_worker.py).

### MAKCU serial protocol

The serial backend opens at 115,200 baud and negotiates 4,000,000 baud
with eight data bits, no parity, one stop bit, and no flow control.
Movement uses ASCII `km.move(dx,dy)` followed by CRLF, with each axis
bounded to −32767 through 32767. `km.buttons(1)` enables physical button
reporting. The parser accepts legacy raw five-bit masks and newer
`km.`-prefixed reports, including records split across reads.

Tagged `km.version()` probes correlate replies with the current connection.
The backend also accepts legacy `km.MAKCU` version replies. The initial
response deadline is 500 ms and a response gap over 250 ms stops output.
Serial write waits are bounded to 10 ms. Disconnection or write failure
ends movement until the device is reconnected and the session is restarted.
See [serial setup and pseudo-terminal tests](MAKCU.md).

## Target selection and HSV matching

### Model targets

**Targeting** controls eligible classes, minimum confidence, priority,
persistence, aim position, and search radius. The reference point defaults to
the image center. A custom reference uses capture pixels. For a model box, the
aim point is `box_origin + box_size * aim_fraction + pixel_offset` on each axis.
The controller tests that point against the active search circle and ranks
eligible boxes by closest point to the reference or highest confidence.

With **Keep current target** enabled, the controller uses recent box motion and
capture timestamps to estimate where the target should appear in the next
frame. It selects the nearest eligible box of the same class that overlaps the
estimate enough. A positive **Match distance** also allows a center-to-center
match within that distance. If a track loses its match, corrections pause for
up to 80 ms from the last match before the controller can pick another target.
Holding the configured dynamic search-area button substitutes the alternate
radius. Activation still follows the settings on the **Activation** page.

### Class preference

| Preference type | Selection order |
| --- | --- |
| **Off** | Select using the normal class filter, priority, and persistence. |
| **Whenever available** | Give eligible preferred detections their own selection pass. If none qualify, select normally. A newly eligible preferred detection can replace a locked normal target. |
| **Near the normal target** | First choose a normal detection, excluding the preferred class. Then search for the preferred class near that specific box. Keep the normal target when no preferred detection qualifies. A lost normal target pauses corrections during reacquisition. |

The preferred class survives the decoder's normal class filter. It must still
pass confidence, search-radius, and duplicate suppression checks. In the
proximity mode, association distance is the Euclidean distance from the
preferred box center to the nearest point of the selected normal rectangle,
with zero distance for an interior center. The default maximum is 32 capture
pixels. Eligible matches retain a matching preferred lock or rank by distance
to the normal box's aim point. The normal lock survives transitions between the
normal box and its associated preferred box. Overlapping boxes can make this
geometric association ambiguous.

Profiles store `class_id`, `class_name`, `mode`, and
`max_distance` inside the `class_preference` object. Mode `0` means whenever
available, mode `1` means near the normal target, and class ID `-1` disables
preference. An absent preference defaults to disabled. Saved class names remap
IDs when model labels are reordered. Missing preferred labels disable the
saved preference. Use **Preferred class ID** when model names are unavailable.
See [controller selection](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/control.cpp) and
[model preferences](MODEL_WORKFLOWS.md#saved-preferences-and-libraries).

### HSV targets

| Target source | Result |
| --- | --- |
| **Model** | Use the selected model box and its configured aim point. |
| **HSV color only** | Choose the topmost eligible matching pixel from the image. A frame with no eligible match produces no target. **Capture size** controls local crop size or the size requested from FrameSender. |
| **Model + HSV color** | Select a model box first, then choose the topmost eligible matching pixel within that box. Use the original box aim point if no pixel qualifies. |

The HSV matcher scans packed RGB/BGRA once per frame and shares an immutable
bit mask with the controller and preview. Hue uses degrees from 0 to 360.
Saturation and value use 0 to 100 percent. Bounds are inclusive, hue wraps when
minimum exceeds maximum, and alpha is ignored. The default color range is
330–30° hue, 60–100% saturation, and 50–100% value.

Pixel centers are ranked by increasing image Y, then horizontal distance from
the reference, then increasing X. Color offsets use capture pixels with positive
X right and positive Y down. They replace the box offsets on a color match.
Offsets clamp to the frame in HSV-only mode and to the selected box in hybrid
mode. The final point must satisfy the active radius. **Show color aim in
preview** displays the match count and selected point, including the hybrid
fallback. A stray topmost pixel can change the selected point.

The saved `color.mode` values `0`, `1`, and `2` map to Model, HSV color only,
and Model + HSV color. The headless overrides are
`--target-mode model|color|model-color`. The nested `color` object stores
`min_h`/`max_h`, `min_s`/`max_s`, `min_v`/`max_v`,
`offset_x`/`offset_y`, and `preview`. Older profiles default to Model mode.
Changing the source during a session disarms assistance. Model switches keep
the selected color settings. See [HSV matching and scan geometry](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/color.cpp).

## Prediction and movement

### Prediction and correction order

**Predict target movement** offers a Kalman filter, exponentially smoothed
velocity, or an average of up to five recent velocity samples. Prediction uses
capture timestamps. Lead time, lead multiplier, and maximum lead distance
control the extrapolation. The controller clamps the predicted point to the
image and the active search circle. A changed or missing target, deactivation,
stale data, or a sample gap over 100 ms resets the applicable state. See
[prediction filters](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/prediction.cpp).

The ordinary correction pipeline subtracts the reference point, applies the
dead zone and per-axis gain, shapes the movement, smooths it, applies directional
strength, clamps against the per-update and device axis limits, and truncates to
integer device units with fractional carry. The dead zone and a zero direction
multiplier clear stored smoothing and fractional state. A change of target,
deactivation, stale input, or applicable settings change resets the controller.

Time-based smoothing uses an exponential factor based on elapsed time. The EMA
option uses a fixed response per update, so its feel depends on update rate.
Shaping operates on each current correction. No future path points are queued.

| Movement path | Effect when shaping is enabled |
| --- | --- |
| Direct | Use the straight correction. |
| Curved | Apply a cubic Bézier perpendicular bend over the configured build-up time. |
| Ease in | Scale strength from zero using elapsed progress and the configured exponent. |
| Adaptive | Reduce strength near the selected point, reaching full strength at the configured approach distance. |
| Smooth noise | Interpolate bounded random variation perpendicular to the correction. |
| Minimum jerk | Replan a smooth correction toward the current aim point on each fresh result. |
| Guidance and hold | Add small targetward corrections and soften outward hand movement near the aim point. |

Small random variations add bounded jitter at a selectable interval. Noise
and jitter fade inside 20 capture pixels and stop in the dead zone. See
[correction implementation](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/control.cpp) and
[settings types](https://github.com/tyoueenn2/Receiver/blob/HEAD/include/receiver/control.hpp).

### Minimum jerk

Under **Movement → Customize movement path → Path style**, choose **Minimum
jerk**. The **Planning horizon** defaults to 140 ms and accepts 60–300 ms.
Sensitivity and the optional direction multiplier set the goal in mouse counts.
The quintic plan starts with the current correction velocity and acceleration
and ends at the goal at rest. Receiver sends only the step for the elapsed
interval. The horizon controls smoothing for this path.

The path uses the existing activation, search radius, dead zone, device limits,
and maximum correction controls. Target changes, stale results and release clear
the motion state. The headless equivalent is
`"humanization": {"enabled": true, "path": 7, "minimum_jerk_ms": 140}`.

### Guidance and hold

With an updated Pi USB proxy, open **Movement → Customize movement path →
Path style → Guidance and hold**. **Approach strength** defaults to 10%
and accepts 0–25%. It adds a small targetward component when your hand is
moving roughly toward the target but would pass beside it. **Hold strength**
defaults to 20% and accepts 0–40%. It softens outward movement near the aim
point. Both settings also control the small corrections made when your mouse
is still, and each can be set to zero.

The Pi gives physical movement priority and stops assisting when you
deliberately pull away. Release and hold the activation button again to resume.
In Continuous mode, disarm and re-arm. Idle corrections pause inside the
configured dead zone. Guidance expires when the capture or device data goes stale.
The headless equivalent is
`"humanization": {"enabled": true, "path": 8, "approach_strength": 10, "hold_strength": 20}`.

### Direction-based assistance

The controller compares the direction of physical mouse velocity with the
vector from the reference to the current aim point. Let `c` be the cosine
between those vectors, `k` the configured effect strength, `v` physical speed,
`v0` the slow-motion threshold, and `b` the barely-moving multiplier.

```text
moving     = 1 ± k * c                    # toward or away
moving     = 1 + k * max(c, 0) * (side - 1) # left/right mode
blend      = clamp(v / v0, 0, 1)
multiplier = clamp(b + blend * (moving - b), 0, 2)
```

Use the plus sign for **More help when moving toward** and the minus sign
for **More help when moving away**. For **Different help for left and right**,
`side` interpolates the configured left/right multipliers using the horizontal
direction of the aim vector. Direction averaging smooths the physical velocity
measurement. Axis conventions assume right and down are positive.

Pi direction estimates use differences between cumulative physical UPT3 counts.
The first sample establishes a baseline. A later valid sample is needed for a
velocity estimate. Missing, stale, or discontinuous input and endpoint or epoch
changes can invalidate the estimate. UPT1 supports basic button input when
direction assistance is disabled. The local Windows backend estimates direction
from cursor positions, so pointer acceleration and display boundaries affect
its units. MAKCU supplies physical button state and has no directional estimate.
The demo launcher accepts `--cycle-motion` to exercise direction changes with a
simulated device. See [Pi telemetry compatibility](PI_COMPATIBILITY.md) and
[motion estimation](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/control.cpp).

### ABCurves setup

Clone the ABCurves repository and install it from that checkout into the Python 3.11+
environment configured as `omni_python` in Receiver's `user-settings/setup.json`.

```sh
git clone https://github.com/optima-manent/ABCurves.git
cd ABCurves
python -m pip install -e .
```

ABCurves uses Pi UDP output with live physical report history and two-radius steering support.
Use a USB mouse with a polling interval of 1 ms or faster. The proxy keeps a
rolling history of 164 complete millisecond intervals in memory.

In Receiver, open **Movement**, enable **Customize movement path**, and select
**ABCurves**. Three controls appear directly under the style selector.

- **ABCurves outer radius** defaults to 50 capture pixels from the aim reference.
  Movement outside the outer radius passes through.
- **ABCurves inner radius** defaults to 15 capture pixels. Inside it, the Pi uses
  the magnitude of each physical report and redirects it along a targetward
  forecast or directly toward the target. If the detection is centered, the Pi
  holds XY at zero. Set this radius to 0 to disable full redirection.
- **ABCurves steering angle** applies between the radii. It defaults to 30 degrees
  and accepts up to 90 degrees. The Pi passes through reports outside the angle.
  A slightly narrower angle is required to engage. The setting also caps the
  change in direction per report in this ring.

Wait for **ABCurves ready** before testing. The headless equivalent is
`"humanization": {"enabled": true, "path": 5, "abcurves_range_px": 50, "abcurves_inner_px": 15, "abcurves_angle_deg": 30}`.
The existing activation conditions still apply.

The Continuous Planner forecasts 160 ms of movement from your actual hand history.
Predicted motion across the path guides each steering direction, with greater
weight on the nearer part of the curve. The Pi rotates each eligible physical
XY report toward that direction, preserving
its magnitude before integer rounding, as well as its timing, wheel, and
buttons. Zero input stays zero. A direction change outside the cone cancels
outer-ring steering on the Pi immediately. Receiver selects the zone from each
fresh detection and cancels steering when the target leaves range, changes,
becomes stale, or activation is released. Each Pi steering update expires
within 20 ms so dropped packets can only delay cancellation briefly.

### ABCurves additive mode

Choose **ABCurves (additive)** under **Movement → Path style**. The planner uses
the same rolling physical mouse history to generate a 320 ms path toward the
current target. Receiver adds timed movement deltas along the path while your
physical input continues to move the cursor. If the forecast starts by moving
away, playback starts at the first targetward part of the path. Each fresh
detection frame requests a forecast using the latest physical mouse history.
When the planner is busy, Receiver keeps the newest pending frame.

This mode uses the existing targeting, activation, dead zone, gain, and maximum
step controls. It starts from a still mouse and continues to assist when you
move in a different direction. For a still mouse, playback skips sub-count drift
and uses a small targetward step if the forecast has no usable movement.
Additive ABCurves uses physical input through its own forecast.
It stops when activation is released, the target is lost, or input or capture
becomes stale. The headless equivalent is
`"humanization": {"enabled": true, "path": 6}`.

## Activation, output, and automatic clicks

### Activation and device ownership

Each session starts disarmed. Held-button activation accepts either the primary
or optional alternate physical button. Continuous activation enables output
while armed and ready. Changing activation mode disarms. The optional
cursor-visibility check pauses assistance when the local Windows cursor is
visible. Fresh video, sender timing, and healthy device input gate output in
addition to arming. A model load, benchmark, calibration, or pending ordered
transaction also prevents ordinary movement.

| Device | Relative movement | Physical input | Other capabilities |
| --- | --- | --- | --- |
| Raspberry Pi USB proxy | UPX1 over the persistent Pi socket | UPT3 cumulative motion and button state, or UPT1 fallback | UPC1/UPA1 v2 scheduled clicks and releases. UPQ1/UPI1 capability response and UPM1/UPR1 ordered transactions with a compatible proxy. |
| Local Windows mouse | Windows `SendInput` | Five standard physical buttons and cursor-derived direction. The reader excludes injected events. | Optional local cursor-visibility check. Windows integrity rules apply to input delivery. |
| MAKCU USB serial | `km.move` on the configured serial device | Five physical buttons from the device report stream | Tagged version probes and bounded connection timeouts. |

All Pi subscriptions, snapshots, commands and acknowledgments share a single
UDP source endpoint. Disarm, shutdown, configuration changes that require a
restart, and loss of valid sender or device state clear local desired input and
request release. The release fence prevents queued presses from resuming ahead
of release acknowledgment. The proxy maintains physical and synthetic state
independently. See the [release protocol](#release-fence),
[local Windows input](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/local_mouse.cpp), and [MAKCU serial contract](MAKCU.md).

### Automatic clicks

**Auto click** requires Pi output, ready UPT3 telemetry with a valid USB endpoint
poll interval, fresh results, and active assistance. With a model or hybrid
source, the selected model box must contain the reference point. Hybrid color
refinement affects movement while the trigger still uses the model rectangle.
The selected box must remain eligible for the **Wait before first click** dwell.

HSV-only mode checks the original mask at the reference location. Matching
pixels must appear to its left, right, and above within the configured scan
distance. Tolerance widens each strip around its axis. Each strip excludes the
reference pixel, clips to the picture bounds, and uses inclusive limits. The
scan does not require all matches to come from one connected region. A current
eligible color point is still required. The saved keys are
`trigger.color_radius` (1–1024 pixels, default 32) and
`trigger.color_tolerance` (pixels to either side, default 2). Changing those
settings disarms output.

- **Once per target** latches until an eligible new result loses or changes the
  centered target, or the user releases activation or disarms. A temporary
  gap in observations resets dwell and preserves the latch. HSV-only mode
  latches on uninterrupted strip occupancy even if the topmost pixel changes.
- **Repeat while target stays centered** enforces an interval at least as long
  as the configured press duration and allows only one outstanding click.
  Press time sent to the Pi is at least the USB endpoint polling interval.
  A physical or persistent hold of the requested button blocks submission.

Button submission, scheduler acceptance, and USB writer completion are
distinct statuses. A pause, loss of eligibility, or relevant configuration
change cancels outstanding automatic output using the release path. See
[automatic click state](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/assist.cpp) and
[UPC1 scheduling](#upc1-request-version-2).

## Calibration and move, click, and return

### Measurement and coordinate mapping

**Movement → Calibrate...** can start a calibration-only session without a
detector. Calibration uses Pi UDP output and movement-only probes. The desktop
context reads physical desktop coordinates from updated FrameSender cursor
feedback, or from local Windows capture when the Pi controls that same machine.
The rotating-view context measures background image displacement around a
fixed reference. Both modes assume stable geometry during the measurements.
Release the mouse buttons during the countdown and keep the mouse still for
the probes. For desktop calibration, leave room for movement around the cursor.
For rotating-view calibration, use a stationary, textured scene.

| Calibration mode | Measurement and verification |
| --- | --- |
| Automatic desktop | Probe signed movements on both axes. Observe fresh cursor positions before, at the midpoint, and after return, even when the desktop image is static. Increase probe size within device and display limits and reject clipping or an inconsistent linear response. |
| Automatic rotating view | Match multiple textured background patches across before, midpoint, and return frames. Reject stale, low-texture, or inconsistent observations. The resulting mapping describes the measured local range for that view and sensitivity. |
| Manual | Supply signed pixels per count, optional cross-axis terms, a measured count limit, and an error tolerance. **Verify calibration** uses independent movement-only probes before allowing a pixel action. |

A verified record maps relative device counts to observed pixel displacement
using a signed 2×2 matrix. A pixel action inverts that mapping and quantizes the
result to device counts. Receiver rejects ill-conditioned fits, out-of-range
counts, or predicted quantization error outside tolerance. A failed automatic
run preserves the previous record. Reverify after a relevant endpoint, display,
crop, or sensitivity change. Separate saved profiles can retain calibration for
different views or zoom levels. If calibration started a calibration-only
session, end it and start a normal session before arming ordinary assistance.

For a desktop target in image pixels, the controller adds the crop origin from
feedback matching the captured frame and subtracts the current cursor position.
An explicit desktop target uses physical display coordinates. For rotating
views the requested displacement is relative to the configured image reference.
The `calibration` object stores the matrix, method, measured errors, verified
range, tolerance, and compatibility metadata. See
[record and API types](https://github.com/tyoueenn2/Receiver/blob/HEAD/include/receiver/calibration.hpp),
[fitting and quantization](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/calibration.cpp), and
[scene registration](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/calibration_view.cpp).

### Ordered transaction and feedback

**Mouse control → Silent Aim → Legacy aim and return** has movement-only and click-and-return
test controls for a supplied position. When **Enable legacy aim and return** is
enabled, ordinary assistance submits one transaction against the current
eligible model or color point and disarms after submission. Re-arming permits
another action. The transaction takes exclusive ownership of synthetic output
for its lifetime.

```text
Move out → settle → [optional verified continue] → press → hold → release
         → return delay → return applied synthetic displacement → terminal status
```

Movement-only probes skip the press and release stages. The Pi tracks
successful synthetic displacement and returns the inverse of that applied
offset. Physical input keeps its own state. A physical motion or button change
during the transaction can interrupt it. An already-held activation button can
coexist with a different requested click button. Existing synthetic holds or a
pending scheduled click prevent admission of the transaction.

With **Verify desktop position before clicking**, the proxy waits for an
explicit continue. Receiver checks a fresh cursor observation taken after the
waiting stage began. It requests cancellation and return if the position fails
the tolerance check. A later observation verifies return separately. Normal
calibration cancellation can request a bounded return on the same endpoint.
Disarm, Delete, ReleaseAll, and shutdown stop synthetic movement and request
button release. A disconnect, writer failure, or endpoint change can leave an
incomplete or unverified return, which Receiver reports without replaying the
old movement on a new endpoint.

- FrameSender `UVP1` requests and `UVG1` responses carry session-bound cursor,
  display, and frame-crop data. The response includes a generation and frame
  sequence to associate the crop with the relevant image.
- Pi `UPQ1`/`UPI1` exchanges advertise capability, epoch, endpoint generation,
  layout and timing. `UPM1` requests and `UPR1` replies report the transaction
  stage, status, and applied or remaining displacement. Commands share the
  click session and command ID allocator. Duplicate requests refer to the
  existing transaction. Release fencing prevents old work from restarting.
- `App::start_calibration(settings, context, verify)` starts measurement or
  verification asynchronously. `App::calibration_status()` exposes progress
  and verification. `App::move_click_return(x, y, desktop, click)` takes pixel
  coordinates and requires a compatible verified record. The proxy's Python
  `MouseProxy.move_action_return()` takes relative device counts directly.

See the [Receiver implementation](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/calibration_app.cpp),
[FrameSender cursor codec](https://github.com/tyoueenn2/Receiver/blob/HEAD/include/receiver/cursor_protocol.hpp),
[Pi transaction codec](https://github.com/tyoueenn2/Receiver/blob/HEAD/include/receiver/move_protocol.hpp), and
[proxy usage](https://github.com/tyoueenn2/usb-proxy-udp/blob/main/USAGE.md).

### Flick Aim and Silent Aim

Use these modes with synthetic targets or in an offline aim trainer. For Flick Aim, choose **Mouse control → When it runs → Aim mode → Flick Aim**. For Silent Aim, open **Mouse control → Silent Aim** and select **Enable Silent Aim**. Use **Enable mouse control** after choosing a mode. The modes require a verified calibration, fresh capture and UPT3 mouse telemetry, and a Pi proxy that advertises timed flick support. Tracking remains the default for existing and new profiles.

- **Flick Aim** moves to the current eligible detection and stops there.
- **Silent Aim** uses the same outward movement, settles, sends one left-button press and release, then reverses the synthetic counts the USB writer recorded. Use a separate activation button. The application receives the outward and return reports and can display the movement.

Tap the configured physical mouse button, then release it with the other buttons up. The Proxy passes the physical tap through to the target computer. The release selects the newest inference result that is still valid. A held button, an early tap during cooldown, or a tap during a transaction has no effect. Receiver rejects targets outside the measured calibration range or the configured displacement cap. A delayed command can start only before its capture freshness deadline on the Proxy. Try again with a fresh tap after a rejected action.

Set the activation button, movement duration (0–200 ms), radial displacement cap in HID counts, and cooldown on the page for the selected mode. A duration of zero sends the required reports at the available endpoint cadence. A nonzero duration paces a multi-report outward path. One-count movements can complete in one report. Endpoint backpressure can extend the duration. The cooldown begins at submission, and any active transaction continues to block activation until it ends. Silent Aim also has settle, hold, return delay, and optional desktop feedback verification settings. Desktop calibration requires cursor feedback matching the detection frame. Optional verification waits for new feedback after landing before authorizing the click.

Set **Flick step size (px)** to a positive value to move toward the target in fixed pixel increments. For example, a 55 px displacement with 20 px steps uses two 20 px steps and a final 15 px step before any click. The Proxy rounds each position to the nearest HID count on each axis, so the actual pixel spacing depends on calibration and count resolution. A zero value uses automatic spacing and is the default for existing profiles. Pixel steps require a Proxy that advertises this feature. A path can contain up to 1024 steps, and the endpoint polling interval can extend the configured movement duration on longer paths.

Tracking, ABCurves, automatic clicks, and the legacy move-click-return activation are suspended while either discrete mode is selected. Mode and timing changes disarm. **Cancel flick** or **Cancel Silent Aim** asks the Proxy to skip any pending click. Silent Aim releases a started press and attempts to restore the known displacement on the same endpoint. Flick Aim stops at the written position. **Disable mouse control** or **Stop mouse output**, Delete, emergency release, and shutdown stop synthetic output and request a release. Physical interruption, link loss, or USB failure may prevent a return. The Proxy keeps a release pending until the same or a compatible USB endpoint can accept it. After a physical interruption or a failed writer, verify position in the trainer before proceeding.

## Settings, preview, and data capture

- **Settings precedence.** The GUI applies machine-specific connections,
  serial port and Python runtime paths from `user-settings/setup.json` over the
  session profile and saved preferences. Accepted preferences are saved
  atomically. Sessions restore with assistance off. Model snapshots remember
  input size, FPS, and applicable model and control settings. Old profiles
  load with newly added controls at their defaults. Headless uses the profile
  and command-line overrides. See [machine setup](MACHINE_SETUP.md) and
  [model preferences](MODEL_WORKFLOWS.md#saved-preferences-and-libraries).
- **Aimmy configuration import.** **Profiles → Import Aimmy config...** reads
  supported numeric and toggle fields from a flat JSON `.cfg`. FOV diameters
  convert to radii. Trigger delays and prediction lead times convert from
  seconds to milliseconds. The import preserves connections, model paths, and
  Receiver's sensitivity because the movement scales differ. The GUI shows
  conversion notes. See the [import implementation](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/assist.cpp) and
  [Aimmy V2 settings](https://github.com/Babyhamsta/Aimmy/blob/Aimmy-V2/Aimmy2/Class/Dictionary.cs).
- **Preview.** A separate native window overlays detection boxes, confidence,
  the search circle, optional tracers, and the HSV diagnostic point on the
  received image. The overlays are clipped to the image. Windows capture
  exclusion applies to Receiver's own windows where the capture API honors it.
  See the [interface guide](INTERFACE.md) and [preview drawing](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/preview_draw.cpp).
- **Data capture.** Opt-in collection writes interval-limited lossless RGB
  PPM frames and optional normalized YOLO labels. It can run disarmed and
  samples practice frames as well. Labels reflect the active model's predictions
  and class IDs. HSV-only sessions have no model detections to label. The
  inference worker reports write failures to the interface,
  and file writes can affect throughput. See [collection code](https://github.com/tyoueenn2/Receiver/blob/HEAD/src/assist.cpp).

## Metrics and diagnostics

The GUI exposes timing percentiles and state under **Diagnostics → Live status
and timing**. Use **Save performance report** or the headless `--metrics PATH`
option to export a CSV. The first line is
`stage,samples,p50_ms,p95_ms,p99_ms`, followed by nine timing rows and
`#`-prefixed metadata, counters, and recent command records.

### Timing boundaries

| CSV stage | GUI label | What the timer measures |
| --- | --- | --- |
| `reassembly` | Build picture | First accepted UDP fragment to complete frame. DXGI local capture bypasses UDP reassembly. |
| `inference_to_control` | Wake movement worker | Completed postprocessing and collection, through result publication and scheduling, to the point where the output worker accepts a fresh result for control. Sampled on eligible results while active, even if a correction is zero. |
| `copies_preprocess` | Prepare image | TensorRT host staging and GPU transfers/preprocessing, including output copy. For the Python backend, the full IPC exchange minus its reported inference time. |
| `inference` | Run model | TensorRT execution measured with CUDA events, or PyTorch execution reported using CUDA events on GPU or wall time on CPU. Engine build, weight loading, and warmup occur separately. |
| `postprocess` | Filter results | Receiver's decode, class filters, NMS, HSV mask work, and enabled data collection between the postprocessing start and result publication timestamp. |
| `command_submission` | Send command | Time around the local UDP send, Windows input call, or MAKCU serial submission. The Pi path also samples zero-motion button snapshot batches. |
| `receiver_to_submission` | Receive to send | First fragment receipt, or local frame acquisition timestamp used by Receiver, to successful movement submission. Includes waiting for the remaining fragments, inference, handoff, and control. |
| `capture_age_upper_at_submission` | CSV only | Upper age estimate carried forward from capture time to successful submission. On UDP it includes clock uncertainty and drift allowances. |
| `capture_to_detection_upper` | Capture to detection upper bound | Capture timestamp through publication of the decoded frame, including transport, waiting, inference, and postprocessing. UDP reports a clock-bounded upper estimate. It can be measured while disarmed. |

Each stage tracks its own newest 2,048 values. The reported `samples`
count is the accumulated number for that stage, while p50/p95/p99 are
calculated from the retained values. The implementation sorts the retained
values and picks index `ceil(p × (n - 1))`, where `n` is the retained count and
`p` is a fraction. A stage with no samples exports zeroes. Practice can
produce nonzero sample counts with zero inference time because it bypasses
the model. Compare the backend and sample counts before comparing percentiles.
Measure end-to-end percentiles directly. Different stages can sample different
events, and adding their p95 values does not yield the pipeline's p95.

A successful `UPX1` send says the Receiver socket accepted the datagram.
`UPC1` distinguishes queued locally, accepted by the Pi scheduler, and
completed by the USB writer. `UPR1` adds stage and applied displacement.
Hardware instrumentation or application observations establish actual report
delivery, cursor movement, and click consumption.

### Counters and troubleshooting

| Signal | How to read it |
| --- | --- |
| `frames`, `sent` | Processed frames and successfully submitted nonzero movement corrections. The counts differ when assistance is disarmed, no correction is eligible, or a frame becomes stale. Calibration-only sessions can count acquired preview frames. |
| `incomplete_expired`, `incomplete_evicted` | Incomplete assemblies that exceeded 20 ms, or were replaced when the three assembly slots were full. When reassembly p95 rises with these counters, inspect sender cadence, link loss, and frame size. |
| `detection_frames`, `detection_seconds`, `detection_fps` | FPS uses the number of completions after the first measured frame divided by elapsed time from the first to the last completion. Capture-age sample count indicates coverage. |
| `invalid_packets`, `oversized_datagrams`, `duplicate_packets` | Frame datagrams rejected by the frame parser/reassembler and repeated fragments it observed. Packets dropped before reaching that path, such as traffic from a different endpoint, are outside these counts. |
| `superseded`, `stale`, `pool_drops` | The latest-frame slot was replaced, a freshness check rejected work, or all frame buffers were retained. Supersession can be normal when video arrives faster than the model can consume it. |
| `synthetic_snapshots`, `release_snapshots`, `hold_heartbeats` | UPX1 traffic for persistent-button state, zero-mask snapshots, and refreshes while a synthetic hold is active. These are local sends. |
| `click_request_retries`, `click_ack_timeouts`, `click_queue_full_backpressure_events` | Separate retry, missing acknowledgment, and Pi queue-pressure signals. Compare them with `last_release_reason`, `last_release_all_state`, and the recent per-command records. |
| `pi_active_sequences`, `pi_queued_sequences`, `pi_output_queue_depth`, `pi_pending_synthetic_depth` | Device-side snapshots of scheduled work, output pressure, and pending synthetic reports. Inspect them with `pi_superseded_synthetic_movement` and `pi_usb_writer_failures`. |
| `pi_accepted_click_total`, `pi_completed_click_total` | Counts accumulated by the Pi within its current epoch. For a specific command, use its response and per-command record. |
| `host_frame_pool_mib`, `gpu_free_at_start_mib`, `gpu_total_mib` | The frame pool uses 28 MiB for seven 4 MiB buffers. GPU memory values are device-wide snapshots at initialization. CUDA staging, TensorRT workspace, and preview add other allocations. |

A CSV line beginning `# command` contains command ID, operation, button
usage, local state name, requested clicks, accepted clicks, and completed
clicks in that order. Inspect these with the epoch reset counter when Pi
processes restart. A new epoch changes the interpretation of device-side
totals and retires old request IDs.

## Benchmark procedures and recorded results

### Repeatable loopback benchmark

Build the headless target and run the synthetic harness from the repository
root. The harness starts Python UDP peers, submits 320×320 RGB24 frames,
and samples each requested sender rate for a five-second run.

```bash
cmake --preset linux-tests -DRECEIVER_INTEGRATION_TESTS=ON
cmake --build --preset linux-tests
python3 tools/benchmark_loopback.py build/linux-tests/receiver_headless --output loopback-benchmark.json
```

The headless simulation uses a fixed detection and a loopback mock Pi. It
exercises protocol, reassembly, scheduling, and local submissions. The JSON
report stores an embedded metrics CSV for each rate. On Windows, use the
`windows-tests` preset and `build/tests/Release/receiver_headless.exe`.

### Linux Cloud loopback run, 2026-12-01

Linux x86-64, prebuilt Release headless target from revision `e148ebd`, UDP loopback, mock Pi,
fixed detection, and no preview. Values are milliseconds. Counts are from
one run per rate. The approximate processed-frame rate divides the
`frames` counter by the nominal five-second duration.

| Requested FPS | Processed frames | Approx. processed FPS | Movement samples | Receive → submit p50 / p95 / p99 | Capture age upper p50 / p95 / p99 |
| ---: | ---: | ---: | ---: | --- | --- |
| 120 | 596 | 119.2 | 591 | 0.863 / 1.279 / 1.831 | 1.248 / 1.816 / 2.564 |
| 240 | 1,190 | 238.0 | 1,188 | 0.741 / 1.056 / 1.638 | 1.095 / 1.465 / 2.142 |

| Requested FPS | Reassembly p95 | Handoff p95 | Local submission p95 | Stale | Superseded | Expired / evicted / pool drops |
| ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 120 | 1.186 | 0.077 | 0.024 | 4 | 0 | 0 / 0 / 0 |
| 240 | 0.929 | 0.074 | 0.022 | 0 | 0 | 0 / 0 / 0 |

These figures describe a short synthetic run on this host. They exclude
real model inference, physical network transport, USB delivery, and
application processing.

### Windows event-driven comparison, 2026-09-10

Five-second Windows runs used synthetic 320×320 RGB24, a fixed detection,
mock Pi output, and preview off. The change replaced timed polling on the
control path with result and input notifications. Values are milliseconds.

| Requested FPS | Before receive → submit p50 / p95 / p99 | After p50 / p95 / p99 | Completed frames / 5 s | After handoff p95 |
| ---: | --- | --- | ---: | ---: |
| 120 | 2.5966 / 14.5460 / 15.4694 | 1.6914 / 2.5916 / 3.3773 | 591 | 0.0431 |
| 240 | 2.6004 / 13.5183 / 13.9088 | 1.6726 / 2.3644 / 2.7689 | 643 | 0.0388 |

The 240 FPS sender setting delivered about 129 completed frames per second
in that Windows run. The final runs had zero expired assemblies, stale
results, and pool drops. A separate 200-sample Windows reader-only test
measured p50 1.671 ms, p95 1.865 ms, and maximum 2.215 ms for input polling
cadence. These reports characterize software paths on their development
hosts. See [validation history](VALIDATION.md).

### YOLO11s capture-to-detection matrix

Build the TensorRT Receiver on the RTX 3060 Ti. Export the same YOLO11s weights
to two fixed, batch-one ONNX models at 320×320 and 640×640 with
`tools/export_model.py --fixed --weights <path> --size <size>`. Use two copies
of the weights with different filenames to keep both exports and manifests.
On the Receiver PC, generate the run plan with the paths to those exports:

```powershell
py tools/benchmark_detection.py plan --receiver-ip 192.168.1.10 --sender-ip 192.168.1.20 --model-320 runs/yolo11s-320.onnx --model-640 runs/yolo11s-640.onnx --output runs/detection --sender-fps 0 120 240 --local-dxgi
```

For each row of `commands.csv`, verify both NICs negotiated the specified
1, 2.5, or 10 Gbps link before starting the commands on their respective PCs.
For the local DXGI rows, run only the Receiver command. Play the same
continuously updating clip in the crop on each run, and record desktop refresh,
GPU/driver, CUDA/TensorRT versions, link speed, and both build revisions.
Sender FPS zero uses source timing for DXGI/WGC and 60 FPS GDI polling.
The plan includes both pixel formats and both TensorRT modes for each network
capture method. Use a single `--sender-fps 0` for 72 network rows.

Receiver stays disarmed. It starts timing after synchronized detections and
five seconds of warmup, then records for 30 seconds by default. Detection FPS is
the number of frame completions after the first measured result divided by the
elapsed time from the first result to the last. The p50/p95/p99 rows use the last
2,048 samples. Each sample spans capture timestamp through publication of the
decoded detection frame, including transport, waiting, inference, and
postprocessing. A frame with zero boxes still counts. For UDP, the result is a
conservative upper bound derived from the two PCs' clock exchange. The latency
sample count and coverage are reported alongside FPS. DXGI uses its desktop
presentation time, WGC uses its system-relative frame time capped at
acquisition, and GDI measures from the start of the bitmap copy.

```powershell
py tools/benchmark_detection.py summarize --output runs/detection
```

`summary.csv` includes the measured detection statistics, missing or incomplete
rows, model hashes, and theoretical Ethernet serialization time and FPS limits.
The network limits assume untagged IPv4 Ethernet and the default 1,400-byte UVF1
datagrams. They include protocol and Ethernet overhead. Actual detection FPS
and latency depend on desktop capture, host scheduling, packet loss, and GPU work.

### TensorRT performance checks

TensorRT attempts CUDA Graph capture once after warming each model and input shape.
If it succeeds, Receiver adds **CUDA Graph** to the backend description and
replays the model with a single launch. Engines that cannot be captured use
regular TensorRT execution. For a before-and-after comparison on your GPU, keep
the same engine and settings, and compare the warmed **Inference** and
**Receiver-to-submission** percentiles. [NVIDIA TensorRT optimization guide](https://docs.nvidia.com/deeplearning/tensorrt/10.x.x/performance/optimization.html)

For UDP capture, enable **Model → Advanced model runtime → Overlap TensorRT frames**
or set `"tensorrt_pipeline": true` in the profile. It allows two frames in
flight, uploads on a separate CUDA stream, and submits a waiting frame before CPU
postprocessing of the completed one. TensorRT still uses one execution context
and preserves frame order. Compare completed FPS, capture age at submission,
and stale drops using the same model and settings. The default uses one frame in flight.

The `receiver_gpu_pipeline_check` build target checks queued results against
synchronous inference at 640×640. It also reports synchronous model, transfer and
decode p95 and pipelined throughput. Run it with `models/yolo11n.onnx` on the
deployment GPU. The scheduled **Receiver GPU smoke and performance** workflow
requires a trusted Linux x64 runner labeled `cuda`, an installed TensorRT 10
SDK and CUDA Toolkit, and the repository variable `RECEIVER_GPU_CI=true`.
Set `RECEIVER_GPU_MAX_P95_MS` to the runner's calibrated latency budget to
make the workflow fail when the synchronous p95 exceeds it.

The CUDA presets target the GPU installed on the build machine. For a portable
or cross-machine build, override `RECEIVER_CUDA_ARCHITECTURES` with the target
architectures or `all-major`. CPU Release builds can opt into link-time
optimization with `-DRECEIVER_RELEASE_IPO=ON`.

CUDA preprocessing reads unscaled RGB and BGRA crops directly. For engines
that already accept FP16 input, the preprocessing kernel writes the normalized
values with the engine's existing FP16 rounding in the same launch.

Use `tools/validate_gpu.py --baseline-verify-exe <previous receiver_verify>`
with its usual profile and RGB capture arguments to compare builds on the same
GPU. Use the same serialized engine for both runs. This check requires
bit-for-bit matching raw predictions and identical decoded detections.

### Physical deployment measurements

Use 160×160 and 320×320 inputs at 120 and 240 FPS with preview off and on.
Keep the selected model, captured content, and profile fixed across comparable
runs. Warm the engine and allow at least five seconds of steady operation
before recording 30 seconds. Log actual completed frames per second,
per-stage sample counts and percentiles, frame loss counters, GPU/driver,
model hash, input and capture dimensions, pixel format, NIC/link speed,
endpoint poll interval, and software versions. Where longer runs overwrite
timing rings, report the retained window separately from the total run length.

For TensorRT, build with the `windows-cuda` or `linux-cuda` preset and load
representative inputs. The sample command below uses the profile's configured
devices and starts with assistance off to measure inference and capture.

```powershell
.\build\cuda\Release\receiver_headless.exe --profile profiles/yolo11n.json --seconds 40 --metrics run-320-120.csv
```

Compare representative TensorRT results against the CPU reference before
timing. The repository's initial comparison thresholds are two model-input
pixels of box displacement and 0.05 of class confidence on meaningful
detections. Inspect detection agreement alongside numeric differences. See
[GPU validation tool](../../tools/validate_gpu.py) and [model export checks](MODEL_EXPORT.md).

Run device and movement tests on an instrumented test surface. Pair source
capture timestamps or a controlled visible event with USB writer and host
observations. For calibrated actions record p50/p95/p99 cycle latency,
landing error, return error, quantization and tested count range, interruption
behavior, and application-observed click handling. For rotating views also
check scene return at the application. Software-only timings cannot provide
these deployment measurements. See [build prerequisites](BUILD.md) and
[hardware validation history](VALIDATION.md).

## Validation

Run the Linux checks from the repository root. The Windows equivalent uses
the `windows-tests` preset.

```bash
cmake --preset linux-tests -DRECEIVER_INTEGRATION_TESTS=ON
cmake --build --preset linux-tests
ctest --preset linux-tests --output-on-failure
```

| Coverage | Tests and fixtures |
| --- | --- |
| Detection, selection, and movement | `receiver_core`, `receiver_tracking`, `receiver_humanization`, `receiver_color`, `receiver_class_preference`, and the corresponding application pipelines exercise thresholds, persistence, masks, shaping, profile compatibility, and stale input. |
| Activation and clicking | `receiver_assist` and `receiver_assist_pipeline` exercise held and continuous activation, dwell and repeat, one-shot latching, disarmed collection, and cancellation on telemetry or sender loss. |
| Calibration and return | `receiver_calibration` and `receiver_calibration_pipeline` cover fitting, registration, quantization, desktop and view feedback, independent verification, cancellation, and skipping a click when verification misses. |
| Platform and model integration | CI exercises mock Pi/worker processes, MAKCU pseudo-terminals, model replacement and cleanup, extracted packages, and native preview lifecycle where available. |

Model warmup, reassembly, inference, handoff, and submission are measured at
different stages. The rolling timings use up to 2,048 samples per stage.
Physical validation still needs a compatible device and representative input.
For an instrumented desktop test, measure landing and return error, the tested
count range, p50/p95/p99 transaction latency, interruption behavior, and whether
the test application received the click. Record USB writer completion,
observed cursor return, and application response separately. See
[CI coverage](CI.md), [timing boundaries](#timing-boundaries),
[benchmark procedures](#benchmark-procedures-and-recorded-results), and
[validation history](VALIDATION.md).
