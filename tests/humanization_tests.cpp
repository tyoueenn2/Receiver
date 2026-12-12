#include "receiver/control.hpp"
#include "../src/abcurves_assist.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <limits>
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x))                                                                                            \
            throw std::runtime_error(#x);                                                                    \
    } while (0)
using namespace receiver;
bool close(double a, double b) {
    return std::abs(a - b) < 1e-5;
}

void check_minimum_jerk() {
    Settings settings;
    settings.humanization.enabled = true;
    settings.humanization.path = HumanizationSettings::minimum_jerk_path;
    settings.gain_x = settings.gain_y = 1;
    settings.tracking.sticky_distance = 140;
    Telemetry limits;
    limits.xmin = limits.ymin = -127;
    limits.xmax = limits.ymax = 127;
    const auto target = [](int x, int y = 0, int cls = 0) {
        return std::vector<Detection>{{float(150 + x), float(150 + y), 20, 20, .9f, cls}};
    };
    constexpr int64_t start = 1'000'000'000;
    for (const int hz : {30, 60, 120}) {
        Controller controller;
        CHECK(controller.update(target(60), 320, 320, settings, limits, start).dx == 0);
        int position = 0;
        for (int i = 1; i <= hz / 5; ++i) {
            auto step = controller.update(target(60 - position), 320, 320, settings, limits,
                                          start + i * (1'000'000'000ll / hz));
            CHECK(step.dx >= 0 && step.dx <= settings.max_step && step.dy == 0);
            position += step.dx;
            CHECK(position <= 60);
        }
        CHECK(position >= 59);
    }

    Controller controller;
    const auto update = [&](int x, int y, int64_t ms, int cls = 0) {
        return controller.update(target(x, y, cls), 320, 320, settings, limits, start + ms * 1'000'000);
    };
    update(60, 0, 0);
    CHECK(update(60, 0, 20).dx > 0);
    CHECK(update(50, 0, 40).dx > 0);
    auto reverse = update(-35, 0, 60);
    CHECK(reverse.dx == 0 && reverse.dy == 0);
    CHECK(update(-35, 0, 80).dx < 0);
    auto switched = update(35, 0, 100, 1);
    CHECK(switched.dx == 0 && switched.dy == 0);
    CHECK(update(0, 0, 120, 1).dx == 0);
    CHECK(!controller.update({}, 320, 320, settings, limits, start + 140'000'000).target);
    CHECK(update(60, 0, 160).dx == 0);

    settings.max_step = 5;
    limits.xmax = 2;
    limits.ymin = -3;
    for (int i = 1; i <= 10; ++i) {
        const auto step = update(65, -60, 160 + 20 * i);
        CHECK(step.dx >= 0 && step.dx <= 2 && step.dy <= 0 && step.dy >= -3);
    }
    const auto gap = update(-65, 60, 900);
    CHECK(gap.dx <= 0 && gap.dy >= 0);

    // The quantizer still accumulates a correction whose gain-scaled goal is below one count.
    settings.gain_x = settings.gain_y = .2f;
    controller.reset();
    int moved = 0;
    for (int i = 0; i <= 20; ++i)
        moved += update(2, 0, 20 * i).dx;
    CHECK(moved > 0);
}

void check_guidance() {
    Settings settings;
    auto& h = settings.humanization;
    h.enabled = true;
    h.path = HumanizationSettings::guidance_path;
    settings.direction.enabled = true;
    settings.direction.slow_strength = 0;
    Telemetry limits;
    limits.xmin = limits.ymin = -127;
    limits.xmax = limits.ymax = 127;
    Controller controller;
    const auto collect = [&](int error) {
        int movement = 0;
        controller.reset();
        for (int i = 0; i <= 75; ++i) {
            const std::vector<Detection> detections{{float(150 + error), 150, 20, 20, .9f, 0}};
            const auto c = controller.update(detections, 320, 320, settings, limits,
                                             1'000'000'000ll + 13'333'333ll * i);
            CHECK(c.guidance && !c.dx && !c.dy);
            CHECK(c.guidance->approach == h.approach_strength);
            CHECK(c.guidance->hold == (error > 10 ? 0 : h.hold_strength));
            CHECK(c.guidance->idle_x >= 0 && c.guidance->idle_x <= mouse_guidance::max_idle_step);
            CHECK(!c.guidance->idle_y);
            movement += c.guidance->idle_x;
        }
        return movement;
    };
    const int far = collect(40);
    const int near = collect(3);
    CHECK(far > 0 && near > 0 && collect(0) == 0);
    h.approach_strength = 20;
    CHECK(collect(40) > far && collect(3) == near);
    h.approach_strength = 0;
    CHECK(collect(40) == 0 && collect(3) == near);
    h.hold_strength = 40;
    CHECK(collect(3) > near);
    h.hold_strength = 0;
    const auto off = controller.update({{190, 150, 20, 20, .9f, 0}}, 320, 320, settings, limits, 2'050'000'000);
    CHECK(off.target && !off.guidance && !off.dx && !off.dy);
}

int main() {
    try {
        check_minimum_jerk();
        check_guidance();
        mouse_history::Trace hand{};
        CHECK(!abcurves_aligned(hand, 100, 0, 5));
        std::fill(hand.end() - 4, hand.end(), std::array<int, 2>{100, 0});
        CHECK(abcurves_aligned(hand, 100, 8, 5));
        CHECK(!abcurves_aligned(hand, 100, 9, 5));
        CHECK(!abcurves_aligned(hand, -100, 0, 5));
        CHECK(abcurves_wire_direction(3, 4) == (std::array<int, 2>{6000, 8000}));
        hand.back() = {-100, 0};
        CHECK(!abcurves_aligned(hand, 100, 0, 5));
        hand[hand.size() - 2] = hand.back() = {};
        CHECK(!abcurves_aligned(hand, 100, 0, 5));
        DirectionSettings d;
        CHECK(direction_multiplier(30, 0, {}, d) == 1);
        d.enabled = true;
        CHECK(direction_multiplier(30, 0, {}, d) == 0);
        CHECK(close(direction_multiplier(30, 0, {true, 100, 0}, d), .5));
        CHECK(close(direction_multiplier(30, 0, {true, -100, 0}, d), 1.5));
        CHECK(close(direction_multiplier(-30, 0, {true, -100, 0}, d), .5));
        CHECK(close(direction_multiplier(30, 0, {true, 0, 100}, d), 1));
        CHECK(close(direction_multiplier(30, 0, {true, 0, 0}, d), 1));
        CHECK(close(direction_multiplier(30, 0, {true, 20, 0}, d), .75));
        d.slow_strength = 1.5f;
        CHECK(close(direction_multiplier(30, 0, {true, 0, 0}, d), 1.5));
        d.mode = 1;
        CHECK(close(direction_multiplier(30, 0, {true, 100, 0}, d), 1.5));
        CHECK(close(direction_multiplier(30, 0, {true, -100, 0}, d), .5));
        d.mode = 2;
        d.strength = 1;
        CHECK(close(direction_multiplier(30, 0, {true, 100, 0}, d), .5));
        CHECK(close(direction_multiplier(-30, 0, {true, -100, 0}, d), 1.5));
        CHECK(close(direction_multiplier(-30, 0, {true, 100, 0}, d), 1));
        CHECK(direction_multiplier(30, 0, {true, std::numeric_limits<double>::quiet_NaN(), 0}, d) == 0);
        MotionTracker tracker;
        Telemetry t;
        t.ready = t.has_motion = true;
        t.server = 1;
        t.motion_generation = 1;
        t.sample_ns = 1'000'000'000;
        t.total_x = 0xfffffffe;
        tracker.observe(t, 1'000'000'000, 5);
        CHECK(!tracker.estimate(1'000'000'000).available);
        t.sample_ns += 10'000'000;
        t.total_x = 8;
        tracker.observe(t, 1'010'000'000, 5);
        CHECK(tracker.estimate(1'010'000'000).available && tracker.estimate(1'010'000'000).x > 800);
        t.sample_ns += 10'000'000;
        t.motion_age_us = 10000;
        tracker.observe(t, 1'020'000'000, 5);
        CHECK(tracker.estimate(1'020'000'000).x == 0);
        CHECK(!tracker.estimate(1'071'000'000).available);
        ++t.motion_generation;
        t.sample_ns += 10'000'000;
        tracker.observe(t, 1'030'000'000, 5);
        CHECK(!tracker.estimate(1'030'000'000).available);
        t.has_motion = false;
        tracker.observe(t, 1'040'000'000, 5);
        CHECK(!tracker.estimate(1'040'000'000).available);
        auto request = subscribe(1, 2, true);
        CHECK(request[3] == '2');
        std::array<uint8_t, 88> packet{};
        std::memcpy(packet.data(), "UPT2", 4);
        packet[4] = 1;
        put64(packet.data() + 8, 1);
        put64(packet.data() + 16, 2);
        put64(packet.data() + 24, 3);
        put32(packet.data() + 36, uint32_t(-127));
        put32(packet.data() + 40, 127);
        put32(packet.data() + 44, uint32_t(-127));
        put32(packet.data() + 48, 127);
        put64(packet.data() + 56, 7);
        put64(packet.data() + 64, 123);
        put32(packet.data() + 72, 0xffffffff);
        auto parsed = parse_telemetry(packet);
        CHECK(parsed && parsed->has_motion && parsed->total_x == 0xffffffff);
        packet[84] = 1;
        CHECK(!parse_telemetry(packet));
        packet[84] = 0;
        std::array<uint8_t, 80> public_v2{};
        std::copy_n(packet.begin(), 72, public_v2.begin());
        put16(public_v2.data() + 72, uint16_t(-12));
        put16(public_v2.data() + 74, 34);
        put32(public_v2.data() + 76, 500);
        parsed = parse_telemetry(public_v2);
        CHECK(parsed && parsed->kind == Telemetry::Kind::upt2_public && !parsed->has_motion);
        CHECK(parsed->last_physical_dx == -12 && parsed->last_physical_dy == 34);
        std::array<uint8_t, 128> packet3{};
        std::memcpy(packet3.data(), "UPT3", 4);
        packet3[4] = 1;
        packet3[5] = 0xa4; // physical only
        packet3[6] = 0x02; // applied persistent only
        packet3[7] = 0x08; // scheduled only
        put64(packet3.data() + 8, 1);
        put64(packet3.data() + 16, 2);
        put64(packet3.data() + 24, 3);
        put32(packet3.data() + 32, 4);
        put32(packet3.data() + 36, uint32_t(-127));
        put32(packet3.data() + 40, 127);
        put32(packet3.data() + 44, uint32_t(-127));
        put32(packet3.data() + 48, 127);
        put32(packet3.data() + 52, 1000);
        put64(packet3.data() + 56, 8);
        put64(packet3.data() + 64, 1'000'000);
        put64(packet3.data() + 72, uint64_t(-9));
        put64(packet3.data() + 80, 12);
        put32(packet3.data() + 88, 100);
        put32(packet3.data() + 92, 20);
        put32(packet3.data() + 96, 19);
        put16(packet3.data() + 100, 1);
        put16(packet3.data() + 102, 2);
        put32(packet3.data() + 104, 30);
        put32(packet3.data() + 108, 29);
        put16(packet3.data() + 112, 3);
        put16(packet3.data() + 114, 4);
        put32(packet3.data() + 116, 5);
        put32(packet3.data() + 120, 6);
        parsed = parse_telemetry(packet3);
        CHECK(parsed && parsed->kind == Telemetry::Kind::upt3 && parsed->has_motion &&
              parsed->motion_counters_64);
        CHECK(parsed->physical == 0xa4 && parsed->applied_persistent == 2 && parsed->scheduled == 8);
        CHECK(parsed->total_x == -9 && parsed->total_y == 12 && parsed->endpoint_poll_us == 1000);
        CHECK(parsed->accepted_click_total == 20 && parsed->completed_click_total == 19 &&
              parsed->writer_failures == 6);
        packet3[127] = 1;
        CHECK(!parse_telemetry(packet3));
        packet3[127] = 0;
        put32(packet3.data() + 96, 21);
        CHECK(!parse_telemetry(packet3));
        CHECK(subscribe(1, 2, SubscriptionVersion::v3)[3] == '3');
        Telemetry limits;
        limits.xmin = limits.ymin = -127;
        limits.xmax = limits.ymax = 127;
        std::vector<Detection> targets{{180, 150, 20, 20, .9f, 0}};
        Settings s;
        s.direction.enabled = true;
        s.direction.strength = 1;
        Controller c(123);
        auto r = c.update(targets, 320, 320, s, limits, 1'000'000, {true, 100, 0});
        CHECK(r.dx == 0 && r.dy == 0);
        r = c.update(targets, 320, 320, s, limits, 11'000'000, {true, -100, 0});
        CHECK(r.dx == 12);
        r = c.update(targets, 320, 320, s, limits, 21'000'000, {});
        CHECK(r.dx == 0 && r.dy == 0);
        CHECK(!c.update({}, 320, 320, s, limits, 31'000'000, {true, -100, 0}).target);
        s.direction.enabled = false;
        s.humanization.enabled = true;
        s.humanization.jitter = 20;
        s.max_step = 8;
        for (int path = 0; path <= 4; ++path) {
            s.humanization.path = path;
            c.reset();
            for (int i = 0; i < 200; ++i) {
                r = c.update(targets, 320, 320, s, limits, 1'000'000 + i * 10'000'000ll);
                CHECK(std::abs(r.dx) <= 8 && std::abs(r.dy) <= 8);
            }
            auto centered = targets;
            centered[0].x = 150;
            r = c.update(centered, 320, 320, s, limits, 3'000'000'000);
            CHECK(r.dx == 0 && r.dy == 0);
        }
        s.humanization.jitter = 0;
        s.humanization.path = 2;
        s.max_step = 32;
        c.reset();
        CHECK(c.update(targets, 320, 320, s, limits, 1'000'000).dx == 0);
        CHECK(c.update(targets, 320, 320, s, limits, 201'000'000).dx == 6);
        c.reset();
        CHECK(c.update(targets, 320, 320, s, limits, 301'000'000).dx == 0);
        s.humanization.path = HumanizationSettings::abcurves_path;
        s.humanization.jitter = 20;
        r = c.update(targets, 320, 320, s, limits, 311'000'000);
        CHECK(r.dx == 0 && r.dy == 0 && r.curve_target);
        CHECK(std::abs(r.curve_target->x - 6) < 1e-6 && r.curve_target->y == 0 && !r.curve_target->inner);
        CHECK(!r.curve_target->new_target);
        c.reset();
        r = c.update(targets, 320, 320, s, limits, 321'000'000);
        CHECK(r.curve_target && r.curve_target->new_target);
        auto centered = targets;
        centered[0].x = 150;
        r = c.update(centered, 320, 320, s, limits, 331'000'000);
        CHECK(r.curve_target && r.curve_target->inner && r.curve_target->x == 0 && r.curve_target->y == 0);
        s.humanization.abcurves_inner_px = 0;
        CHECK(!c.update(centered, 320, 320, s, limits, 341'000'000).curve_target);
        s.humanization.abcurves_inner_px = 15;
        auto file = std::filesystem::temp_directory_path() / "receiver-humanization-test.json";
        s.direction = d;
        CHECK(s.humanization.abcurves_range_px == 50 && s.humanization.abcurves_angle_deg == 30);
        s.humanization.abcurves_range_px = 42;
        s.humanization.abcurves_inner_px = 8;
        s.humanization.abcurves_angle_deg = 60;
        save_settings(s, file.string());
        auto loaded = load_settings(file.string());
        CHECK(loaded.direction.mode == 2 && loaded.humanization.uses_abcurves());
        CHECK(loaded.humanization.abcurves_range_px == 42 && loaded.humanization.abcurves_inner_px == 8 &&
              loaded.humanization.abcurves_angle_deg == 60);
        {
            std::ofstream f(file);
            f << "{\"version\":1,\"gain_x\":0.3}";
        }
        loaded = load_settings(file.string());
        CHECK(!loaded.direction.enabled && !loaded.humanization.enabled && loaded.gain_x == .3f);
        CHECK(loaded.humanization.abcurves_range_px == 50 && loaded.humanization.abcurves_inner_px == 15 &&
              loaded.humanization.abcurves_angle_deg == 30);
        {
            std::ofstream f(file);
            f << "{\"version\":1,\"humanization\":{\"abcurves_range_px\":10}}";
        }
        loaded = load_settings(file.string());
        CHECK(loaded.humanization.abcurves_range_px == 10 && loaded.humanization.abcurves_inner_px == 9);
        CHECK(loaded.humanization.minimum_jerk_ms == 140);
        CHECK(loaded.humanization.approach_strength == 10 && loaded.humanization.hold_strength == 20);
        auto minimum_jerk = loaded;
        minimum_jerk.humanization.enabled = true;
        minimum_jerk.humanization.path = HumanizationSettings::minimum_jerk_path;
        minimum_jerk.humanization.minimum_jerk_ms = 180;
        save_settings(minimum_jerk, file.string());
        loaded = load_settings(file.string());
        CHECK(loaded.humanization.uses_minimum_jerk() && loaded.humanization.minimum_jerk_ms == 180);
        loaded.humanization.path = HumanizationSettings::guidance_path;
        loaded.humanization.approach_strength = 17;
        loaded.humanization.hold_strength = 32;
        save_settings(loaded, file.string());
        loaded = load_settings(file.string());
        CHECK(loaded.humanization.uses_guidance() && loaded.humanization.approach_strength == 17 &&
              loaded.humanization.hold_strength == 32);
        CHECK(loaded.humanization.timed_strength == 65);
        loaded.humanization.path = HumanizationSettings::timed_path;
        loaded.humanization.timed_strength = 83;
        save_settings(loaded, file.string());
        loaded = load_settings(file.string());
        CHECK(loaded.humanization.uses_timed() && loaded.humanization.timed_strength == 83);
        loaded.humanization.timed_strength = 101;
        bool bad_strength = false;
        try { validate(loaded); } catch (...) { bad_strength = true; }
        CHECK(bad_strength);
        auto travel = [](int strength) {
            TimedRoute route;
            int x = 0, y = 0;
            for (int i=0; i<10; ++i) {
                auto m = route.step(160-x,-y,8,strength,1,1,1,-32,32,-32,32);
                CHECK(std::abs(m.x)<=32 && std::abs(m.y)<=32);
                x+=m.x; y+=m.y;
            }
            CHECK(route.step(160,0,60,strength,1,1,1,-32,32,-32,32).x==0);
            return x;
        };
        CHECK(travel(0)==0 && travel(20)>0 && travel(20)<travel(65) && travel(65)<travel(100));
        std::filesystem::remove(file);
        s.direction.slow_speed = 0;
        bool invalid = false;
        try {
            validate(s);
        } catch (...) {
            invalid = true;
        }
        CHECK(invalid);
        std::cout << "Humanization, motion telemetry, direction ratios, resets, caps and profile "
                     "compatibility passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
