#include "receiver/control.hpp"
#include "receiver/local_mouse.hpp"
#include <iostream>
#include <cmath>
#include <filesystem>
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x))                                                                                            \
            throw std::runtime_error(#x);                                                                    \
    } while (0)
using namespace receiver;

void check_target_continuity() {
    Settings settings;
    settings.persistence = true;
    settings.highest_confidence = true;
    Telemetry limits;
    limits.xmin = limits.ymin = -127;
    limits.xmax = limits.ymax = 127;
    Controller controller(42);

    const auto box = [](float x, float score = .8f) {
        return Detection{x, 150, 20, 20, score, 0};
    };
    const auto frame = [&](const std::vector<Detection>& boxes, int capture_ms, int ready_ms) {
        return controller.update(boxes, 320, 320, settings, limits, 1'000'000'000 + ready_ms * 1'000'000ll,
                                 {}, 6'000'000'000 + capture_ms * 1'000'000ll);
    };
    const auto picked = [](const Correction& correction, float x) {
        return correction.target && correction.target->x == x && !correction.reacquiring;
    };

    CHECK(picked(frame({box(120)}, 0, 2), 120));
    CHECK(picked(frame({box(130), box(149, .99f)}, 10, 16), 130));
    // At the crossing, the competing box is closer to the previous observation.
    CHECK(picked(frame({box(132, .99f), box(140)}, 20, 39), 140));
    CHECK(picked(frame({box(150), box(122, .99f)}, 30, 44), 150));

    const auto missed = frame({box(112, .99f)}, 40, 50);
    CHECK(missed.reacquiring && !missed.target && !missed.curve_target && missed.dx == 0 && missed.dy == 0);
    const auto empty = frame({}, 50, 60);
    CHECK(empty.reacquiring && !empty.target && empty.dx == 0 && empty.dy == 0);
    CHECK(picked(frame({box(98, .99f), box(180)}, 60, 70), 180));

    CHECK(frame({box(90, .99f)}, 70, 80).reacquiring);
    // The grace window ends at 80 ms since the last fresh match.
    CHECK(picked(frame({box(90, .99f)}, 140, 150), 90));

    controller.reset();
    CHECK(picked(frame({box(106)}, 0, 0), 106));
    CHECK(picked(frame({box(160, .99f), box(108)}, 120, 121), 108));
    CHECK(frame({}, 130, 131).reacquiring);
    controller.reset(); // Activation and stale-frame gates clear the old lock immediately.
    CHECK(picked(frame({box(160, .99f)}, 140, 141), 160));

    controller.reset();
    settings.persistence = false;
    CHECK(picked(frame({box(120)}, 0, 0), 120));
    CHECK(picked(frame({box(130), box(149, .99f)}, 10, 10), 149));
    CHECK(!frame({}, 20, 20).reacquiring);

    controller.reset();
    settings.persistence = true;
    settings.tracking.dynamic_fov = true;
    settings.tracking.held_radius = 20;
    CHECK(picked(frame({box(110)}, 0, 0), 110));
    limits.physical = 1;
    CHECK(picked(frame({box(151, .99f)}, 10, 10), 151)); // A tighter search area can exclude the previous target.

    limits.physical = 0;
    const auto tap = controller.update({box(151), box(140, .99f)}, 320, 320, settings, limits, 1'020'000'000,
                                       {}, 0, nullptr, true);
    CHECK(picked(tap, 140) && tap.dx == 0 && tap.dy == 0);
}

int main() {
    try {
        check_target_continuity();
        LocalMouseState local;
        local.pointer(100, 100, false, 1);
        local.pointer(104, 98, false, 2);
        CHECK(local.total_x == 4 && local.total_y == uint32_t(-2));
        local.pointer(150, 120, true, 3);
        CHECK(local.total_x == 4 && local.total_y == uint32_t(-2));
        local.pointer(151, 121, false, 4);
        CHECK(local.total_x == 5 && local.total_y == uint32_t(-1));
        local.button(2, true, true);
        CHECK(local.buttons == 0);
        local.button(2, true, false);
        local.button(2, false, true);
        CHECK(local.buttons == 2);
        local.button(2, false, false);
        CHECK(local.buttons == 0);
        TrackingSettings tracking;
        tracking.prediction = true;
        tracking.max_lead = 25;
        for (int method = 0; method < 3; ++method) {
            tracking.prediction_method = method;
            TargetPredictor predictor;
            auto first = predictor.update(100, 100, 1'000'000, tracking);
            CHECK(first.first == 100);
            std::pair<float, float> predicted;
            for (int i = 1; i <= 20; ++i) {
                float position = 100 + float(i);
                predicted = predictor.update(position, 100, 1'000'000 + i * 10'000'000ll, tracking);
                CHECK(predicted.first >= position && predicted.first - position <= 25.001f);
                CHECK(std::abs(predicted.second - 100) < .001f);
            }
            CHECK(predicted.first > 121);
            auto restarted = predictor.update(500, 50, 2'000'000'000, tracking);
            CHECK(restarted.first == 500);
            predictor.reset();
            CHECK(predictor.update(50, 50, 3'000'000'000, tracking).first == 50);
        }
        Settings s;
        Telemetry limits;
        limits.xmin = limits.ymin = -127;
        limits.xmax = limits.ymax = 127;
        Controller controller(42);
        std::vector<Detection> objects{{210, 150, 20, 20, .9f, 0}};
        s.tracking.dynamic_fov = true;
        s.tracking.held_radius = 20;
        CHECK(controller.update(objects, 320, 320, s, limits, 1'000'000).target.has_value());
        limits.physical = 1;
        CHECK(!controller.update(objects, 320, 320, s, limits, 11'000'000).target);
        limits.physical = 0;
        s.tracking.dynamic_fov = false;
        s.persistence = true;
        s.tracking.sticky_distance = 30;
        controller.reset();
        controller.update({{180, 150, 10, 10, .9f, 0}}, 320, 320, s, limits, 1'000'000);
        auto kept = controller.update({{200, 150, 10, 10, .9f, 0}, {160, 150, 10, 10, .9f, 1}}, 320, 320, s,
                                      limits, 11'000'000);
        CHECK(kept.target && kept.target->cls == 0 && kept.target->x == 200);
        s.humanization.ema_enabled = true;
        s.humanization.ema_alpha = .5f;
        s.smoothing_ms = 0;
        controller.reset();
        auto ema = controller.update(objects, 320, 320, s, limits, 1'000'000);
        CHECK(ema.dx == 6);
        s.tracking.prediction = true;
        s.secondary_button = 3;
        s.mouse_backend = 1;
        auto file = std::filesystem::temp_directory_path() / "receiver-tracking-test.json";
        save_settings(s, file.string());
        auto loaded = load_settings(file.string());
        std::filesystem::remove(file);
        CHECK(loaded.mouse_backend == 1 && loaded.secondary_button == 3 && loaded.tracking.prediction &&
              loaded.humanization.ema_enabled);
        s.mouse_backend = 5;
        bool bad = false;
        try {
            validate(s);
        } catch (...) {
            bad = true;
        }
        CHECK(bad);
        std::cout << "Target continuity, prediction, EMA, dynamic FOV, sticky distance, local input filtering and "
                     "profiles passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
