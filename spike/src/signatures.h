#pragma once
#include "audio.h"
#include "tap_profile.h"
// Measured pitch families, see SIGNATURES.md. A 20 ms analysis window
// advances by one capture hop. Sidebands reject broadband transients.
struct Signatures {
    array<float, 960> x{};
    array<float, 80> attack{};
    array<array<float, 44>, 80> bands{};
    double lastTap = -10;
    // Match only when the tonal part arrives. Sliding across prior hops avoids
    // treating a louder beep or a delayed harmonic as the start of the tap.
    pair<int, float> align(int type) const {
        float best = 0;
        int age = 0;
        for (int a = 38; a <= 75 && a < hops; ++a) {
            float score = 0;
            for (int j = 0; j < 28; j++) {
                auto &row = bands[(hops - 1 - a + j) % 80];
                score += inner_product(row.begin(), row.end(), tapProfile[type][j], 0.f);
            }
            score /= 28 * 127;
            if (score > best) {
                best = score;
                age = a;
            }
        }
        return {age, best};
    }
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
    template <class Emit>
    void process(const Block &b, const Config &c, const array<float, 64> &spectrum, float *scores,
                 Emit emit) {
        move(x.begin() + 240, x.end(), x.begin());
        copy(b.x.begin(), b.x.end(), x.end() - 240);
        float diff = 0;
        for (int i = 721; i < 960; i++)
            diff += powf(x[i] - x[i - 1], 2);
        attack[hops % 80] = diff;
        auto &row = bands[hops % 80];
        float mean = accumulate(spectrum.begin() + 3, spectrum.begin() + 47, 0.f) / 44;
        float norm = 0;
        for (int k = 0; k < 44; k++) {
            row[k] = spectrum[k + 3] - mean;
            norm += row[k] * row[k];
        }
        if (norm > 1e-10f)
            for (auto &v : row)
                v /= sqrtf(norm);
        hops++;
        if (hops < 4)
            return;
        float total = inner_product(x.begin(), x.end(), x.begin(), 0.f);
        float upper[3] = {};
        float base[] = {1998, 3136, 3505};
        for (int i = 0; i < 3; i++) {
            if (!i && c.hz > 0)
                continue;
            int k = i == 0 ? Pulse : i == 1 ? Full : Short;
            float f = base[i];
            float score = 0;
            if (total > 1e-7) {
                float a = contrast(f, total), h = contrast(2 * f, total),
                      j = contrast(4 * f, total);
                upper[i] = sqrtf(a * j);
                score = i ? max(upper[i], sqrtf(a * h)) : (a + h + j) / 3;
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
                auto [age, similarity] = align(i - 1);
                auto shifted = align(i + 1);
                if (shifted.second > similarity) {
                    age = shifted.first;
                    similarity = shifted.second;
                }
                // The lower harmonic survives bandwidth limits, but also occurs
                // during planting. Require a matching attack for that path.
                bool strong = upper[i] * c.sensitivity >= max(.76f, c.threshold[k]);
                if (similarity < .53f && !strong) {
                    --run[i];
                    continue;
                }
                if (similarity < .48f) {
                    float peak = 0;
                    age = 0;
                    for (int n = 39; n <= 56 && n < hops; n++) {
                        float v = attack[(hops - 1 - n) % 80];
                        if (v > peak) {
                            peak = v;
                            age = n;
                        }
                    }
                    if (!age || peak < 1e-8)
                        continue;
                    while (age < 57 && age + 1 < hops &&
                           attack[(hops - 2 - age) % 80] > .035f * peak)
                        age++;
                }
                t = b.t - age * .005;
                if (t - lastTap < .20)
                    continue;
                lastTap = t;
                inhibit[1] = inhibit[2] = b.t + .20;
                if (abs(scores[Full] - scores[Short]) < .045f)
                    k = Maybe;
            } else
                inhibit[0] = b.t + .09;
            emit(Event{max(0., t + c.offset), Cue(k), score, true});
        }
    }
};
