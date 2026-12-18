#include "receiver/preferences.hpp"
#include "receiver/rcs_media.hpp"
#include "receiver/rcs_library.hpp"
#include <chrono>
#include <algorithm>
#include <iostream>
#include <fstream>
#include <stdexcept>
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x))                                                                                            \
            throw std::runtime_error(#x);                                                                    \
    } while (0)
using namespace receiver;
void library_checks() {
    auto root = std::filesystem::temp_directory_path() / ("receiver-rcs-" + std::to_string(now_ns()));
    RcsLibrary library(root);
    library.refresh();
    CHECK(library.entries().empty() && library.warning().empty());
    RcsPattern p;
    p.name = "one";
    p.points = {{0, 0, 0}, {5, -20, 80}};
    p.media = "no such video.mp4";
    library.save(p, "", false);
    auto saved = p;
    p.shift_x = 7;
    library.save(p, "one", false);
    const auto dir = root / "rcs";
    // Loading a file copied into the folder requires neither the media nor a manual import.
    p.name = "two";
    write_json_atomic(pattern_json(p), dir / "copied.JSON");
    p.name = "old";
    write_json_atomic(nlohmann::json{{"old", pattern_json(p)}}, root / "rcs.json");
    std::ofstream(dir / "ignored.tmp") << "not JSON";
    std::ofstream(dir / "bad.json") << "{";
    RcsLibrary reopened(root);
    reopened.refresh();
    CHECK(reopened.entries().size() == 3 && !reopened.warning().empty());
    CHECK(reopened.contains("two") && reopened.contains("old"));
    reopened.restore(saved);
    CHECK(saved.name == "one" && saved.shift_x == 7);
    RcsPattern empty;
    reopened.restore(empty);
    CHECK(empty.points.empty());
    auto backup = saved;
    reopened.erase("one");
    reopened.refresh();
    reopened.restore(saved);
    CHECK(!reopened.contains("one") && saved == backup);
    saved.name = "two";
    bool duplicate = false;
    try {
        reopened.save(saved, "", false);
    } catch (const std::runtime_error&) {
        duplicate = true;
    }
    CHECK(duplicate);
    saved.name = "renamed";
    reopened.save(saved, "two", true);
    reopened.refresh();
    CHECK(reopened.contains("renamed") && !reopened.contains("two"));
    reopened.erase("old");
    saved.name = "../outside";
    reopened.save(saved, "", false);
    reopened.refresh();
    CHECK(reopened.contains(saved.name) && !reopened.contains("old"));
    for (const auto& [name, entry] : reopened.entries())
        CHECK(entry.file.parent_path() == dir);
    std::filesystem::remove_all(root);
}

Settings long_pattern() {
    Settings s;
    auto& r = s.rcs;
    r.enabled = true;
    r.loop = true;
    r.speed = 1.25f;
    r.strength_y = -.75f;
    r.pattern.name = "512 dots";
    for (int i = 0; i < 512; ++i)
        r.pattern.points.push_back({float(i % 24), float(i % 15), i ? i % 10 + 1 : 0});
    return s;
}

void timeline_checks() {
    auto s = long_pattern();
    validate(s);
    AssistanceInput input;
    input.prepare(s);
    const auto* prepared = input.times.data();
    for (bool smooth : {true, false}) {
        s.rcs.smooth = smooth;
        input.update(s, 0, false, 0);
        for (int ms = 0; ms < 6500; ms += 3) {
            input.update(s, 3, true, 1'000'000LL * ms);
            CHECK(input.playing && input.activated && input.offset == s.rcs.offset(ms));
            CHECK(input.times.data() == prepared);
        }
    }
    s.rcs.pattern.points.push_back({0, 0, 1});
    bool rejected = false;
    try {
        validate(s);
    } catch (const std::exception&) {
        rejected = true;
    }
    CHECK(rejected);
    s.rcs.pattern = {};
    input.prepare(s);
    input.update(s, 3, true, 1);
    CHECK(!input.playing && input.offset == Offset{});
}

