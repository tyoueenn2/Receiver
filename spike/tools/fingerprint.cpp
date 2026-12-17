// Offline profile builder. Supply 48 kHz WAVs converted from the listed public clips.
#include "../src/detectors.h"
#include <iostream>
int main(int n, char **argv) {
    if (n != 2)
        return 1;
    Spectral fft;
    for (auto [file, k, ms] :
         vector<tuple<string, Cue, int>>{{"valorant_spike_plant_full", Plant, 4440},
                                         {"planted", Plant, 75},
                                         {"valorant_spike_plant_full", Boom, 49450},
                                         {"valorant_spike_explosion", Boom, 10},
                                         {"boom", Boom, 50},
                                         {"defused", Done, 105}}) {
        auto v = loadWav(fs::path(argv[1]) / (file + ".wav"));
        if (v.size() < ms * 48 + frames * 240)
            return 2;
        cout << names[k] << ' ';
        for (int i = 0; i < frames; i++) {
            auto s = fft.analyze(v.data() + ms * 48 + i * 240);
            for (float x : s)
                cout << "0123456789abcdef"[clamp(int(round(x * 15)), 0, 15)];
        }
        cout << '\n';
    }
}
