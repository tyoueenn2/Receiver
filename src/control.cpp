#include "receiver/control.hpp"
#include "receiver/color.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif
namespace receiver {
void MotionTracker::reset() {
    previous_ = {};
    velocity_ = {};
    received_ = 0;
    have_ = false;
}
void MotionTracker::observe(const Telemetry& t, int64_t now, float window_ms) {
    if (!t.ready || !t.has_motion) {
        reset();
        return;
    }
    if (!have_ || t.server != previous_.server || t.motion_generation != previous_.motion_generation ||
        now < received_ || now - received_ > 50'000'000 || t.sample_ns <= previous_.sample_ns ||
        t.sample_ns - previous_.sample_ns > 100'000'000) {
        velocity_ = {};
        previous_ = t;
        received_ = now;
        have_ = true;
        return;
    }
    auto difference = [&](int64_t a, int64_t b) {
        if (t.motion_counters_64)
            return static_cast<long double>(a) - static_cast<long double>(b);
        uint32_t delta = uint32_t(a) - uint32_t(b);
        return static_cast<long double>(delta <= 0x7fffffffu ? int64_t(delta)
                                                             : int64_t(delta) - 0x100000000ll);
    };
    double dt = double(t.sample_ns - previous_.sample_ns) / 1e9;
    double x = double(difference(t.total_x, previous_.total_x) / dt);
    double y = double(difference(t.total_y, previous_.total_y) / dt);
    // Discontinuities are not physical intent. Re-baseline without producing assistance.
    if (std::abs(x) > 10'000'000 || std::abs(y) > 10'000'000) {
        velocity_ = {};
        previous_ = t;
        received_ = now;
        return;
    }
    double a = -std::expm1(-dt * 1000 / window_ms);
    velocity_.x += a * (x - velocity_.x);
    velocity_.y += a * (y - velocity_.y);
    if (t.motion_age_us >= window_ms * 1000)
        velocity_.x = velocity_.y = 0;
    velocity_.available = true;
    previous_ = t;
    received_ = now;
}
MotionEstimate MotionTracker::estimate(int64_t now) const {
    if (!have_ || now < received_ || now - received_ > 50'000'000)
        return {};
    return velocity_;
}
double direction_multiplier(double ex, double ey, MotionEstimate m, const DirectionSettings& s) {
    if (!s.enabled)
        return 1;
    if (!m.available || !std::isfinite(m.x) || !std::isfinite(m.y))
        return 0;
    double speed = std::hypot(m.x, m.y), distance = std::hypot(ex, ey);
    if (distance < 1e-9)
        return 0;
    double cosine = speed > 1e-9 ? std::clamp((ex * m.x + ey * m.y) / (distance * speed), -1., 1.) : 0;
    double moving = s.mode == 0 ? 1 - s.strength * cosine : 1 + s.strength * cosine;
    if (s.mode == 2) {
        double right_weight = (ex / distance + 1) * .5;
        double side = s.left_strength + (s.right_strength - s.left_strength) * right_weight;
        moving = 1 + s.strength * std::max(0., cosine) * (side - 1);
    }
    double blend = std::clamp(speed / s.slow_speed, 0., 1.);
    return std::clamp(s.slow_strength + blend * (moving - s.slow_strength), 0., 2.);
}
Letterbox letterbox(int w, int h, int n) {
    if (w <= 0 || h <= 0 || n <= 0)
        throw std::invalid_argument("Invalid image dimensions");
    float scale = std::min(float(n) / w, float(n) / h);
    int rw = std::max(1, int(std::round(w * scale))), rh = std::max(1, int(std::round(h * scale)));
    return {scale, rw, rh, (n - rw) / 2, (n - rh) / 2, n};
}
float iou(const Detection& a, const Detection& b) {
    float area = std::max(0.f, std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x)) *
                 std::max(0.f, std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y));
    float denom = a.w * a.h + b.w * b.h - area;
    return denom > 0 ? area / denom : 0;
}
std::vector<Detection> decode_yolo(std::span<const float> out, int count, int nc, int width, int height,
                                   int input, const Settings& s) {
    if (count <= 0 || nc <= 0 || out.size() != size_t(count) * (size_t(nc) + 4))
        throw std::runtime_error("YOLO output must be [1,4+classes,candidates]");
    auto box = letterbox(width, height, input);
    std::vector<int> selected;
    if (!s.classes.empty()) {
        auto add = [&](int cls) {
            if (cls >= 0 && cls < nc)
                selected.push_back(cls);
        };
        for (int cls : s.classes)
            add(cls);
        add(s.class_preference.class_id);
        if (selected.empty())
            return {};
        std::sort(selected.begin(), selected.end());
        selected.erase(std::unique(selected.begin(), selected.end()), selected.end());
    }
    struct Candidate {
        Detection detection;
        int index;
    };
    std::vector<Candidate> candidates;
    constexpr int block_size = 256;
    constexpr int nms_limit = 1000;
    candidates.reserve(size_t(std::min(count, nms_limit)));
    std::array<float, block_size> scores;
    std::array<int, block_size> labels;
    // Use a strict comparison to keep the first class on ties while admitting
    // scores exactly at the confidence threshold.
    const float minimum = std::max(-1.f, std::nextafter(s.confidence, -std::numeric_limits<float>::infinity()));
    for (int offset = 0; offset < count;) {
        const int length = std::min(block_size, count - offset);
        std::fill_n(scores.begin(), length, minimum);
        std::fill_n(labels.begin(), length, -1);
        // Each class row is contiguous in the raw tensor. Process a tile of
        // candidates at a time so their best scores stay hot in cache.
        auto scan = [&](int cls) {
            const float* row = out.data() + (size_t(cls) + 4) * count + offset;
            int i = 0;
#if defined(__SSE2__) || defined(_M_X64)
            // Keep the first winner on ties. The finite upper bound rejects
            // positive infinity while preserving the scalar handling of scores > 1.
            const auto upper = _mm_set1_ps(std::numeric_limits<float>::max());
            const auto label = _mm_set1_epi32(cls);
            for (; i + 4 <= length; i += 4) {
                const auto values = _mm_loadu_ps(row + i);
                const auto previous = _mm_loadu_ps(scores.data() + i);
                const auto better = _mm_cmpgt_ps(values, previous);
                if (!_mm_movemask_ps(better))
                    continue;
                const auto valid = _mm_and_ps(better, _mm_cmple_ps(values, upper));
                _mm_storeu_ps(scores.data() + i, _mm_or_ps(_mm_and_ps(valid, values),
                                                          _mm_andnot_ps(valid, previous)));
                auto* dest = reinterpret_cast<__m128i*>(labels.data() + i);
                const auto mask = _mm_castps_si128(valid);
                _mm_storeu_si128(dest, _mm_or_si128(_mm_and_si128(mask, label),
                                                     _mm_andnot_si128(mask, _mm_loadu_si128(dest))));
            }
#endif
            for (; i < length; ++i) {
                const float score = row[i];
                if (score > scores[i] && std::isfinite(score)) {
                    scores[i] = score;
                    labels[i] = cls;
                }
            }
        };
        if (s.classes.empty()) {
            for (int cls = 0; cls < nc; ++cls)
                scan(cls);
        } else {
            for (int cls : selected)
                scan(cls);
        }
        for (int j = 0; j < length; ++j) {
            const auto score = scores[j];
            const int cls = labels[j];
            if (cls < 0 || score > 1)
                continue;
            const size_t i = size_t(offset + j);
            const float cx = out[i], cy = out[count + i], w = out[2ull * count + i], h = out[3ull * count + i];
            if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(w) || !std::isfinite(h) ||
                w <= 0 || h <= 0)
                continue;
            const float x1 = std::clamp((cx - w * .5f - box.left) / box.scale, 0.f, float(width));
            const float y1 = std::clamp((cy - h * .5f - box.top) / box.scale, 0.f, float(height));
            const float x2 = std::clamp((cx + w * .5f - box.left) / box.scale, 0.f, float(width));
            const float y2 = std::clamp((cy + h * .5f - box.top) / box.scale, 0.f, float(height));
            if (x2 > x1 && y2 > y1)
                candidates.push_back({{x1, y1, x2 - x1, y2 - y1, score, cls}, int(i)});
        }
        offset += length;
    }
    // Preserve model order for equal scores in both the cap and NMS.
    auto better = [](const Candidate& a, const Candidate& b) {
        if (a.detection.score != b.detection.score)
            return a.detection.score > b.detection.score;
        return a.index < b.index;
    };
    if (candidates.size() > nms_limit) {
        std::nth_element(candidates.begin(), candidates.begin() + nms_limit, candidates.end(), better);
        candidates.resize(nms_limit);
    }
    std::sort(candidates.begin(), candidates.end(), better);
    std::vector<Detection> kept;
    constexpr size_t detection_limit = 300;
    kept.reserve(std::min(candidates.size(), detection_limit));
    for (const auto& candidate : candidates) {
        const auto& d = candidate.detection;
        bool suppressed = false;
        for (auto& k : kept)
            if (k.cls == d.cls && iou(k, d) > s.nms_iou) {
                suppressed = true;
                break;
            }
        if (!suppressed)
            kept.push_back(d);
        if (kept.size() == detection_limit)
            break;
    }
    return kept;
}
namespace {
struct MinimumJerkStep {
    double displacement, velocity, acceleration;
};

MinimumJerkStep plan_minimum_jerk_axis(double error, double velocity, double acceleration, double horizon,
                                       double phase) {
    // Position starts at zero with the current derivatives and reaches error at rest.
    const double c1 = velocity * horizon;
    const double c2 = .5 * acceleration * horizon * horizon;
    const double c3 = 10 * error - 6 * c1 - 3 * c2;
    const double c4 = -15 * error + 8 * c1 + 3 * c2;
    const double c5 = 6 * error - 3 * c1 - c2;
    const double t = phase;
    return {
        t * (c1 + t * (c2 + t * (c3 + t * (c4 + t * c5)))),
        (c1 + t * (2 * c2 + t * (3 * c3 + t * (4 * c4 + t * 5 * c5)))) / horizon,
        (2 * c2 + t * (6 * c3 + t * (12 * c4 + t * 20 * c5))) / (horizon * horizon),
    };
}

double accumulated_step(double step, double carry, double lower, double upper) {
    return std::clamp(std::clamp(step, lower, upper) + carry, lower, upper);
}
} // namespace

