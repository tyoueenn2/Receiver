#pragma once
#include "network_capture.h"
#include "config.h"
#include "detectors.h"
#include <memory>
struct Diagnostics {
    float scores[cueCount] = {};
    double latency = 0;
    Event event{0, Reset};
    int count = 0;
};
struct Runtime {
    HWND target{};
    Capture cap;
    Ring<Event, 128> audio, manual;
    mutex settings, snapshot, diagnostics;
    condition_variable wake;
    Config cfg;
    State state;
    Diagnostics diag;
    atomic<shared_ptr<Bank>> bank{make_shared<Bank>(loadBank())};
    shared_ptr<Clip> recording;
    atomic<bool> record{}, lost{};
    thread capture, detect, evaluate;
    void configure(const Config &c) {
        {
            lock_guard l(settings);
            cfg = c;
        }
    }
    Config config() {
        lock_guard l(settings);
        return cfg;
    }
    void start() {
        capture = thread([this] { cap.run(); });
        detect = thread([this] {
            Detector detector;
            Block b;
            Diagnostics info;
            shared_ptr<Clip> rec;
            while (!cap.quit) {
                if (!record && rec) {
                    lock_guard l(diagnostics);
                    recording = move(rec);
                }
                if (!cap.ready.try_acquire_for(chrono::milliseconds(50)) || !cap.ring.pop(b))
                    continue;
                if (record) {
                    if (!rec) {
                        rec = make_shared<Clip>();
                        rec->reserve(48000 * 15);
                    }
                    rec->insert(rec->end(), b.x.begin(), b.x.end());
                    if (rec->size() >= 48000 * 15)
                        record = false;
                }
                auto refs = bank.load();
                auto c = config();
                bool haveFull = false, haveShort = false;
                for (const auto &r : *refs) {
                    haveFull |= r.cue == Full;
                    haveShort |= r.cue == Short;
                }
                if (c.measured || !refs->empty() || c.hz > 0)
                    detector.process(b, *refs, c, [&](Event e) {
                        if (e.cue == Plant && !c.measured && !(haveFull && haveShort))
                            lost = true;
                        info.event = e;
                        info.latency = clockSec() - e.t + c.offset;
                        info.count++;
                        if (!audio.push(e))
                            lost = true;
                        wake.notify_one();
                    });
                copy_n(detector.scores, cueCount, info.scores);
                unique_lock l(diagnostics, try_to_lock);
                if (l)
                    diag = info;
            }
        });
        evaluate = thread([this] {
            Timeline line;
            mutex m;
            unique_lock lock(m);
            while (!cap.quit) {
                Config c = config();
                Event e;
                bool changed = audio.r != audio.w || manual.r != manual.w || cap.gap || lost;
                while (audio.pop(e))
                    line.add(e, c);
                while (manual.pop(e))
                    line.add(e, c);
                if (cap.gap.exchange(false) || lost.exchange(false))
                    line.add({clockSec(), Gap}, c);
                {
                    lock_guard l(snapshot);
                    state = line.s;
                }
                if (changed)
                    PostMessageW(target, WM_APP, 0, 0);
                wake.wait_for(lock, chrono::milliseconds(7), [&] {
                    return audio.r != audio.w || manual.r != manual.w || cap.quit;
                });
            }
        });
    }
    ~Runtime() {
        cap.quit = true;
        wake.notify_one();
        for (auto *t : {&capture, &detect, &evaluate})
            if (t->joinable())
                t->join();
    }
};
