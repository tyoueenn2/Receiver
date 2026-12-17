#pragma once
#include "audio.h"
#include <complex>
#include <numeric>
using Spectrum = array<float, 64>;
struct Spectral {
    using C = complex<float>;
    array<C, 128> roots;
    array<float, 240> window;
    Spectral() {
        for (int i = 0; i < 128; i++)
            roots[i] = polar(1.f, -6.2831853f * i / 256);
        for (int i = 0; i < 240; i++)
            window[i] = .5f - .5f * cos(6.2831853 * i / 239);
    }
    Spectrum analyze(const float *x) {
        C a[256] = {};
        for (int i = 0, j = 0; i < 256; i++) {
            if (i < 240)
                a[j] = x[i] * window[i];
            int bit = 128;
            for (; bit && (j & bit); bit >>= 1)
                j ^= bit;
            j ^= bit;
        }
        for (int len = 1; len < 256; len *= 2)
            for (int i = 0; i < 256; i += len * 2)
                for (int j = 0; j < len; j++) {
                    C v = a[i + j + len] * roots[j * 128 / len];
                    a[i + j + len] = a[i + j] - v;
                    a[i + j] += v;
                }
        Spectrum s{};
        float total = 0;
        for (int i = 0; i < 64; i++) {
            s[i] = norm(a[i + 1]);
            total += s[i];
        }
        if (total < 1e-8)
            return s;
        float n = 0;
        for (auto &v : s) {
            v = log1pf(1000 * v / total);
            n += v * v;
        }
        for (auto &v : s)
            v /= sqrt(n);
        return s;
    }
};
constexpr int frames = 16;
using Pattern = array<Spectrum, frames>;
struct Reference {
    Cue cue;
    Pattern data;
    bool builtin = false;
};
using Bank = vector<Reference>;
inline Bank loadBank() {
    Spectral fft;
    Bank bank;
    ifstream file("signatures.txt");
    string label, digits;
    while (bank.size() < 16 && file >> label >> digits) {
        if (digits.size() != frames * 64)
            continue;
        for (Cue k : {Plant, Done, Boom})
            if (label == names[k]) {
                Reference r{k, {}, true};
                int idx = 0;
                for (auto &frame : r.data) {
                    for (float &v : frame) {
                        char ch = digits[idx++];
                        v = ch >= 'a' ? ch - 'a' + 10 : ch - '0';
                    }
                    float norm =
                        sqrtf(inner_product(frame.begin(), frame.end(), frame.begin(), 0.f));
                    if (norm > 0)
                        for (auto &v : frame)
                            v /= norm;
                }
                bank.push_back(r);
            }
    }
    for (int k = 0; k < cueCount; k++) {
        fs::path dir = fs::path("templates") / names[k];
        error_code ec;
        for (auto &file : fs::directory_iterator(dir, ec)) {
            if (file.path().extension() != ".wav")
                continue;
            auto clip = loadWav(file.path());
            if (clip.size() < frames * 240)
                continue;
            Reference r{Cue(k)};
            for (int i = 0; i < frames; i++)
                r.data[i] = fft.analyze(clip.data() + i * 240);
            bank.push_back(r);
            if (bank.size() >= 128)
                return bank;
        }
    }
    return bank;
}
inline float tone(const Block &b, float hz) {
    float k = 2 * cos(6.2831853 * hz / 48000), p = 0, q = 0;
    for (float v : b.x) {
        float y = v + k * p - q;
        q = p;
        p = y;
    }
    return max(0.f, (p * p + q * q - k * p * q) / 240);
}
#include "signatures.h"
struct Detector {
    Signatures measured;
    Spectral fft;
    Pattern history{};
    int pos = 0, used = 0;
    double previous = -1, next[cueCount] = {}, beepStart = -1;
    float floor = 1e-8, noise = 1e-9, scores[cueCount] = {};
    template <class Emit>
    void process(const Block &b, const Bank &refs, const Config &c, Emit emit) {
        if (previous >= 0 && abs(b.t - previous - .005) > .002) {
            used = 0;
            measured = {};
            beepStart = -1;
        }
        previous = b.t;
        float energy = inner_product(b.x.begin(), b.x.end(), b.x.begin(), 0.f);
        floor += (energy - floor) * (energy > floor ? .001f : .05f);
        auto &s = history[pos];
        s = fft.analyze(b.x.data());

        pos = (pos + 1) % frames;
        used = min(frames, used + 1);
        fill_n(scores, cueCount, 0.f);
        if (c.measured)
            measured.process(b, c, s, scores, emit);
        if (c.hz > 0 && c.hz < 23000) {
            float f = tone(b, c.hz), side = (tone(b, c.hz - 400) + tone(b, c.hz + 400)) * .5f;
            float h = c.hz < 11800 ? tone(b, 2 * c.hz) : 0;
            noise += (f - noise) * (f > noise ? .001f : .05f);
            float value = (f + .35f * min(h, f)) / (f + side + energy * .025f + 1e-10f);
            scores[0] = value;
            if (f > noise * c.snr / c.sensitivity && value * c.sensitivity >= c.threshold[0]) {
                if (beepStart < 0)
                    beepStart = b.t;
                if (b.t - beepStart >= .004 && beepStart >= next[0]) {
                    emit(Event{beepStart + c.offset, Pulse, value, true});
                    next[0] = beepStart + .09;
                }
            } else
                beepStart = -1;
        }
        if (used < frames || energy < max(1e-9f, .025f * floor))
            return;
        for (auto &r : refs) {
            if (r.builtin && !c.measured)
                continue;
            if (c.measured && (r.cue == Full || r.cue == Short || r.cue == Pulse))
                continue;
            float sum = 0;
            for (int i = 0; i < frames; i++) {
                auto &x = history[(pos + i) % frames];
                sum += inner_product(x.begin(), x.end(), r.data[i].begin(), 0.f);
            }
            float score = sum / frames;
            if (r.builtin && score < .94f)
                continue;

            scores[r.cue] = max(scores[r.cue], score);
        }
        double onset = b.t - .005 * (frames - 1);
        int best = -1;
        for (int i = 0; i < cueCount; i++) {
            if ((i == 0 && c.hz > 0) || (c.measured && (i == 0 || i == Full || i == Short)))
                continue;
            if (scores[i] * c.sensitivity >= c.threshold[i] &&
                (best < 0 || scores[i] > scores[best]))
                best = i;
        }
        if (best < 0 || onset < next[best])
            return;
        Cue k = Cue(best);
        if (k == Full || k == Short) {
            next[Full] = next[Short] = onset + .20;
            if (abs(scores[Full] - scores[Short]) < .045)
                k = Maybe;
        } else
            next[best] = onset + (best == 0 ? .09 : .7);
        emit(Event{onset + c.offset, k, scores[best], true});
    }
};
