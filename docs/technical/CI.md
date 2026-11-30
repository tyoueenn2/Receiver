# Checks without a device

Pushes, pull requests and merge queue runs execute the full hardware-free suite.
The weekly schedule, manual runs and version tags also repeat the stress scenarios.
The `Receiver CI` status requires every validation job to pass.
The separate self-hosted GPU workflow still requires CUDA, TensorRT and a configured runner.

| Check | What it verifies |
| --- | --- |
| Calibration on Linux and Windows | Dedicated Release jobs build calibration and shared command-state tests without a device, capture session or model. Unit tests cover mapping, quantization, persistence and image registration; eight loopback scenarios cover desktop/view/manual calibration, cancellation, old Sender compatibility, nonlinear rejection, skipping an incorrectly located click and stopping on telemetry loss with an unverified return. The full calibration pipeline repeats three times in dedicated jobs and ten times in native Debug jobs, and also runs in sanitizer suites. Python peers request 1 ms Windows timer resolution. A runner scheduling pause may trigger up to two fresh-session retries only for a confirmed link-timeout cancellation with no click and an unverified flag for any incomplete return. Successful calibration still requires a return to the origin; persistent timeouts and other failures remain errors. |
| MAKCU on Linux and Windows | Dedicated jobs build the serial backend and run protocol/profile tests without hardware. Linux also runs the real receiver against pseudo-terminal firmware, checking baud negotiation, button activation/release, stale frames, response timeouts and unplugging. Full native and sanitizer suites include these checks too. |
| Linux GCC Release and Clang Debug | Native compilation, core tests, independent UDP peers, worker processes and model workflows on real Linux runners |
| Windows MSVC Release and Debug | The same checks plus rendering all eleven DirectX GUI pages at normal and minimum widths, enabled preference controls, search routing and the read-only mouse reader |
| Linux SDL2/OpenGL GUI | A dedicated Release job builds the shared settings interface and preview, renders all eleven pages and color controls under Xvfb/Mesa, checks search and disarmed startup, and runs the interface diagnostics runner. Native preview resize, close/reopen and known received video pixels are checked through X11. A deterministic lookup check destroys a window between enumeration and inspection; only BadWindow lookup errors are tolerated, and the normal handler is restored for other operations. |
| Separate preview window | A real second HWND renders known video pixels; native resize, close, reopen and a minimized main window are checked while disarmed. Both Windows configurations repeat the lifecycle test three times, and the extracted Windows package reruns it outside the checkout. |
| Linux Clang ASan + UBSan | Memory errors, leaks and undefined behavior in the full native/process/network suite |
| Repeated workflows | 20 runs per native build and 10 sanitized runs of reload, rollback, settings and the class-preference pipeline. The model-workflow fixture probes receiver ports below the ephemeral range and binds a local Pi sink, preventing Windows socket errors from an unopened UDP endpoint. |
| Class preference pipeline | Real worker tensors, UDP frames and Pi output verify global preference, target-bound association, live edits, model changes, fallback and stale-video gating |
| HSV targeting | RGB/BGRA matching, wrapped hue, clipping, offsets and profiles; real App/UDP tests verify model-free startup, hybrid box selection, fallback, mode transitions and stale-video gating. The pipeline also runs in repeated stress and extracted-package checks; Windows renders both color modes at minimum width. |
| CPU model inference | A checkpoint generated from the pinned YOLO-Omni fork runs through the real worker; its output matches direct PyTorch inference |
| Preprocessing reference | RGB/BGRA, rectangular/odd images and 1-pixel dimensions match independent NumPy bilinear letterboxing |
| ONNX schema oracle | 19 models generated with the official ONNX schema verify fixed/dynamic image sizes, names and rejected formats |
| ONNX detection reference | The included YOLO11 sample runs in ONNX Runtime; native class filtering, NMS and coordinate mapping match torchvision |
| CUDA compilation | Production kernels compile to PTX for compute_75, compute_86, compute_90, and compute_120 through NVIDIA NVRTC |
| TensorRT API check | Production host code compiles against pinned official TensorRT 10.13, ONNX parser and CUDA 12.9 headers |
| Extracted packages | Installed Windows ZIP/Linux tar.gz contents are checked, started disarmed and rerun class-preference unit/pipeline and worker fault tests outside the checkout |

