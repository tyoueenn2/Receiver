// Pass the source WAV directory and a second directory containing 22.05 kHz
// versions with identical filenames. See SIGNATURES.md for sample provenance.
#include "../src/detectors.h"
#include <iostream>
int main(int argc, char **argv) {
    if (argc != 3)
        return 2;
    for (int dir = 1; dir < 3; dir++) {
        for (auto [file, cue, onset] :
             vector<tuple<string, Cue, double>>{{"full", Full, .230},
                                                {"half", Short, .695},
                                                {"defuse_start_1", Full, .290},
                                                {"defuse_start_2", Short, .105}}) {
            auto clip = loadWav(fs::path(argv[dir]) / (file + ".wav"));
            for (int shift = 0; shift < 240; shift += 20) {
                Detector detector;
                int hits = 0;
                bool correct = true;
                for (size_t i = shift; i + 240 <= clip.size(); i += 240) {
                    Block block{i / 48000.};
                    copy_n(clip.data() + i, 240, block.x.begin());
                    detector.process(block, {}, Config{}, [&](Event e) {
                        if (e.cue == Pulse)
                            return;
                        hits++;
                        correct &= e.cue == cue && abs(e.t - onset) < .04;
                    });
                }
                if (hits != 1 || !correct) {
                    cerr << argv[dir] << "/" << file << " failed at offset " << shift << "\n";
                    return 1;
                }
            }
        }
    }
    cout << "Passed 96 tap replay variants\n";
}
