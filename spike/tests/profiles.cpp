#include "../src/detectors.h"
#include <cassert>
#include <iostream>
int main(int argc, char **argv) {
    if (argc != 2)
        return 2;
    auto bank = loadBank();
    Config c;
    for (auto [name, expected, at] :
         vector<tuple<string, Cue, double>>{{"full", Full, .24},
                                            {"half", Short, .7},
                                            {"defuse_start_1", Full, .30},
                                            {"defuse_start_2", Short, .10},
                                            {"valorant_spike_plant_full", Plant, 4.44},
                                            {"planted", Plant, .075},
                                            {"boom", Boom, .05},
                                            {"defused", Done, .105},
                                            {"planting", Reset, 0}}) {
        auto data = loadWav(fs::path(argv[1]) / (name + ".wav"));
        assert(!data.empty());
        Detector det;
        int count = 0, beeps = 0;
        for (size_t i = 0; i + 240 <= data.size(); i += 240) {
            Block b{i / 48000.};
            copy_n(data.data() + i, 240, b.x.begin());
            det.process(b, bank, c, [&](Event e) {
                if (e.cue == Pulse) {
                    beeps++;
                    return;
                }
                cout << name << " " << names[e.cue] << " " << e.t << "s delay "
                     << round(1000 * (b.t + .005 - e.t)) << "ms" << endl;
                if (e.cue == Boom && expected == Plant && abs(e.t - 49.45) < .025)
                    return;
                assert(e.cue == expected && abs(e.t - at) < .04);
                count++;
            });
        }
        if (expected == Plant) {
            cout << beeps << " pulses\n";
            assert(beeps >= 60);
        }
        assert(count == (expected == Reset ? 0 : 1));
    }
}
