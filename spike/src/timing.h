#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include <string>
#include <chrono>
using namespace std;
inline double clockSec() {
    return chrono::duration<double>(chrono::steady_clock::now().time_since_epoch()).count();
}
enum Cue { Pulse, Plant, Full, Short, Done, Boom, Maybe, Toggle, Clear, Reset, Gap };
constexpr int cueCount = Boom + 1;
constexpr const char *names[] = {"spike_beep",
                                 "plant_complete",
                                 "defuse_tap_full",
                                 "defuse_tap_halved",
                                 "defuse_complete",
                                 "spike_explosion",
                                 "ambiguous",
                                 "toggle",
                                 "clear",
                                 "reset",
                                 "gap"};
struct Event {
    double t;
    Cue cue;
    float score = 1;
    bool acoustic = false;
};
struct Config {
    float margin = .5f, opacity = .85f, scale = 1, offset = 0, sensitivity = 1, hz = 0, snr = 6;
    float threshold[cueCount] = {.6f, .83f, .83f, .83f, .83f, .83f};
    float period[4] = {1, .5, .25, .134};
    int fps = 60, x = 100, y = 100, keys[10] = {6, 7, 8, 9, 10, 11, 106, 107, 108, 109};
    bool measured = true;
    bool locked = true, marker = true, flash = false, trust = false;
    char device[512] = {};
};
struct View {
    double left = -1, progress = 0, peek = -1, finish = 0, elapsed = 0, duration = 7;
    string badge = "IDLE";
    bool impossible = false, fuseLimited = false, active = false;
    double peekAt = 0; // Seconds from this tap, including the configured lead.
    double countdownFraction() const { return peekAt > 0 ? clamp(peek / peekAt, 0., 1.) : 0.; }
    int height() const { return !active ? 102 : impossible ? 158 : 268; }
};
struct State {
    double alternative = -1; // Later plausible completion for an unresolved tap.
    double fuse = -1, start = -1, duration = 7, last = -100, anchor = -1;
    int phase = -1, candidate = -1, count = 0;
    bool livePlant = false;
    bool halved = false, ambiguous = false, reliable = false, ended = false, expired = false,
         broken = false;
    float sync = 0, confidence = 0;
    // Three observed intervals confirm a phase. Missing beats contribute
    // clock periods, never votes. Fit the transition to all four onsets.
    array<double, 4> origins{};
    int periods = 0;
    void beep(double t, const Config &c) {
        if (t - last < .09)
            return;
        double dt = t - last;
        last = t;
        int p = -1;
        for (int i = 0; i < 4; i++)
            if (abs(dt / c.period[i] - 1) < .16)
                p = i;

        if (candidate > phase && p < candidate && abs(dt / c.period[candidate] - 2) < .22 &&
            periods < 6) {
            periods += 2;
            return;
        }
        if (p < 0 || p <= phase) {
            count = 0;
            candidate = p == phase ? p : -1;
            return;
        }
        if (candidate != p || count == 0) {
            candidate = p;
            count = periods = 0;
            origins[0] = t - dt;
        }
        origins[++count] = t - (++periods) * double(c.period[p]);
        if (count < 3)
            return;
        count = 0;
        sort(origins.begin(), origins.end());
        anchor = (origins[1] + origins[2]) * .5;
        double boundary[] = {45, 20, 10, 5};
        double estimate = anchor + boundary[p];
        if (phase >= 0 && p > 0) {
            if (sync >= .8 && abs(estimate - fuse) > 1.6) {
                candidate = -1;
                count = 0;
                return;
            }
            fuse = estimate;
            sync = .9f;
        } else if (fuse < 0) {
            fuse = estimate;
            sync = .35f;
        }
        phase = p;
    }
    void apply(Event e, const Config &c) {
        double t = e.t;
        switch (e.cue) {
        case Reset:
            *this = {};
            return;
        case Plant:
            *this = {};
            fuse = t + 45;
            sync = 1;
            phase = 0;
            livePlant = e.acoustic;
            reliable = !e.acoustic || c.trust;
            return;
        case Boom:
        case Done:
            *this = {};
            expired = e.cue == Boom;
            ended = !expired;
            return;
        case Gap:
            broken = true;
            reliable = false;
            candidate = -1;
            count = 0;
            last = -100;
            return;
        default:
            break;
        }
        if (ended || expired || (fuse >= 0 && t >= fuse)) {
            if (e.cue != Pulse && e.cue != Full && e.cue != Short && e.cue != Maybe)
                return;
            *this = {};
        }
        switch (e.cue) {
        case Pulse:
            beep(t, c);
            break;
        case Toggle:
            halved = !halved;
            ambiguous = false;
            break;
        case Clear:
            if (!halved && start >= 0 && (ambiguous || t - start >= 3.5))
                reliable = false;
            alternative = -1;
            start = -1;
            ambiguous = false;
            break;
        case Full:
        case Maybe:
        case Short:
            start = t;
            confidence = e.score;
            ambiguous = e.cue == Maybe || (halved && e.cue == Full);
            alternative = ambiguous && !halved ? t + 7 : -1;
            halved |= e.cue == Short;
            duration = halved || ambiguous ? 3.5 : 7;
            if (e.acoustic && !c.trust)
                reliable = false;
            break;
        default:
            break;
        }
    }
    View view(double now, const Config &c) const {
        View v;
        if (fuse >= 0)
            v.left = max(0., fuse - now);
        double fresh = halved ? 3.5 : 7.;
        v.duration = start >= 0 ? duration : fresh;
        v.finish = fresh;
        double earliest = now + fresh;
        if (start >= 0) {
            v.elapsed = max(0., now - start);
            v.progress = min(1., v.elapsed / duration);
            v.finish = max(0., start + duration - now);
            // Compare two absolute deadlines. An estimated cadence alone cannot
            // establish a last safe start. Never apply the movement lead twice.
            v.active = !ended && !expired && v.left != 0;
            double target = start + duration;
            if (sync >= .8 && fuse >= 0 && fuse - duration < target) {
                target = fuse - duration;
                v.fuseLimited = true;
            }
            v.peekAt = max(0., target - start - c.margin);
            v.peek = start + v.peekAt - now;
            earliest = min(earliest, start + duration);
        }
        v.impossible = v.left > 0 && (!livePlant || c.trust) && reliable && !broken && !ambiguous &&
                       sync >= .8 && earliest > fuse + .35 + abs(c.offset);
        if (ended)
            return v;
        if (expired || v.left == 0) {
            v.badge = "FUSE EXPIRED";
            v.left = 0;
            v.progress = 0;
        } else if (v.impossible)
            v.badge = "WIN BY TIME";
        else if (start >= 0)
            v.badge = v.peek <= 0 ? "PEEK NOW"
                      : c.marker && !halved && duration == 7 && v.elapsed >= 3.5 - c.margin &&
                              v.elapsed < 3.5
                          ? "PEEK HALF"
                          : "DEFUSING";
        else if (halved)
            v.badge = "HALVED";
        else if (sync < .8)
            v.badge = "SYNCING";
        return v;
    }
};
// Keep acoustic onset order even when a longer template finishes second.
struct Timeline {
    vector<Event> events;
    State s;
    void add(Event e, const Config &c) {
        if (events.size() >= 16384) {
            events.erase(events.begin(), events.begin() + 512);
            s.reliable = false;
        }
        auto at = upper_bound(events.begin(), events.end(), e.t,
                              [](double t, Event b) { return t < b.t; });
        if (at == events.end()) {
            events.push_back(e);
            s.apply(e, c);
        } else {
            events.insert(at, e);
            rebuild(1e20, c);
        }
    }
    void rebuild(double t, const Config &c) {
        s = {};
        for (auto e : events)
            if (e.t <= t)
                s.apply(e, c);
    }
};
