#pragma once
#ifndef __wasm__
#include <cmath>
#endif
#include "timed_shape.hpp"

namespace receiver {
// No platform or clock dependencies. The browser builds this same controller as WebAssembly.
struct TimedRoute {
    struct Point { double x, y; };
    struct Move { int x, y; };
    double phase = 0, duration = 0, carry_x = 0, carry_y = 0;
    Point previous{};
    static double clamp(double x, double a, double b) { return x < a ? a : x > b ? b : x; }
    static double length(Point p) {
#ifdef __wasm__
        return __builtin_sqrt(p.x*p.x + p.y*p.y);
#else
        return std::sqrt(p.x*p.x + p.y*p.y);
#endif
    }
    static Point sample(double t) {
        const double f = clamp(t,0,1) * 64;
        int i = f >= 64 ? 63 : int(f);
        const auto& a = timed_shape[i];
        const auto& b = timed_shape[i+1];
        return {a[0]+(b[0]-a[0])*(f-i), a[1]+(b[1]-a[1])*(f-i)};
    }
    // Rotate and scale the remaining curve to end exactly at the newest relative goal.
    Point route(Point goal, double fraction) const {
        const auto a = sample(phase);
        const auto b = sample(phase + (1-phase)*fraction);
        const double x = 1-a.x, y = -a.y, norm = x*x+y*y;
        if (norm < 1e-12) return {goal.x*fraction, goal.y*fraction};
        const double u = ((b.x-a.x)*x+(b.y-a.y)*y)/norm;
        const double v = ((b.y-a.y)*x-(b.x-a.x)*y)/norm;
        return {goal.x*u-goal.y*v, goal.y*u+goal.x*v};
    }
    void reset() { *this = {}; }
    Move step(double ex, double ey, double dt_ms, int strength, double deadzone,
              double gx, double gy, int xmin, int xmax, int ymin, int ymax) {
        const double distance = length({ex,ey});
        if (strength <= 0 || distance <= deadzone || dt_ms > 50 || dt_ms < 0) {
            reset();
            return {};
        }
        Point goal{ex*gx, ey*gy};
        if (previous.x*goal.x+previous.y*goal.y < 0) reset();
        previous = goal;
        if (duration == 0) duration = 55 + clamp(distance,0,600)*.28;
        if (dt_ms == 0) return {};
        const double advance = clamp(dt_ms,0,33.333334) * (strength*.01) / duration;
        const double fraction = clamp(advance/(1-phase),0,1);
        auto move = route(goal,fraction);
        // Preserve sub-count motion between updates, without accumulating clipped output.
        auto quantize = [](double d, double& carry, int lo, int hi) {
            double bounded = clamp(d+carry,lo,hi);
            int whole = int(bounded);
            carry = bounded-whole;
            return whole;
        };
        Move result{quantize(move.x,carry_x,xmin,xmax),quantize(move.y,carry_y,ymin,ymax)};
        phase += advance;
        if (phase >= 1-1e-9) phase = duration = 0;
        return result;
    }
};
} // namespace receiver
