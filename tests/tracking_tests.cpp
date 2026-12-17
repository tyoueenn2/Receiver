#include "receiver/performance.hpp"
#include "receiver/preferences.hpp"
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

void latency_tests() {
    TrackingSettings t;
    t.prediction_method = 2;
    t.lead_ms = 40;
    // Two axes at +200 and -100 px/s. Only the selected horizon contributes.
    auto predict = [&](PredictionTiming timing = {10, 25}) {
        TargetPredictor tracker;
        tracker.update(50, 50, 1'000'000, t, timing);
        return tracker.update(52, 49, 11'000'000, t, timing);
    };
    CHECK(predict() == std::make_pair(60.f, 45.f));
    t.lead_source = 1;
    CHECK(predict() == std::make_pair(54.f, 48.f));
    t.lead_source = 2;
    CHECK(predict() == std::make_pair(57.f, 46.5f));
    t.latency_offset_ms = 5;
    t.lead_multiplier = 2;
    CHECK(predict() == std::make_pair(64.f, 43.f));
    CHECK(predict({}) == std::make_pair(52.f, 49.f));
    t.latency_offset_ms = -50;
    CHECK(predict() == std::make_pair(52.f, 49.f));
    t.latency_offset_ms = 0;
    t.max_lead = 3;
    const auto limited = predict();
    CHECK(std::abs(std::hypot(limited.first - 52, limited.second - 49) - 3) < .001);

    Settings s;
    s.deadzone = s.smoothing_ms = 0;
    s.gain_x = 1;
    s.tracking.lead_source = 2;
    s.tracking.prediction_method = 2;
    Telemetry limits;
    limits.xmin = limits.ymin = -127;
    limits.xmax = limits.ymax = 127;
    auto movement = [&](bool enabled) {
        s.tracking.prediction = enabled;
        Controller controller(123);
        controller.update({{150,150,20,20,.9f,0}}, 320, 320, s, limits, 26'000'000, {}, 1'000'000);
        return controller.update({{152,150,20,20,.9f,0}}, 320, 320, s, limits, 36'000'000, {},
                                 11'000'000, nullptr, false, {10, 25}).dx;
    };
    CHECK(movement(false) == 2);
    CHECK(movement(true) == 7);
}

void recommendation_tests() {
    using R = Recommendation;
    BenchmarkReport report;
    Settings s;
    report.recommended_size = s.input_size;
    report.recommended_fps = 100;
    std::vector<TimingSample> samples;
    benchmark_setup(report, samples, s);
    CHECK(!report.prediction.frames && !report.recommended_age_ms);
    for (int i = 1; i <= 128; ++i)
        samples.push_back({i * 10'000'000ll, {10, 14. + i % 3}, 17});
    benchmark_setup(report, samples, s);
    CHECK(report.prediction.frames == 128 && report.prediction.median_ms == 15);
    CHECK(report.prediction.p95_ms == 16 && report.recommended_age_ms == 27);
    CHECK(report.prediction.enabled && report.prediction.predicted_px < report.prediction.baseline_px);
    const auto initial_fps = s.inference_fps;
    apply_recommendation(s, report, R::frame_age);
    CHECK(s.max_age_ms == 27 && s.inference_fps == initial_fps && !s.tracking.prediction);
    s.max_age_ms = 20;
    apply_recommendation(s, report, R::fps);
    CHECK(s.inference_fps == 100 && !s.tracking.prediction && s.auto_size);
    apply_recommendation(s, report, R::prediction);
    CHECK(s.tracking.prediction && s.tracking.lead_source == report.prediction.source && s.tracking.prediction_method == 0);
    report.prediction.method = 1;
    report.prediction.multiplier = .75f;
    report.prediction.smoothing_ms = 15;
    apply_recommendation(s, report, R::method);
    CHECK(s.tracking.prediction_method == 1 && s.tracking.lead_multiplier == 1);
    apply_recommendation(s, report, R::multiplier);
    CHECK(s.tracking.lead_multiplier == .75f && s.tracking.velocity_smoothing_ms == 40);
    apply_recommendation(s, report, R::smoothing);
    CHECK(s.tracking.velocity_smoothing_ms == 15);
    apply_recommendation(s, report, R::resolution);
    CHECK(!s.auto_size && s.input_size == report.recommended_size);
    Settings combined;
    combined.max_age_ms = 20;
    apply_recommendation(combined, report, R::all);
    CHECK(settings_json(s) == settings_json(combined));
    CHECK(combined.max_age_ms == 20);
    s.tracking.max_lead = 0;
    report.recommended_size = 512;
    benchmark_setup(report, samples, s);
    CHECK(!report.prediction.enabled && !report.recommended_age_ms);
}

int main() {
    try {
        check_target_continuity();
        latency_tests();
        recommendation_tests();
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
        s.tracking.lead_source = 2;
        s.tracking.latency_offset_ms = -3.5f;
        s.secondary_button = 3;
        s.mouse_backend = 1;
        auto file = std::filesystem::temp_directory_path() / "receiver-tracking-test.json";
        save_settings(s, file.string());
        auto loaded = load_settings(file.string());
        std::filesystem::remove(file);
        CHECK(loaded.mouse_backend == 1 && loaded.secondary_button == 3 && loaded.tracking.prediction &&
              loaded.humanization.ema_enabled);
        CHECK(loaded.tracking.lead_source == 2 && loaded.tracking.latency_offset_ms == -3.5f);
        auto legacy = settings_json(s);
        legacy["tracking"].erase("lead_source");
        legacy["tracking"].erase("latency_offset_ms");
        CHECK(settings_from_json(legacy).tracking.lead_source == 0);
        for (auto key : {"lead_source", "latency_offset_ms"}) {
            auto invalid = legacy;
            invalid["tracking"][key] = 301;
            bool rejected = false;
            try {
                settings_from_json(invalid);
            } catch (const std::exception&) {
                rejected = true;
            }
            CHECK(rejected);
        }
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
