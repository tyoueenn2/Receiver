#pragma once
#include "timing.h"
struct Simulation {
    Timeline line;
    double time = 0, prev = 0;
    float speed = 1, latency = 0;
    bool paused = false;
    int phase = 1;
    void insert(Cue k, double delay = 0) { line.add({time + delay, k}, cfg); }
    Config cfg;
    void run(double now, const Config &c) {
        cfg = c;
        if (prev && !paused)
            time += (now - prev) * speed;
        prev = now;
        line.rebuild(time - latency, c);
    }
    void transition(bool miss, bool duplicate) {
        double t = 0;
        for (int i = 0; i <= 6; i++) {
            if (!(miss && i == 2))
                insert(Pulse, t);
            if (duplicate)
                insert(Pulse, t + .035);
            t += cfg.period[phase];
        }
    }
};
