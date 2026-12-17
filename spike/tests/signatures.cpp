#include "../src/detectors.h"
#include <cassert>
#include <iostream>

// Feed a quantized attack at the shared FFT boundary, then synthesize the
// measured pitch and second harmonic only. No recordings or downloads in CI.
static void exercise(int profile, int shift, bool attack) {
    Signatures detector;
    Config config;
    config.offset = .025f;
    const bool half = profile % 2;
    const double hz = half ? 3505. : 3136.;
    const int onset = 85; // Exercise wraparound of the attack history.
    vector<Event> events;
    for (int hop = 0; hop < onset + 90; ++hop) {
        Block b{10 + hop * .005};
        Spectrum spectrum{};
        const int row = hop - onset;
        if (attack && row >= 0 && row < 28)
            for (int k = 0; k < 44; ++k)
                spectrum[k + 3] = (128 + tapProfile[profile][row][k]) / 256.f;
        for (int i = 0; i < 240; ++i) {
            const int sample = (row - 42) * 240 + i - shift;
            if (sample < 0 || sample >= 4800)
                continue;
            const double a = 6.283185307179586 * hz * sample / 48000;
            b.x[i] = float(.2 * sin(a) + .1 * sin(2 * a));
        }
        float scores[cueCount]{};
        detector.process(b, config, spectrum, scores, [&](Event e) { events.push_back(e); });
    }
    if (!attack) {
        assert(events.empty());
        return;
    }
    assert(events.size() == 1);
    assert(events[0].cue == (half ? Short : Full));
    assert(abs(events[0].t - (10 + onset * .005 + config.offset)) < .001);
    assert(events[0].acoustic);
}

int main() {
    for (int profile = 0; profile < 4; ++profile)
        for (int shift = 0; shift < 240; shift += 20) {
            exercise(profile, shift, true);
            exercise(profile, shift, false);
        }
    cout << "Band-limited classification, onset alignment and tone rejection passed\n";
}
