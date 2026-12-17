#include "../src/detectors.h"
#include "../src/config.h"
#include <cassert>
#include <iostream>
int main() {
    if (fs::exists("test.ini") || fs::exists("test.wav"))
        return 2;
    Config c;
    c.measured = false;
    c.margin = .85;
    c.keys[3] = 0;
    assert(persist(c, true, "test.ini"));
    Config d;
    assert(persist(d, false, "test.ini") && d.margin == c.margin && !d.keys[3]);
    fs::remove("test.ini");
    Bank refs;
    Clip clip;
    Spectral fft;
    for (int k : {2, 3}) {
        Reference r{Cue(k)};
        for (int i = 0; i < frames; i++) {
            Block b;
            for (int j = 0; j < 240; j++)
                b.x[j] = .25 * sin((i + 1 + 20 * k) * .02 * j);
            r.data[i] = fft.analyze(b.x.data());
            clip.insert(clip.end(), b.x.begin(), b.x.end());
        }
        refs.push_back(r);
        clip.resize(clip.size() + 12000);
    }
    assert(saveWav("test.wav", clip));
    auto data = loadWav("test.wav");
    fs::remove("test.wav");
    Detector det;
    vector<Event> events;
    for (size_t i = 0; i + 240 <= data.size(); i += 240) {
        Block b{1 + i / 48000.};
        copy_n(data.data() + i, 240, b.x.begin());
        det.process(b, refs, c, [&](Event e) { events.push_back(e); });
    }
    assert(events.size() == 2 && events[0].cue == Full && events[1].cue == Short &&
           abs(events[0].t - 1) < .006);
    while (refs.size() < 14)
        refs.push_back(Reference(refs.front()));
    Block b;
    copy_n(data.data(), 240, b.x.begin());
    double t = clockSec();
    int hits = 0;
    for (int i = 0; i < 20000; i++) {
        b.t = 10 + i * .005;
        det.process(b, refs, c, [&](Event) { hits++; });
    }
    cout << "20000 hops, 14 references: " << clockSec() - t << " s, hits " << hits << ", score "
         << det.scores[2] << "\n";
}