std::pair<int, int> Controller::minimum_jerk_correction(std::array<double, 2> goal, double elapsed, double horizon,
                                                       const std::array<int, 2>& lower,
                                                       const std::array<int, 2>& upper) {
    auto clear_motion = [&] {
        jerk_velocity_ = jerk_acceleration_ = {};
        residual_x_ = residual_y_ = 0;
    };
    constexpr double max_interval = .1;
    if (elapsed <= 0 || (goal[0] == 0 && goal[1] == 0)) {
        clear_motion();
        return {};
    }
    if (elapsed > max_interval)
        clear_motion();
    const double dt = std::min(elapsed, max_interval);
    const double phase = std::min(dt / horizon, 1.);
    auto plan = [&] {
        return std::array{
            plan_minimum_jerk_axis(goal[0], jerk_velocity_[0], jerk_acceleration_[0], horizon, phase),
            plan_minimum_jerk_axis(goal[1], jerk_velocity_[1], jerk_acceleration_[1], horizon, phase),
        };
    };
    auto next = plan();
    if (next[0].displacement * goal[0] + next[1].displacement * goal[1] < 0) {
        clear_motion();
        next = plan();
    }

    const std::array carry{residual_x_, residual_y_};
    std::array<double, 2> step{};
    for (size_t axis = 0; axis < step.size(); ++axis)
        step[axis] = accumulated_step(next[axis].displacement, carry[axis], lower[axis], upper[axis]);
    const auto bounded = step;
    const double advance = step[0] * goal[0] + step[1] * goal[1];
    // A count on either axis must remain reachable for fractional endpoints.
    const double endpoint = std::max(goal[0] * goal[0] + goal[1] * goal[1], std::abs(goal[0]) + std::abs(goal[1]));
    const bool reached_endpoint = advance > endpoint;
    if (reached_endpoint)
        for (double& component : step)
            component *= endpoint / advance;

    const std::array sent{int(std::trunc(step[0])), int(std::trunc(step[1]))};
    for (size_t axis = 0; axis < step.size(); ++axis) {
        const bool limited = next[axis].displacement < lower[axis] || next[axis].displacement > upper[axis] ||
                             bounded[axis] != next[axis].displacement + carry[axis];
        jerk_velocity_[axis] = reached_endpoint ? 0 : limited ? sent[axis] / dt : next[axis].velocity;
        jerk_acceleration_[axis] = reached_endpoint || limited ? 0 : next[axis].acceleration;
    }
    residual_x_ = step[0] - sent[0];
    residual_y_ = step[1] - sent[1];
    return {sent[0], sent[1]};
}

