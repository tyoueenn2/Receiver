#pragma once
#include "audio.h"
// Measured pitch families, see SIGNATURES.md. A 20 ms analysis window
// advances by one capture hop. Sidebands reject broadband transients.
struct Signatures {
    array<float, 960> x{};
    array<float, 72> attack{};
    uint64_t hops = 0;
    int run[3] = {};
    double inhibit[3] = {};
    float power(float hz) const {
        double k = 2 * cos(6.283185307179586 * hz / 48000), p = 0, q = 0;
        for (float sample : x) {
            double y = sample + k * p - q;
            q = p;
            p = y;
        }
        return max(0., (p * p + q * q - k * p * q) / 960);
    }
    float contrast(float hz, float total) const {
        float f = power(hz);
        return f / (f + power(hz - 150) + power(hz + 150) + total * .0008f + 1e-10f);
    }
    template <class Emit> void process(const Block &b, const Config &c, float *scores, Emit emit) {
        move(x.begin() + 240, x.end(), x.begin());
        copy(b.x.begin(), b.x.end(), x.end() - 240);
        float diff = 0;
        for (int i = 721; i < 960; i++)
            diff += powf(x[i] - x[i - 1], 2);
        attack[hops % 72] = diff;
        hops++;
        if (hops < 4)
            return;
        float total = inner_product(x.begin(), x.end(), x.begin(), 0.f);
        float base[] = {1998, 3136, 3505};
        for (int i = 0; i < 3; i++) {
            if (!i && c.hz > 0)
                continue;
            int k = i == 0 ? Pulse : i == 1 ? Full : Short;
            float f = base[i];
            float score = 0;
            if (total > 1e-7) {
                float a = contrast(f, total), h = i ? 0 : contrast(2 * f, total),
                      j = contrast(4 * f, total);
                score = i ? sqrtf(a * j) : (a + h + j) / 3;
            }
            scores[k] = score;
        }
        for (int i = 0; i < 3; i++) {
            if (!i && c.hz > 0)
                continue;
            int k = i == 0 ? Pulse : i == 1 ? Full : Short;
            float score = scores[k];
            if (score * c.sensitivity < max(.76f, c.threshold[k])) {
                run[i] = 0;
                continue;
            }
            if (++run[i] != (i ? 4 : 6) || b.t < inhibit[i])
                continue;
            double t = b.t - .005 * (run[i] - 1) - .010;
            if (i) {
                // Locate the earliest high-frequency attack around the measured lead-in.
                float peak = 0;
                int index = 0;
                for (int age = 39; age <= 56 && age < hops; age++) {
                    float v = attack[(hops - 1 - age) % 72];
                    if (v > peak) {
                        peak = v;
                        index = age;
                    }
                }
                if (!index || peak < 1e-8)
                    continue;
                while (index < 57 && index + 1 < hops &&
                       attack[(hops - 2 - index) % 72] > .035f * peak)
                    index++;
                t = b.t - index * .005;
                inhibit[1] = inhibit[2] = b.t + .20;
                if (abs(scores[Full] - scores[Short]) < .045f)
                    k = Maybe;
            } else
                inhibit[0] = b.t + .09;
            emit(Event{max(0., t + c.offset), Cue(k), score, true});
        }
    }
};