The new reliability suite runs 10,000 seeded metadata mutations, randomized protocol
inputs, truncated/oversized metadata, blocked settings replacements, concurrent
profile reads/writes and library refresh cases. Timing ring snapshots also verify
wraparound, independent copies and a bounded stack footprint for Windows Debug.
Failed preference loads/saves must
preserve the previous in-memory settings and clean up incomplete temporary files.

The independent fault worker exercises partial TCP replies, slow loads, reordered
class names, failed replacement rollback, 12 same-path reloads, benchmark cancellation,
malformed handshakes, worker crashes, truncated inference data, bad dimensions and
timings, and shutdown during a stalled load. It verifies continued picture reception,
an unchanged Pi connection during reloads, cleared synthetic holds, disarmed output
and termination of every launched worker. All network peers use loopback, and the
scenario runner rejects local cursor injection and non-loopback settings.

Worker cleanup compares both PID and OS process creation time, so a reused PID
cannot be mistaken for a leaked worker. A separate lifecycle regression verifies
live, terminated and reused process identities. Windows native jobs repeat the
full worker fault/cleanup test three times in addition to the ordinary suite.

## Results and packages

Each native job uploads JUnit results, CTest failure logs, model fault reports and
Windows GUI screenshots, including when a test fails. Sanitizer results are retained
separately. Calibration and MAKCU jobs upload their own JUnit reports and diagnostics. The CUDA job uploads compiled PTX. Full command output is also available
in the Actions job log.

Release configurations produce `Receiver-ubuntu-24.04` and `Receiver-windows-2022`
artifacts containing a tested archive and SHA-256 checksum. They include the worker
tools, profiles, documentation, sample model, licenses and Windows C++ runtime DLLs.
Python/model dependencies and CUDA/TensorRT runtimes remain separately installed.
The Linux GUI job also uploads `Receiver-Linux-GUI`, including the interface,
headless executable, tools and checksum. Its extracted archive reruns the Linux
preview lifecycle check under Xvfb. SDL2 and OpenGL runtimes are installed separately.

Pushing a `v*` version tag publishes those packages to GitHub Releases only after
all desktop GUI, native, sanitizer, CPU-model and CUDA/API jobs succeed. Ordinary branch pushes
and pull requests upload artifacts without creating a release. Release publishing
has write permission only in its gated job; other jobs use read-only repository
permissions. These packages are built with `RECEIVER_TENSORRT=OFF`.

## Run locally

Python 3.12+, CMake 3.24+ and a C++20 compiler are required. For Windows, use the
existing `windows-tests` preset; on Linux, use `linux-tests`:

```sh
cmake --preset linux-tests -DRECEIVER_INTEGRATION_TESTS=ON
cmake --build --preset linux-tests
ctest --preset linux-tests --output-junit junit.xml
```

On Windows replace the preset name with `windows-tests`. Integration tests are
opt-in locally and always enabled in the native CI jobs. To build and test the
Linux interface, use `linux-gui` after installing SDL2/OpenGL development packages
and Xvfb as described in [BUILD.md](BUILD.md). For Linux memory checks:

```sh
CC=clang CXX=clang++ cmake -S . -B build/sanitized \
  -DCMAKE_BUILD_TYPE=Debug -DRECEIVER_GUI=OFF \
  -DRECEIVER_SANITIZERS=ON -DRECEIVER_INTEGRATION_TESTS=ON
cmake --build build/sanitized --parallel 2
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build/sanitized --output-on-failure
```

The CPU-model and CUDA jobs show exact dependency versions and pinned upstream
commits in the workflow. Their dependencies are optional for the ordinary suite.

## What remains hardware-dependent

These checks establish functional behavior with independent software peers. They
do not prove physical USB delivery, real Pi scheduling/backpressure, desktop capture,
GPU driver compatibility, linked TensorRT/NVCC execution, model accuracy or deployment
latency. The generated Omni checkpoint is untrained, so its test proves inference
and transport consistency rather than detection quality. The read-only mouse test
and Desktop Duplication checks may report a CTest skip when Windows has no
accessible desktop; all other checks must pass. See
[deployment validation](VALIDATION.md) for the remaining device checks.

The Sender loopback tests keep the old port open while the current session moves
to a new source port. They require continued crop negotiation beyond the lease
interval and a complete frame through the rebound connection. An occupied video
port must surface a startup error and allow the same App instance to start after
the port is released. Clock unit tests use both signs of large offsets and check
the signed nanosecond boundary under Windows and Linux compilers.
