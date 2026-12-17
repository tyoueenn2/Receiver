# Measured public audio profiles

Extract the ZIP with signatures.txt alongside Spike.exe. In Ctrl+F8 → Audio, leave **Public cue profiles** enabled and the beep override at zero. There are no network calls or raw audio assets in the build. Disable this option for the previous WAV-only workflow. Custom round-end WAVs can still be used with the profiles on.

| Cue | Evidence and implementation |
|---|---|
| Beep | Repeated peaks near 1,998, 3,996 and 7,992 Hz. A 20 ms Goertzel window tests all three with flanking noise bands every 5 ms. |
| Full tap | Approximately 3,136 Hz with a fourth harmonic near 12,544 Hz. |
| Halved tap | Approximately 3,505 Hz with a fourth harmonic near 14,020 Hz. |
| Plant | Two quantized spectral fingerprints. The 4.440 s position in the long clip is inferred from the phase boundaries and explosion. |
| Successful defuse | One fingerprint from defused.mp3. |
| Explosion | Three fingerprints from two projects, including a separate cut of the same recording. |
| Half checkpoint | No separate audio event. A halved tap or F9 confirms the checkpoint. |

The first broadband attack is similar for both taps. The pitch difference follows roughly 200 ms later. The detector scores local spectral contrast at the lower and upper tones, then searches recent history for the transient. The measured profiles use a minimum tone score of 0.76 before sensitivity adjustment and a hard minimum fingerprint similarity of 0.94. The default win safety buffer is 350 ms plus absolute manual offset. Leave live coverage trust disabled. A missed tap can invalidate a win call.

## Public sources and checks

* [sarahT04/defuse-guesser](https://github.com/sarahT04/defuse-guesser/tree/master/static/sounds) supplies full.mp3 and half.mp3. See Tap-bands.png. The replay classified them as full at 0.240 s and halved at 0.700 s. Decisions followed estimated onset by 265 and 245 ms respectively.
* [cocoNL/STM32-Valorant-Spike-Simulator](https://github.com/cocoNL/STM32-Valorant-Spike-Simulator/tree/master/SDCARD_CONTENTS/SOUNDS) supplies defuse_start_1, defuse_start_2, planting, planted, boom and defused MP3s. Replay classified the two starts as full at 0.320 s and halved at 0.110 s with delays of 245 and 260 ms. Planting alone produced no taps. Planted produced 93 pulses. The terminal fingerprints matched their source clips.
* [Xotia/valorant_spike_timer](https://github.com/Xotia/valorant_spike_timer/tree/main/assets/sounds) supplies valorant_spike_plant_full and valorant_spike_explosion MP3s. Replay of the combined file produced a plant at 4.440 s, 70 pulse detections and an explosion at 49.450 s. Pulse counts vary between sources and missed beeps are expected.
* Additional spot checks included [MyInstants](https://www.myinstants.com/en/search/?name=valorant+spike). The stricter harmonic check suppressed planting false positives but missed the short defuse-spike.mp3 clip. Low-pass filtering, distance, compression, gunfire and different game versions may mask the upper harmonics.

These are community recordings and may share source material. Some were used for tuning. Results are offline consistency checks, not accuracy estimates. Delay excludes Windows capture and rendering. The fingerprint offsets are calibration assumptions, not independently verified server timestamps. The Windows binary has been cross-compiled only.

## Reproduce

Obtain the named files from the links above and decode each to the same basename with a .wav extension using `ffmpeg -i input.mp3 -ac 1 -ar 48000 output.wav`. From the extracted project directory, with C++20 and the WAVs in a separate folder, run the following. The first two commands regenerate the bundled fingerprints and can be skipped for testing.

```sh
g++ -std=c++20 -O2 tools/fingerprint.cpp -o fingerprint
./fingerprint /path/to/wavs > regenerated.txt
g++ -std=c++20 -O2 tests/profiles.cpp -o profiles
./profiles /path/to/wavs
```

Use the README evaluation procedure on independent, synchronized gameplay footage before drawing conclusions about timing accuracy or cue reliability.
