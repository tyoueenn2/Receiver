#pragma once
#include "imgui.h"
#include "simulation.h"
#include <cstdio>
namespace ui = ImGui;
inline void hud(State s, double now, Config &c, float z, bool sim, bool connected) {
    auto v = s.view(now, c);
    auto d = ui::GetWindowDrawList();
    auto o = ui::GetWindowPos();
    auto pt = [&](float x, float y) { return ImVec2(o.x + x * z, o.y + y * z); };
    auto box = [&](float x, float y, float w, float h, unsigned color, float r = 0) {
        d->AddRectFilled(pt(x, y), pt(x + w, y + h), color, r * z);
    };
    unsigned white = 0xfffafafa, soft = 0xffb4a396, mint = 0xffc7e65e, amber = 0xff55bdff,
             red = 0xff7161ff;
    auto label = [&](float x, float y, float size, unsigned color, string msg) {
        auto font = ui::GetFont();
        float w = font->CalcTextSizeA(size * z, 1000, 0, msg.c_str()).x;
        d->AddText(font, size * z, pt(x - w / z / 2, y), color, msg.c_str());
    };
    auto seconds = [](double a, int n = 2) {
        char b[32];
        snprintf(b, sizeof b, "%.*fs", n, max(0., a));
        return string(b);
    };
    bool active = s.start >= 0 && v.left != 0, urgent = v.badge == "PEEK NOW",
         bait = !s.halved && v.left >= 7 && v.left <= 10.5;
    unsigned phase = v.left < 0     ? soft
                     : v.left <= 5  ? red
                     : v.left <= 10 ? 0xff428cff
                     : v.left <= 20 ? 0xff62eaff
                                    : white;
    box(0, 0, 450, 148, 0xff1e1611, 9);
    label(66, 12, 13, soft, s.sync >= .8 ? "FUSE / SYNC" : "FUSE / EST");
    label(66, 29, 27, phase, v.left < 0 ? "--.-s" : seconds(v.left, 1));
    label(384, 12, 13, soft, "FINAL PEEK");
    label(384, 29, 27, active ? (v.peek <= 0 ? red : white) : soft,
          !active       ? "--.--"
          : v.peek <= 0 ? "NOW"
                        : seconds(v.peek));
    unsigned accent = urgent ? red : v.badge == "PEEK HALF" ? amber : mint;
    box(144, 16, 162, 36, urgent && c.flash && fmod(now, .4) < .2 ? 0xff463586 : 0xff332822, 6);
    label(225, 23, 21, accent, v.badge);
    float w = 418, D = v.duration;
    box(16, 66, w, 13, 0xff45372b, 3);
    if (active)
        box(16, 66, w * v.progress, 13, v.impossible ? soft : mint, 3);
    auto zone = [&](float end, unsigned col, bool emph) {
        float x = 16 + w * (end - c.margin) / D;
        box(x, 66, w * c.margin / D, 13, (col & 0xffffff) | 0x98000000);
        box(x, emph ? 59 : 63, emph ? 4 : 2, emph ? 27 : 19, col);
    };
    if (D == 7) {
        box(225, 63, 2, 19, white);
        if (c.marker && !s.halved)
            zone(3.5, amber, bait);
    }
    zone(D, red, false);
    label(81, 87, 15, bait ? amber : soft,
          s.ambiguous                  ? (s.halved ? "HALVED ?" : "TAP UNCERTAIN")
          : s.halved                   ? "HALVED"
          : active && v.elapsed >= 3.5 ? "HALF EST."
          : active                     ? "Half in " + seconds(3.5 - v.elapsed)
                                       : "FRESH");
    label(225, 87, 15, white, active ? "Peek in " + seconds(v.peek) : "Peek  --");
    label(365, 87, 15, white, "Defuse in " + seconds(v.finish));
    box(16, 111, w, 5, 0xff45372b);
    if (v.left > 0)
        box(16, 111, w * min(1., v.left / 45), 5, phase);
    auto tick = [&](float t, unsigned col) { box(16 + w * t / 45, 108, 2, 11, col); };
    for (int i : {5, 10, 20})
        tick(i, soft);
    tick(s.halved ? 3.5 : 7, red);
    if (active && v.left >= v.finish)
        tick(v.left - v.finish, mint);
    label(225, 125, 13, soft,
          string(sim          ? "SIM"
                 : !connected ? "NO AUDIO"
                 : s.broken   ? "AUDIO GAP"
                              : "LIVE") +
              "    /    NEW " + (s.halved ? "3.5" : "7.0") + "s    /    " +
              (v.left == 0                                 ? "EXPIRED"
               : v.impossible                              ? "TOO LATE"
               : !s.reliable || s.sync < .8 || s.ambiguous ? "UNCERTAIN"
                                                           : "POSSIBLE"));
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
