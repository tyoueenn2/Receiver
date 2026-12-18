#include "receiver/control.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace receiver {
void validate_pattern(const RcsPattern& p) {
    auto coordinate = [](float n) { return std::abs(n) <= 65536; };
    if (p.points.size() > 512 || p.name.size() > 96 || p.media.size() > 4096 ||
        p.name.find('\0') != std::string::npos || p.media.find('\0') != std::string::npos || p.first < 0 ||
        p.last < p.first || p.last > 100000000 || p.interval < 1 || p.interval > 60000 ||
        !(p.scale >= .01f && p.scale <= 10) || !coordinate(p.origin_x) || !coordinate(p.origin_y) ||
        !coordinate(p.shift_x) || !coordinate(p.shift_y))
        throw std::runtime_error("Invalid RCS pattern, scale or clip bounds");
    for (size_t i = 0; i < p.points.size(); ++i) {
        const auto& pt = p.points[i];
        if (!coordinate(pt.x) || !coordinate(pt.y) ||
            (i == 0 ? pt.delay_ms != 0 : pt.delay_ms < 1 || pt.delay_ms > 60000))
            throw std::runtime_error("Invalid RCS point or interval");
    }
}
int RcsPattern::time_at(size_t index) const {
    int t = 0;
    for (size_t i = 0; i < points.size() && i <= index; ++i)
        t += points[i].delay_ms;
    return t;
}
namespace {
Offset interpolate(const RcsPattern& p, size_t i, double elapsed, bool smooth) {
    auto pt = p.points[i];
    if (smooth && i + 1 < p.points.size()) {
        const auto& next = p.points[i + 1];
        const float f = float(elapsed / next.delay_ms);
        pt.x += (next.x - pt.x) * f;
        pt.y += (next.y - pt.y) * f;
    }
    return {(pt.x - p.origin_x) * p.scale + p.shift_x, (pt.y - p.origin_y) * p.scale + p.shift_y};
}
} // namespace
Offset RcsPattern::sample(double ms, bool smooth, bool loop) const {
    if (points.empty())
        return {};
    ms = std::max(0., ms);
    if (loop)
        ms = std::fmod(ms, time_at(points.size()) + interval);
    size_t i = 0;
    while (i + 1 < points.size() && ms >= points[i + 1].delay_ms)
        ms -= points[++i].delay_ms;
    return interpolate(*this, i, ms, smooth);
}
void AssistanceInput::prepare(const Settings& s) {
    play = {};
    playing = false;
    offset = released = {};
    start = release = 0;
    times.clear();
    int time = 0;
    for (auto& pt : s.rcs.pattern.points)
        times.push_back(time += pt.delay_ms);
}
Offset RcsSettings::offset(double elapsed_ms) const {
    auto v = pattern.sample(elapsed_ms * speed, smooth, loop);
    return {v.x * strength_x, v.y * strength_y};
}
bool Binding::update(bool pressed, bool click) {
    if (click && pressed && !down)
        latched = !latched;
    down = pressed;
    return click ? latched : pressed;
}
void AssistanceInput::update(const Settings& s, uint8_t physical, bool ready, int64_t now) {
    auto held = [&](int button) { return button && (physical & (1u << (button - 1))); };
    const auto& r = s.rcs;
    if (!ready) {
        primary = alternate = radius = play = {};
        activated = second_radius = playing = false;
        start = release = 0;
        offset = released = {};
        // A held button on arming must not count as a new click.
        primary.down = held(s.activation_button);
        alternate.down = held(s.secondary_button);
        radius.down = held(s.tracking.fov_button);
        play.down = held(r.button);
        return;
    }
    bool a = primary.update(held(s.activation_button), s.primary_click);
    bool b = alternate.update(held(s.secondary_button), s.alternate_click);
    activated = s.constant_tracking || a || b;
    second_radius =
        s.tracking.dynamic_fov && radius.update(held(s.tracking.fov_button), s.tracking.fov_click);
    const bool run = r.enabled && !times.empty() && times.size() == r.pattern.points.size() &&
                     play.update(held(r.button), r.click);
    if (run && !playing)
        start = now;
    if (!run && playing) {
        release = now;
        released = offset;
    }
    playing = run;
    if (run) {
        double ms = std::max(0., (now - start) / 1e6 * r.speed);
        if (r.loop)
            ms = std::fmod(ms, times.back() + r.pattern.interval);
        const size_t i = std::upper_bound(times.begin(), times.end(), ms) - times.begin() - 1;
        auto v = interpolate(r.pattern, i, ms - times[i], r.smooth);
        offset = {v.x * r.strength_x, v.y * r.strength_y};
    } else if (r.enabled && r.return_ms && release) {
        float f = float(std::clamp(1. - (now - release) / 1e6 / r.return_ms, 0., 1.));
        offset = {released.x * f, released.y * f};
    } else
        offset = {};
}
} // namespace receiver