bool Controller::Track::recent(int64_t now) const {
    return box && now >= seen_at && now - seen_at < TrackingSettings::target_reacquire_ms * 1'000'000ll;
}

Detection Controller::Track::project(int64_t stamp) const {
    auto expected = *box;
    const auto ahead = std::clamp<double>(double(stamp) - double(captured_at), 0,
                                          TrackingSettings::target_reacquire_ms * 1e6) / 1e9;
    expected.x += float(vx * ahead);
    expected.y += float(vy * ahead);
    return expected;
}

void Controller::Track::observe(const Detection& detection, int64_t stamp, int64_t now, bool continued) {
    const double dt = (double(stamp) - double(captured_at)) / 1e9;
    if (continued && box && dt > 0 && dt <= .1) {
        vx = float(std::clamp((detection.x + detection.w * .5 - box->x - box->w * .5) / dt, -5000., 5000.));
        vy = float(std::clamp((detection.y + detection.h * .5 - box->y - box->h * .5) / dt, -5000., 5000.));
    } else {
        vx = vy = 0;
    }
    box = detection;
    captured_at = stamp;
    seen_at = now;
    missed = false;
}

void Controller::reset_motion() {
    timed_.reset();
    residual_x_ = residual_y_ = smooth_x_ = smooth_y_ = 0;
    jerk_velocity_ = jerk_acceleration_ = {};
    last_ = 0;
    predictor_.reset();
    acquired_ = jitter_at_ = noise_at_ = 0;
    jitter_x_ = jitter_y_ = noise_from_ = noise_to_ = 0;
}

