#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <nlohmann/json_fwd.hpp>

namespace receiver {
struct Settings;
struct Offset {
    float x = 0, y = 0;
    bool operator==(const Offset&) const = default;
};
struct RcsPoint {
    float x = 0, y = 0;
    int delay_ms = 0;
    bool operator==(const RcsPoint&) const = default;
};
struct RcsPattern {
    std::string name, media;
    int first = 0, last = 0, interval = 100;
    float origin_x = 0, origin_y = 0, shift_x = 0, shift_y = 0, scale = 1;
    std::vector<RcsPoint> points;
    bool operator==(const RcsPattern&) const = default;
    int time_at(size_t index) const;
    Offset sample(double ms, bool smooth, bool loop = false) const;
};
struct RcsSettings {
    RcsPattern pattern;
    bool enabled = false, click = false, smooth = true, loop = false, preview = true;
    bool background_key = false;
    int button = 1, return_ms = 0;
    float strength_x = 1, strength_y = 1, speed = 1;
    bool operator==(const RcsSettings&) const = default;
    Offset offset(double elapsed_ms) const;
};
nlohmann::json pattern_json(const RcsPattern& pattern);
RcsPattern read_pattern(const nlohmann::json& data);
void validate_pattern(const RcsPattern& pattern);
struct Binding {
    bool down = false, latched = false;
    bool update(bool pressed, bool click);
};
struct AssistanceInput {
    Binding primary, alternate, radius, play;
    bool activated = false, second_radius = false, playing = false;
    int64_t start = 0, release = 0;
    Offset offset{}, released{};
    // Prepared only on configuration changes. Stays valid across release and disarm.
    std::vector<int> times;
    void prepare(const Settings& settings);
    void update(const Settings& settings, uint8_t physical, bool ready, int64_t now);
};
} // namespace receiver
