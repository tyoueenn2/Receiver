# Reproducible performance checks

The [benchmark procedures and results](ARCHITECTURE.md#benchmark-procedures-and-recorded-results)
include the loopback command, recorded Linux and Windows runs, and the
physical deployment measurement procedure.

## Receiver setup benchmark

The model sweep times supported input sizes on one image. The prediction test uses up to 256 synchronized frames from the session immediately before the sweep, including frames collected while disarmed. It needs at least 16. Preview can stay closed.

- **Capture to inference** includes acquisition, transport, waiting and the model call. In color-only mode it ends after color processing.
- **Capture to output** also includes decoding, postprocessing and the wait for the output worker. It stops just before calculating the correction. For UDP video, Receiver estimates capture time from the midpoint of the synchronized clock bounds. The existing conservative upper bound still controls frame expiry.
- **Latency offset** accounts for additional delay you measure separately. Receiver clamps the adjusted duration to 0–300 ms, multiplies target velocity by that time and the lead multiplier, then caps the distance. Fixed mode uses the existing lead time. Profiles without the new fields retain fixed mode and zero offset.

The replay compares prediction off with both age sources, three velocity estimators, five multipliers, and five smoothing windows for smoothed velocity. It minimizes mean absolute pixel error on steady motion, reversals and a stationary point with synthetic jitter. The results describe those paths at the measured cadence. They cannot establish real detection accuracy, proxy delivery time, or a universally optimal sensitivity.

The optional frame-age recommendation uses the 99th percentile of the conservative age at handoff plus one frame at the suggested FPS. It never raises the configured limit. Receiver omits it if the recommended size differs from the tested live size or a sample exceeds the existing limit. Re-run after changing size to measure the new pipeline.

## Functional checks before timing

[Validation commands and test coverage](ARCHITECTURE.md#validation).

## Matrix on deployment hardware

[Physical deployment measurements](ARCHITECTURE.md#physical-deployment-measurements).

## YOLO11s capture-to-detection matrix

[Detection benchmark plan and summary](ARCHITECTURE.md#yolo11s-capture-to-detection-matrix).

## What the metrics mean

[CSV timing stages and sample boundaries](ARCHITECTURE.md#timing-boundaries).

## Regression expectations

[Counters and troubleshooting](ARCHITECTURE.md#counters-and-troubleshooting).

## Event-driven Windows control path

[Worker scheduling](ARCHITECTURE.md#pipeline-and-timing).

### Local before/after measurement, 2026-09-10

[Recorded Windows event-driven comparison](ARCHITECTURE.md#windows-event-driven-comparison-2026-09-10).
