#pragma once
#include "timing.h"
#include <atomic>
#include <thread>
#include <mutex>
#include <fstream>
#include <cstring>
#include <filesystem>
#include <condition_variable>
namespace fs = std::filesystem;
struct Block {
    double t = 0;
    array<float, 240> x{};
};
template <class T, unsigned N> struct Ring {
    array<T, N> data;
    atomic<unsigned> r{}, w{};
    bool push(const T &v) {
        unsigned i = w;
        if (i - r >= N)
            return false;
        data[i % N] = v;
        w = i + 1;
        return true;
    }
    bool pop(T &v) {
        unsigned i = r;
        if (i == w)
            return false;
        v = data[i % N];
        r = i + 1;
        return true;
    }
};
struct Converter {
    Block b;
    int n = 0;
    double next = 0;
    float prev = 0;
    template <class F> void sample(float value, double t, double rate, F &&emit) {
        if (!next) {
            next = t;
            prev = value;
        }
        while (next <= t) {
            if (!n)
                b.t = next;
            b.x[n++] = value + float(clamp((t - next) * rate, 0., 1.)) * (prev - value);
            if (n == 240) {
                emit(b);
                n = 0;
            }
            next += 1. / 48000;
        }
        prev = value;
    }
};
inline float decode(const unsigned char *p, int bytes, bool fp) {
    if (fp && bytes == 4) {
        float f;
        memcpy(&f, p, 4);
        return isfinite(f) ? f : 0;
    }
    if (bytes == 1)
        return (int(*p) - 128) / 128.f;
    int32_t v = 0;
    memcpy((char *)&v + 4 - bytes, p, bytes);
    return v / 2147483648.f;
}
using Clip = vector<float>;
inline Clip loadWav(fs::path path) {
    ifstream f(path, ios::binary);
    auto num = [&](int n = 4) {
        unsigned a = 0;
        f.read((char *)&a, n);
        return a;
    };
    if (num() != 0x46464952)
        return {};
    num();
    if (num() != 0x45564157)
        return {};
    unsigned rate = 0, ch = 0, width = 0, type = 0;
    while (f) {
        unsigned id = num(), len = num();
        auto pos = f.tellg();
        if (id == 0x20746d66 && len >= 16) {
            type = num(2);
            ch = num(2);
            rate = num();
            num();
            num(2);
            width = num(2) / 8;
            if (type == 65534 && len >= 40) {
                f.seekg(8, ios::cur);
                type = num(2);
            }
        } else if (id == 0x61746164 && rate >= 8000 && rate <= 384000 && ch && ch <= 32 && width &&
                   width <= 4 && (type == 1 || (type == 3 && width == 4))) {
            Clip out;
            Converter conv;
            unsigned char frame[128];
            unsigned size = ch * width;
            for (unsigned i = 0; i < len / size && i < rate * 600 && f.read((char *)frame, size);
                 i++) {
                float sum = 0;
                for (unsigned j = 0; j < ch; j++)
                    sum += decode(frame + j * width, width, type == 3);
                conv.sample(sum / ch, 1. + double(i) / rate, rate,
                            [&](Block b) { out.insert(out.end(), b.x.begin(), b.x.end()); });
            }
            return out;
        }
        f.seekg(pos + streamoff(len + (len & 1)));
    }
    return {};
}
inline bool saveWav(fs::path path, const Clip &v) {
    ofstream f(path, ios::binary);
    auto put = [&](int a, int n = 4) { f.write((char *)&a, n); };
    f << "RIFF";
    put(36 + 2 * v.size());
    f << "WAVEfmt ";
    put(16);
    put(1, 2);
    put(1, 2);
    put(48000);
    put(96000);
    put(2, 2);
    put(16, 2);
    f << "data";
    put(2 * v.size());
    for (float x : v)
        put(int(clamp(x, -1.f, 1.f) * 32767), 2);
    return bool(f.flush());
}
