#pragma once
#include "audio.h"
#include <iomanip>
inline bool persist(Config &c, bool save, fs::path path = "spike-settings.ini") {
    fstream f(path, save ? ios::out : ios::in);
    if (!f)
        return false;
    Config v = c;
    auto field = [&](const char *key, auto &x) {
        if (save)
            f << key << " " << x << "\n";
        else {
            string name;
            f >> name >> x;
            if (name != key)
                f.setstate(ios::failbit);
        }
    };
#define FIELD(x) field(#x, v.x)
    FIELD(margin);
    FIELD(opacity);
    FIELD(scale);
    FIELD(offset);
    FIELD(sensitivity);
    FIELD(hz);
    FIELD(snr);
    FIELD(fps);
    FIELD(x);
    FIELD(y);
    FIELD(locked);
    FIELD(marker);
    FIELD(flash);
    FIELD(trust);
    // Preserve the old settings layout so round-end thresholds keep their positions.
    float reserved = 0;
    for (int i = 0; i < cueCount; i++) {
        if (i == Done)
            field("threshold", reserved);
        field("threshold", v.threshold[i]);
    }
    for (auto &x : v.period)
        field("period", x);
    for (auto &x : v.keys)
        field("key", x);
    string id = v.device;
    if (save)
        f << quoted(id);
    else
        f >> quoted(id);
    if (!f || id.size() >= sizeof v.device || v.scale < .5 || v.scale > 3 || v.fps < 10 ||
        v.fps > 240 || v.margin < .4f || v.margin > 1.2f || v.sensitivity <= 0 || v.opacity < .1 ||
        v.opacity > 1)
        return false;
    for (float p : v.period)
        if (p <= 0)
            return false;
    strcpy(v.device, id.c_str());
    if (save)
        f << "\nmeasured " << v.measured << "\n";
    else {
        string option;
        if (f >> option && option == "measured")
            f >> v.measured;
    }
    c = v;
    return true;
#undef FIELD
}