void benchmark() {
    // No wall-clock pass/fail threshold. Compare paired runs of the same armed input path.
    auto s = long_pattern();
    for (bool enabled : {false, true}) {
        s.rcs.enabled = enabled;
        AssistanceInput input;
        input.prepare(s);
        std::vector<double> samples;
        double sum = 0;
        for (int batch = 0; batch < 101; ++batch) {
            constexpr int count = 10000;
            auto begin = std::chrono::steady_clock::now();
            for (int i = 0; i < count; ++i) {
                input.update(s, 3, true, 1'000'000LL * (batch * count + i));
                sum += input.offset.x + input.offset.y + input.activated;
            }
            auto ns =
                std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begin).count();
            if (batch)
                samples.push_back(ns / count);
        }
        std::sort(samples.begin(), samples.end());
        std::cout << (enabled ? "512 dots" : "disabled") << " input update ns (batch means): median "
                  << samples[50] << ", p95 " << samples[94] << ", checksum " << sum << "\n";
    }
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--benchmark") {
        benchmark();
        return 0;
    }
    library_checks();
    timeline_checks();
    Settings s;
    s.primary_click = true;
    s.secondary_button = 3;
    s.tracking.dynamic_fov = true;
    s.tracking.fov_click = true;
    auto& r = s.rcs;
    r.enabled = true;
    r.background_key = true;
    r.return_ms = 100;
    auto& p = r.pattern;
    p.name = "Test";
    p.origin_x = 30;
    p.origin_y = 40;
    p.points = {{30, 40, 0}, {40, 20, 100}, {50, 10, 50}};
    CHECK(p.time_at(2) == 150);
    CHECK((p.sample(50, true) == Offset{5, -10}));
    CHECK((p.sample(125, true) == Offset{15, -25}));
    CHECK((p.sample(125, false) == Offset{10, -20}));
    CHECK((p.sample(600, true) == Offset{20, -30}));
    CHECK((p.sample(250, true, true) == Offset{}));
    r.strength_x = -1;
    r.strength_y = .5f;
    r.speed = 2;
    p.scale = 2;
    p.shift_x = 5;
    CHECK((r.offset(50) == Offset{-25, -20}));
    CHECK(read_pattern(pattern_json(p)) == p);
    auto copy = settings_from_json(settings_json(s));
    CHECK(copy.rcs == r && copy.primary_click && copy.tracking.fov_click);
    CHECK(!settings_from_json(nlohmann::json::object()).rcs.enabled);
    auto invalid = pattern_json(p);
    invalid["points"][1]["delay_ms"] = 0;
    bool rejected = false;
    try {
        read_pattern(invalid);
    } catch (const std::exception&) {
        rejected = true;
    }
    CHECK(rejected);
    AssistanceInput input;
    input.prepare(s);
    auto at = [&](int ms, uint8_t mask, bool ready = true) {
        input.update(s, mask, ready, int64_t(ms) * 1000000);
    };
    at(10, 1);
    CHECK(!input.activated && input.playing && input.second_radius);
    at(60, 3);
    CHECK(input.activated && input.offset == r.offset(50));
    at(70, 0);
    CHECK(input.activated && !input.playing && input.second_radius);
    at(120, 0);
    CHECK((input.offset == Offset{-12.5f, -10}));
    at(170, 3);
    CHECK(!input.activated && !input.second_radius);
    at(190, 4);
    CHECK(input.activated);
    at(290, 0);
    CHECK(!input.activated && input.offset == Offset{});
    r.click = true;
    at(300, 1);
    at(400, 0);
    CHECK(input.playing);
    at(500, 1);
    CHECK(!input.playing);
    at(550, 3, false);
    at(600, 3);
    CHECK(!input.activated && !input.playing && input.offset == Offset{});
    // Reference offsets affect eligibility, ranking and correction, including negative coordinates.
    Controller controller;
    Telemetry limits;
    limits.xmin = limits.ymin = -100;
    limits.xmax = limits.ymax = 100;
    s.fov_radius = 8;
    s.gain_x = s.gain_y = 1;
    std::vector<Detection> boxes = {{155, 155, 10, 10, 1, 0}, {134, 135, 10, 10, 1, 1}};
    auto c =
        controller.update(boxes, 320, 320, s, limits, 1000000000, {}, 0, nullptr, false, {}, r.offset(50));
    CHECK(c.target && c.target->cls == 1 && c.dx == 4 && c.dy == 0);
    controller.reset();
    c = controller.update(boxes, 320, 320, s, limits, 1000000000);
    CHECK(c.target && c.target->cls == 0 && !c.dx && !c.dy);
    controller.reset();
    s.tracking.held_radius = 2;
    c = controller.update(boxes, 320, 320, s, limits, 1000000000, {}, 0, nullptr, false, {}, r.offset(50),
                          true);
    CHECK(!c.target);
    if (argc == 3) {
        auto img = decode_clip(inspect_media(argv[1]), 0, 0);
        CHECK(img.rgb.size() == img.frame_bytes() && img.source.timestamps.size() == 1);
        auto media = inspect_media(argv[2]);
        auto clip = decode_clip(media, 2, 5);
        CHECK(clip.rgb.size() == 4 * clip.frame_bytes());
        CHECK(clip.time(5) == 300 && clip.frame_at(300) == 5 && clip.frame_at(199) == 3 &&
              clip.frame_at(0) == 2);
        auto final = decode_clip(media, 5, 5);
        CHECK(std::equal(final.rgb.begin(), final.rgb.end(), clip.rgb.begin() + 3 * clip.frame_bytes()));
        CHECK(!std::equal(final.rgb.begin(), final.rgb.end(), clip.rgb.begin()));
    }
    std::cout << "RCS checks passed\n";
}
