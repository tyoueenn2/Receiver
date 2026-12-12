# Timed trajectory

Under Movement, enable Customize movement path and select ABCurves (timed trajectory).
Assist strength defaults to 65%. Zero disables corrections. This mode uses one fixed shape,
generated offline with ABCurves 2.0.0 using a stationary prefix. No planner service is required.
The original ABCurves modes remain available.

The controller rotates and scales the remaining route to the latest measured displacement.
Playback duration in milliseconds is (55 + 0.28 × min(initial pixel distance, 600)) × 100 / strength.
Output limits, gain, frame timing, dead zone and target changes can affect actual arrival time.

Open the assembled HTML in a WebAssembly-capable browser. Move over the grid without clicking. Pink tracks your mouse. Live mode activates the controller within 240 scene pixels of the target and limits the offset to twice the distance inside this boundary. Leaving the grid releases assistance. Hands-free demo bypasses the proximity limit.
Dotted purple shows the initial route for the current segment, dashed purple shows the remaining route.
Cyan shows observed movement. Pause and step to inspect individual corrections.
Scene controls affect the simulation only. It uses idealized feedback and skips device and video latency.

## Rebuild from the repository root

The normalized shape is checked in. To regenerate, put the ABCurves checkout on PYTHONPATH
with NumPy and CPU PyTorch installed and run
`python tools/trajectory/generate.py /path/to/abcurves`.
The generator scales lateral displacement by 0.4 and resamples at equal arc lengths.

Build the standalone page using Zig 0.13 and Python. The template itself requires this embedding step.

```
zig c++ -target wasm32-freestanding -std=c++20 -nostdlib -fno-exceptions -fno-rtti -O3 -c tools/trajectory/bridge.cpp -o bridge.o
zig wasm-ld --no-entry --export-all bridge.o -o route.wasm
python tools/trajectory/build_lab.py route.wasm Trajectory-lab.html
```