void Controller::reset() {
    target_ = {};
    base_ = {};
    reset_motion();
}

Correction Controller::update(const std::vector<Detection>& ds, int width, int height, const Settings& s,
                              const Telemetry& limits, int64_t now, MotionEstimate motion, int64_t capture_ns,
                              const ColorMask* colors, bool target_only, PredictionTiming timing, Offset offset,
                              bool radius_latched) {
    const float rx = (s.reference_x < 0 ? width * .5f : s.reference_x) + offset.x,
                ry = (s.reference_y < 0 ? height * .5f : s.reference_y) + offset.y;
    auto point = [&](const Detection& d) {
        return std::pair{d.x + d.w * s.aim_x + s.offset_x, d.y + d.h * s.aim_y + s.offset_y};
    };
    const bool second = s.tracking.fov_click ? radius_latched
                                             : (limits.physical & (1u << (s.tracking.fov_button - 1)));
    const float radius = s.tracking.dynamic_fov && second ? s.tracking.held_radius : s.fov_radius;
    const bool keep_target = s.persistence && !target_only && s.color.mode != 1;
    const auto stamp = capture_ns ? capture_ns : now;
    const auto center_distance = [](const Detection& a, const Detection& b) {
        return std::hypot(a.x + a.w * .5f - b.x - b.w * .5f, a.y + a.h * .5f - b.y - b.h * .5f);
    };
    auto matches = [&](const Detection& a, const Detection& b) {
        if (a.cls != b.cls)
            return false;
        return iou(a, b) >= s.persistence_iou ||
               (s.tracking.sticky_distance > 0 && center_distance(a, b) <= s.tracking.sticky_distance);
    };
    auto eligible = [&](const Detection& d) {
        auto [x, y] = point(d);
        float dx = x - rx, dy = y - ry;
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(d.w) && std::isfinite(d.h) &&
               d.w > 0 && d.h > 0 && d.score >= s.confidence && d.score <= 1 &&
               dx * dx + dy * dy <= radius * radius;
    };
    auto normal = [&](const Detection& d) {
        return eligible(d) && (s.classes.empty() ||
                              std::find(s.classes.begin(), s.classes.end(), d.cls) != s.classes.end());
    };
    auto priority = [&](const Detection& d) {
        auto [x, y] = point(d);
        return s.highest_confidence ? d.score : -((x - rx) * (x - rx) + (y - ry) * (y - ry));
    };
    struct Choice {
        const Detection* detection = nullptr;
        bool continued = false;
    };
    auto can_reacquire = [&](const Track& track, auto accepts) {
        return keep_target && track.recent(now) && accepts(*track.box);
    };
    auto select = [&](auto accepts, const Track* track, auto value) -> Choice {
        const Detection* chosen = nullptr;
        // A slow but uninterrupted stream can still match its last observation.
        if (keep_target && track && track->box && now >= track->seen_at &&
            (!track->missed || track->recent(now)) && accepts(*track->box)) {
            const auto expected = track->project(stamp);
            float distance = std::numeric_limits<float>::infinity();
            for (const auto& d : ds)
                if (accepts(d) && matches(d, expected)) {
                    const auto offset = center_distance(d, expected);
                    if (offset < distance) {
                        chosen = &d;
                        distance = offset;
                    }
                }
            if (chosen)
                return {chosen, true};
        }
        float rank = -1e30f;
        for (const auto& d : ds)
            if (accepts(d)) {
                const float score = value(d);
                if (score > rank) {
                    rank = score;
                    chosen = &d;
                }
            }
        return {chosen};
    };
    const auto wait_for_target = [this] {
        // A missing detection may preserve identity, but only fresh matches can produce motion.
        target_.missed = true;
        base_.missed = true;
        reset_motion();
        Correction waiting;
        waiting.reacquiring = true;
        return waiting;
    };
    const auto& preference = s.class_preference;
    const bool prefer = preference.class_id >= 0;
    const bool nearby = s.color.mode != 1 && prefer && preference.mode == 1;
    Choice target, base;
    Detection color_target;
    std::optional<ColorAim> color_aim;
    const bool have_colors = colors && colors->width == width && colors->height == height;
    if (s.color.mode == 1) {
        if (have_colors)
            color_aim = colors->highest({0, 0, float(width), float(height), 1, 0}, rx, ry, radius, s.color);
        if (color_aim) {
            color_target = {color_aim->x - .5f, color_aim->y - .5f, 1, 1, 1, 0};
            target = {&color_target};
        }
    } else if (nearby) {
        const auto accepts_base = [&](const Detection& d) { return d.cls != preference.class_id && normal(d); };
        base = select(accepts_base, &base_, priority);
        if (!base.continued && can_reacquire(base_, accepts_base))
            return wait_for_target();
        if (const auto* anchor = base.detection) {
            auto associated = [&](const Detection& d) {
                if (d.cls != preference.class_id || !eligible(d))
                    return false;
                const float x = d.x + d.w * .5f, y = d.y + d.h * .5f;
                const float dx = x - std::clamp(x, anchor->x, anchor->x + anchor->w);
                const float dy = y - std::clamp(y, anchor->y, anchor->y + anchor->h);
                return dx * dx + dy * dy <= preference.max_distance * preference.max_distance;
            };
            // Rank nearby parts relative to this target, not the crosshair or another player.
            auto distance = [&](const Detection& d) {
                auto [x, y] = point(*anchor);
                return -std::hypot(d.x + d.w * .5f - x, d.y + d.h * .5f - y);
            };
            target = select(associated, base.continued ? &target_ : nullptr, distance);
            if (!target.detection)
                target = base;
        }
    } else {
        const auto preferred = [&](const Detection& d) { return d.cls == preference.class_id && eligible(d); };
        if (prefer) {
            target = select(preferred, &target_, priority);
            if (target.detection && !target.continued && can_reacquire(target_, preferred))
                return wait_for_target();
        }
        if (!target.detection) {
            target = select(normal, &target_, priority);
            // An available preferred class still wins, and the normal choice is the immediate fallback.
            const bool switching_to_fallback = prefer && target.detection && target_.box && preferred(*target_.box);
            if (!target.continued && !switching_to_fallback &&
                (can_reacquire(target_, normal) || (prefer && !target.detection && can_reacquire(target_, preferred))))
                return wait_for_target();
        }
    }
    const auto* best = target.detection;
    if (!best) {
        reset();
        return {};
    }
    if (s.color.mode == 2 && have_colors)
        color_aim = colors->highest(*best, rx, ry, radius, s.color);
    auto [x, y] = point(*best);
    if (color_aim) {
        x = color_aim->x;
        y = color_aim->y;
    }
    if (target_only)
        return {0, 0, *best, x, y};
    const double elapsed = last_ ? double(now - last_) / 1e9 : 0;
    const bool same_base = !nearby || (keep_target ? base.continued
                                      : base_.box && base.detection && matches(*base_.box, *base.detection));
    const bool same = same_base && target_.box &&
                      (keep_target ? target.continued && target_.box->cls == best->cls : matches(*target_.box, *best));
    if (!same)
        reset_motion();
    if (base.detection)
        base_.observe(*base.detection, stamp, now, keep_target && base.continued);
    else
        base_ = {};
    target_.observe(*best, stamp, now, keep_target && same);
    if (!acquired_)
        acquired_ = now;
    if (s.tracking.prediction) {
        auto predicted = predictor_.update(x, y, stamp, s.tracking, timing);
        x = std::clamp(predicted.first, 0.f, float(width));
        y = std::clamp(predicted.second, 0.f, float(height));
        double distance = std::hypot(x - rx, y - ry);
        if (distance > radius) {
            x = float(rx + (x - rx) * radius / distance);
            y = float(ry + (y - ry) * radius / distance);
        }
    }
    double ex = x - rx, ey = y - ry;
    const auto& h = s.humanization;
    if (h.uses_timed()) {
        const auto step = timed_.step(ex, ey, last_ ? elapsed*1000 : 0, h.timed_strength, s.deadzone,
                                      s.gain_x, s.gain_y, std::max(-s.max_step, limits.xmin),
                                      std::min(s.max_step, limits.xmax), std::max(-s.max_step, limits.ymin),
                                      std::min(s.max_step, limits.ymax));
        last_ = now;
        return {step.x, step.y, *best, x, y, h.timed_strength * .01};
    }
    timed_.reset();
    if (h.uses_guidance()) {
        const double distance = std::hypot(ex, ey);
        const double radius = std::clamp(.25 * std::min(best->w, best->h), 3., 18.);
        const double t = std::clamp((distance - radius) / radius, 0., 1.);
        const double hold = 1 - t * t * (3 - 2 * t);
        const double strength = (h.approach_strength * (1 - hold) + h.hold_strength * hold) / 100;
        const double cx = ex * s.gain_x, cy = ey * s.gain_y;
        const double counts = std::hypot(cx, cy);
        Correction correction{0, 0, *best, x, y, strength};
        last_ = now;
        if (!h.approach_strength && !h.hold_strength)
            return correction;
        mouse_guidance::Advice advice;
        advice.approach = uint8_t(h.approach_strength);
        advice.hold = uint8_t(std::round(h.hold_strength * hold));
        advice.cone_sin = uint16_t(std::clamp(std::round(mouse_guidance::cone_scale * radius /
                                                          std::max(radius, distance)),
                                               1., double(mouse_guidance::cone_scale)));
        if (counts > 0) {
            advice.x = int(std::round(mouse_guidance::direction_scale * cx / counts));
            advice.y = int(std::round(mouse_guidance::direction_scale * cy / counts));
        }
        // Meter a small targetward step from each fresh observation, even with a still hand.
        if (distance > s.deadzone && counts > 0 && strength > 0) {
            const double step = std::min(100., 60 * counts) * strength * std::clamp(elapsed, 0., .03);
            const int cap = std::min(s.max_step, mouse_guidance::max_idle_step);
            auto take_step = [&](double error, double& residual, int low, int high) {
                const int reachable = int(std::min(double(cap), std::ceil(std::abs(error))));
                const double amount = accumulated_step(step * error / counts, residual,
                                                       std::max(error < 0 ? -reachable : 0, low),
                                                       std::min(error > 0 ? reachable : 0, high));
                const int whole = int(amount);
                residual = amount - whole;
                return whole;
            };
            advice.idle_x = take_step(cx, residual_x_, limits.xmin, limits.xmax);
            advice.idle_y = take_step(cy, residual_y_, limits.ymin, limits.ymax);
        } else {
            residual_x_ = residual_y_ = 0;
        }
        correction.guidance = advice;
        return correction;
    }
    if (std::hypot(ex, ey) <= s.deadzone) {
        ex = ey = 0;
        residual_x_ = residual_y_ = smooth_x_ = smooth_y_ = 0;
    }
    double vx = ex * s.gain_x, vy = ey * s.gain_y;
    const bool minimum_jerk = h.uses_minimum_jerk();
    double distance = std::hypot(ex, ey);
    if (h.enabled && !minimum_jerk && !h.uses_abcurves() && distance > s.deadzone) {
        double progress = std::clamp(double(now - acquired_) / (h.duration_ms * 1e6), 0., 1.);
        double length = std::hypot(vx, vy);
        double px = length ? -vy / length : 0, py = length ? vx / length : 0;
        if (h.path == 1) {
            // A cubic Bezier with equal perpendicular control offsets; bend fades at both ends.
            double bend = 3 * (1 - progress) * progress * h.curve * length;
            vx += px * bend;
            vy += py * bend;
        } else if (h.path == 2) {
            double ease = std::pow(progress, h.exponent);
            vx *= ease;
            vy *= ease;
        } else if (h.path == 3) {
            double adaptive = std::clamp(distance / h.adaptive_distance, .1, 1.);
            vx *= adaptive;
            vy *= adaptive;
        } else if (h.path == 4) {
            if (!noise_at_ || now - noise_at_ >= h.noise_period_ms * 1e6) {
                noise_from_ = noise_to_;
                noise_to_ = std::uniform_real_distribution<double>(-1, 1)(random_);
                noise_at_ = now;
            }
            double t = std::clamp(double(now - noise_at_) / (h.noise_period_ms * 1e6), 0., 1.);
            double fade = t * t * (3 - 2 * t);
            double amount =
                (noise_from_ + fade * (noise_to_ - noise_from_)) * h.noise * std::min(1., distance / 20);
            vx += px * amount;
            vy += py * amount;
        }
        if (h.jitter > 0 && length > 0) {
            if (!jitter_at_ || now - jitter_at_ >= h.jitter_interval_ms * 1e6) {
                jitter_x_ = std::uniform_real_distribution<double>(-1, 1)(random_);
                jitter_y_ = std::uniform_real_distribution<double>(-1, 1)(random_);
                jitter_at_ = now;
            }
            double amount = h.jitter * std::min(1., distance / 20);
            vx += jitter_x_ * amount;
            vy += jitter_y_ * amount;
        }
    }
    if (!minimum_jerk && (s.smoothing_ms > 0 || h.ema_enabled)) {
        double dt = last_ ? std::clamp(double(now - last_) / 1e6, 0.0, 100.0) : 1000.0 / 120;
        double a = h.ema_enabled ? h.ema_alpha : -std::expm1(-dt / s.smoothing_ms);
        smooth_x_ += a * (vx - smooth_x_);
        smooth_y_ += a * (vy - smooth_y_);
        vx = smooth_x_;
        vy = smooth_y_;
    }
    double strength = h.uses_abcurves_trajectory() ? 1 : direction_multiplier(ex, ey, motion, s.direction);
    vx *= strength;
    vy *= strength;
    if (strength == 0) {
        residual_x_ = residual_y_ = smooth_x_ = smooth_y_ = 0;
    }
    last_ = now;
    if (h.uses_abcurves()) {
        Correction correction{0, 0, *best, x, y, strength};
        const double aim_dx = x - rx, aim_dy = y - ry;
        if (!h.uses_abcurves_trajectory() && h.abcurves_inner_px > 0 &&
            std::hypot(aim_dx, aim_dy) <= h.abcurves_inner_px) {
            correction.curve_target = CurveTarget{aim_dx * s.gain_x, aim_dy * s.gain_y, !same, true};
            correction.strength = 1;
        } else if (vx != 0 || vy != 0) {
            correction.curve_target = CurveTarget{vx, vy, !same};
        }
        return correction;
    }
    const int minx = std::max(-s.max_step, limits.xmin), maxx = std::min(s.max_step, limits.xmax),
              miny = std::max(-s.max_step, limits.ymin), maxy = std::min(s.max_step, limits.ymax);
    if (minimum_jerk) {
        const auto [dx, dy] = minimum_jerk_correction({vx, vy}, elapsed, h.minimum_jerk_ms / 1000.,
                                                      {minx, miny}, {maxx, maxy});
        return {dx, dy, *best, x, y, strength};
    }
    double ax = accumulated_step(vx, residual_x_, minx, maxx), ay = accumulated_step(vy, residual_y_, miny, maxy);
    int dx = int(std::trunc(ax)), dy = int(std::trunc(ay));
    residual_x_ = ax - dx;
    residual_y_ = ay - dy;
    return {dx, dy, *best, x, y, strength};
}
} // namespace receiver
