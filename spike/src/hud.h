#pragma once
#include "imgui.h"
#include "simulation.h"
#include <cstdio>
namespace ui = ImGui;
inline void hud(const State &s, const View &v, double now, const Config &c, float z, bool sim,
                bool connected) {
    auto d = ui::GetWindowDrawList();
    auto o = ui::GetWindowPos();
    auto pt = [&](float x, float y) { return ImVec2(o.x + x * z, o.y + y * z); };
    auto box = [&](float x, float y, float w, float h, unsigned color, float r = 0) {
        if (w > 0)
            d->AddRectFilled(pt(x, y), pt(x + w, y + h), color, r * z);
    };
    constexpr unsigned white = 0xfffafafa, soft = 0xffc5b7ae, teal = 0xffc8e860, amber = 0xff62caff,
                       red = 0xff796cff, blue = 0xffffbf78, track = 0xff42342b;
    auto label = [&](float x, float y, float size, unsigned color, const string &msg,
                     bool right = false) {
        auto font = ui::GetFont();
        if (right)
            x -= font->CalcTextSizeA(size * z, 1000, 0, msg.c_str()).x / z;
        d->AddText(font, size * z, pt(x, y), color, msg.c_str());
    };
    auto sec = [](double t) {
        char b[32];
        snprintf(b, sizeof b, "%.2fs", max(0., t));
        return string(b);
    };
    constexpr float w = 414;
    auto bar = [&](float y, double fraction, unsigned col) {
        box(18, y, w, 9, track, 4);
        box(18, y, w * clamp(fraction, 0., 1.), 9, col, 4);
    };
    auto phase = v.left < 0     ? soft
                 : v.left <= 5  ? red
                 : v.left <= 10 ? amber
                 : v.left <= 20 ? 0xff7aeaff
                                : white;
    box(0, 0, 450, v.height(), 0xff1e1713);
    label(18, 12, 14, soft,
          string(sim          ? "SIM"
                 : !connected ? "NO AUDIO"
                 : s.broken   ? "AUDIO GAP"
                              : "LIVE") +
              "  /  FUSE " + (s.sync >= .8 ? "SYNC" : "EST."));
    label(432, 7, 24, phase, v.left < 0 ? "--.--s" : sec(v.left), true);
    bar(39, v.left / 45, phase);
    // Stagger the labels below the two permanent cutoff ticks.
    auto cutoff = [&](float seconds, float y, string text, unsigned col) {
        float x = 18 + w * seconds / 45;
        box(x, 36, 2, y - 28, col);
        box(x, y + 7, 100 - x, 2, col);
        label(108, y, 15, col, text);
    };
    cutoff(7, 54, "FULL   7.0s", blue);
    cutoff(3.5, 75, "HALVED 3.5s", amber);
    label(432, 62, 17,
          v.impossible             ? teal
          : v.badge == "PEEK HALF" ? amber
          : v.badge == "PEEK NOW"  ? red
                                   : white,
          v.badge, true);
    if (!v.active)
        return;
    box(18, 100, w, 1, track);
    label(18, 111, 16, soft,
          s.ambiguous       ? "DEFUSE  /  UNCERTAIN"
          : v.duration == 7 ? "DEFUSE  /  FULL"
                            : "DEFUSE  /  HALVED");
    label(432, 107, 22, white, sec(v.finish), true);
    bar(137, v.finish / v.duration, v.impossible ? soft : blue);
    if (v.impossible)
        return;
    auto accent = v.peek <= 0 ? red : teal;
    label(18, 162, 15, soft, "PEEK WINDOW");
    label(432, 162, 15, soft,
          string(v.fuseLimited ? "FUSE CUTOFF" : "DEFUSE END") + "  -  " +
              to_string(lround(c.margin * 1000)) + " ms",
          true);
    float mark = 18 + w * v.peekAt / v.duration;
    box(18, 186, w, 10, track, 4);
    box(mark, 186, 432 - mark, 10, red, 3);
    box(mark, 182, 2, 18, white);
    float cursor = 18 + w * v.progress;
    d->AddCircleFilled(pt(cursor, 191), 6 * z, white);
    d->AddCircleFilled(pt(cursor, 191), 3 * z, 0xff201912);
    if (c.flash && v.peek <= 0 && fmod(now, .4) < .2)
        box(10, 208, 430, 52, 0xff392039, 5);
    label(18, 215, 17, accent, "FINAL PEEK IN");
    label(432, 209, 26, accent, v.peek <= 0 ? "NOW" : sec(v.peek), true);
    bar(244, v.countdownFraction(), accent);
}
inline void simulate(Simulation &a) {
    for (int i = 1; i <= Boom; i++) {
        if (i % 3 != 1)
            ui::SameLine();
        if (ui::Button(names[i]))
            a.insert(Cue(i));
    }
    if (ui::Button("Fake + re-tap after 2s")) {
        a.insert(Full);
        a.insert(Full, 2);
    }
    ui::SameLine();
    if (ui::Button(a.paused ? "Resume" : "Pause"))
        a.paused = !a.paused;
    ui::SameLine();
    if (ui::Button("Restart"))
        a = {};
    ui::SliderInt("Phase (0-3)", &a.phase, 0, 3);
    if (ui::Button("Beep train"))
        a.transition(false, false);
    ui::SameLine();
    if (ui::Button("Missed"))
        a.transition(true, false);
    ui::SameLine();
    if (ui::Button("Duplicate"))
        a.transition(false, true);
    ui::SliderFloat("Delivery delay", &a.latency, 0, 1);
    ui::SliderFloat("Speed", &a.speed, .1, 4);
    float t = a.time;
    if (ui::SliderFloat(
            "Timeline", &t, 0,
            max({60.f, t + 1, a.line.events.empty() ? 0.f : float(a.line.events.back().t + 8)}))) {
        a.time = t;
        a.paused = true;
    }
}
