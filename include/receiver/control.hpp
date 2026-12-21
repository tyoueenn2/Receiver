#pragma once
#include "protocol.hpp"
#include "rcs.hpp"
#include "timed_route.hpp"
#include "calibration.hpp"
#include "mouse_guidance_protocol.hpp"
#include <optional>
#include <string>
#include <vector>
#include <random>
namespace receiver {
struct ColorMask;
struct ColorSettings {
    int mode = 0;                  // 0: model, 1: HSV only, 2: model with HSV aim refinement.
    float min_h = 330, max_h = 30; // Degrees; min > max wraps through red.
    float min_s = 60, max_s = 100, min_v = 50, max_v = 100; // Percent.
    float offset_x = 0, offset_y = 0;                       // Image pixels, applied to the color aim only.
    bool preview = true;
};
struct HumanizationSettings {
    static constexpr int abcurves_path = 5;
    static constexpr int abcurves_trajectory_path = 6;
    static constexpr int minimum_jerk_path = 7;
    static constexpr int guidance_path = 8;
    static constexpr int timed_path = 9;
    int timed_strength = 65;
    bool uses_timed() const { return enabled && path == timed_path; }
    static constexpr float minimum_jerk_min_ms = 60, minimum_jerk_max_ms = 300;
    bool enabled = false;
    int path = 0;
    float curve = .2f, duration_ms = 150, exponent = 2, adaptive_distance = 100;
    float jitter = 0, jitter_interval_ms = 30, noise = 1, noise_period_ms = 100;
    bool ema_enabled = false;
    float ema_alpha = .5f;
    float abcurves_range_px = 50, abcurves_inner_px = 15, abcurves_angle_deg = 30;
    float minimum_jerk_ms = 140;
    int approach_strength = 10, hold_strength = 20;
    bool uses_abcurves() const {
        return enabled && (path == abcurves_path || path == abcurves_trajectory_path);
    }
    bool uses_abcurves_trajectory() const {
        return enabled && path == abcurves_trajectory_path;
    }
    bool uses_minimum_jerk() const {
        return enabled && path == minimum_jerk_path;
    }
    bool uses_guidance() const {
        return enabled && path == guidance_path;
    }
};
// Milliseconds since capture, in the receiver clock domain.
struct PredictionTiming {
    double inference_ms = 0, pipeline_ms = 0;
};
struct TrackingSettings {
    static constexpr int target_reacquire_ms = 80;
    bool prediction = false, dynamic_fov = false, fov_click = false;
    int prediction_method = 0, fov_button = 1;
    float lead_ms = 100, lead_multiplier = 1, velocity_smoothing_ms = 40, max_lead = 100;
    int lead_source = 0; // Fixed, capture to inference, capture to control handoff.
    float latency_offset_ms = 0;
    float sticky_distance = 0, held_radius = 100;
};
struct ClassPreferenceSettings {
    int class_id = -1;       // -1: disabled; independent of the normal target-class filter.
    std::string class_name;  // Retain identity if a model's class IDs are reordered.
    int mode = 0;            // 0: whenever available, 1: near the normally selected target.
    float max_distance = 32; // Preferred center to normal target box, in image pixels.
};
class TargetPredictor {
    struct Axis {
        double position = 0, velocity = 0, p00 = 10, p01 = 0, p11 = 10000;
        void update(double observed, double dt);
    };
    Axis x_, y_;
    int64_t at_ = 0;
    double previous_x_ = 0, previous_y_ = 0, vx_ = 0, vy_ = 0;
    std::array<std::pair<double, double>, 5> history_{};
    size_t count_ = 0;

  public:
    void reset();
    std::pair<float, float> update(float x, float y, int64_t stamp, const TrackingSettings& settings,
                                   PredictionTiming timing = {});
};
struct DirectionSettings {
    bool enabled = false;
    int mode = 0; // 0: more help away, 1: more help toward, 2: left/right balance
    float strength = .5f, slow_strength = 1, slow_speed = 40, window_ms = 30;
    float left_strength = 1.5f, right_strength = .5f;
};
struct MotionEstimate {
    bool available = false;
    double x = 0, y = 0; // Physical HID counts per second; never injected movement.
};
class MotionTracker {
    Telemetry previous_{};
    MotionEstimate velocity_{};
    int64_t received_ = 0;
    bool have_ = false;

  public:
    void reset();
    void observe(const Telemetry& sample, int64_t now, float window_ms);
    MotionEstimate estimate(int64_t now) const;
};
double direction_multiplier(double error_x, double error_y, MotionEstimate motion,
                            const DirectionSettings& settings);
struct Detection {
    float x = 0, y = 0, w = 0, h = 0, score = 0;
    int cls = 0;
};
struct TriggerSettings {
    bool enabled = false, spray = false;
    int button = 1, delay_ms = 100, interval_ms = 100, press_ms = 10;
    int color_radius = 32, color_tolerance = 2; // HSV-only: scan distance and strip half-width, in pixels.
};
enum class AimMode { tracking, flick, silent };
struct FlickSettings {
    static constexpr int max_step_px = 4096;
    AimMode mode = AimMode::tracking;
    int button = 4, duration_ms = 12, max_counts = 256, cooldown_ms = 200;
    int settle_ms = 2, press_ms = 10, return_delay_ms = 0;
    bool verified_target = false;
    int step_px = 0; // Zero uses automatic spacing.
    bool require_button = true;
    bool operator==(const FlickSettings&) const = default;
};
struct VisualSettings {
    bool boxes = true, fov = true, confidence = true, tracers = false;
    int tracer_origin = 0; // bottom, center, top
    float thickness = 2, corner_radius = 0, opacity = 1, font_size = 14;
    std::array<float, 3> box_color{.31f, .90f, .63f}, fov_color{.70f, .70f, 1.f};
};
struct InterfaceSettings {
    bool always_on_top = false, model_switch = true, stream_guard = false;
    int model_switch_key = 220; // Windows OEM pipe key; foreground app only.
    std::array<float, 3> accent{.32f, .88f, .73f};
};
enum class CollectionMode { interval, hotkey, replay, manual };
struct CollectionSettings {
    bool enabled = false, auto_label = false;
    int interval_ms = 1000;
    std::string directory = "datasets";
    CollectionMode mode = CollectionMode::interval;
    int replay_seconds = 5;
    bool operator==(const CollectionSettings&) const = default;
};
struct Settings {
    int version = 1;
    std::string frame_source = "udp"; // udp or local (Windows Desktop Duplication)
    int capture_output = 0;           // Attached DXGI display index; independent of mouse output.
    std::string bind_ip = "0.0.0.0", sender_ip = "127.0.0.1", pi_ip = "127.0.0.1", model = "", metadata = "";
    std::string inference_backend = "auto"; // auto, tensorrt, yolo_omni
    std::string omni_python = "python", omni_source = "", omni_device = "cuda:0";
    std::string omni_worker = "tools/yolo_omni_worker.py";
    int frame_port = 5000, pi_port = 12345, input_size = 320;
    float confidence = .45f, nms_iou = .45f, fov_radius = 160, reference_x = -1, reference_y = -1;
    std::vector<int> classes;
    std::vector<std::string> selected_class_names;
    int inference_fps = 0; // 0: process every available fresh frame.
    int sender_format = 0; // 0 follows Sender, 1..4 are UVF1 formats.
    int sender_fps = 0;    // 0: use FrameSender's own cap.
    bool tensorrt_pipeline = false; // Overlap GPU and CPU stages for the UDP frame source.
    bool auto_size = true;
    bool highest_confidence = false, persistence = false, preview = false;
    float persistence_iou = .2f, aim_x = .5f, aim_y = .5f, offset_x = 0, offset_y = 0;
    float gain_x = .2f, gain_y = .2f, smoothing_ms = 0, deadzone = 1;
    int max_step = 32, activation_button = 2, max_age_ms = 50;
    HumanizationSettings humanization;
    DirectionSettings direction;
    TrackingSettings tracking;
    ClassPreferenceSettings class_preference;
    ColorSettings color;
    CalibrationRecord calibration;
    ReturnActionSettings return_action;
    FlickSettings flick;
    int mouse_backend = 0; // 0: Pi UDP, 1: local Windows test mouse, 2: MAKCU serial
    std::string makcu_port;
    int secondary_button = 0;
    bool constant_tracking = false, cursor_check = false;
    bool primary_click = false, alternate_click = false;
    RcsSettings rcs;
    TriggerSettings trigger;
    VisualSettings visual;
    InterfaceSettings ui;
    CollectionSettings collection;
};
void validate(const Settings& s);
Settings load_settings(const std::string& path);
void save_settings(const Settings& s, const std::string& path);
struct Letterbox {
    float scale = 1;
    int resized_w = 0, resized_h = 0, left = 0, top = 0, size = 0;
};
Letterbox letterbox(int width, int height, int input);
std::vector<Detection> decode_yolo(std::span<const float> output, int candidates, int classes, int width,
                                   int height, int input, const Settings& settings);
float iou(const Detection& a, const Detection& b);
struct CurveTarget {
    double x, y;
    bool new_target;
    bool inner = false;
};
struct Correction {
    int dx = 0, dy = 0;
    std::optional<Detection> target;
    float aim_x = 0, aim_y = 0;
    double strength = 0;
    std::optional<CurveTarget> curve_target = {};
    bool reacquiring = false;
    std::optional<mouse_guidance::Advice> guidance = {};
};
class Controller {
    struct Track {
        std::optional<Detection> box;
        float vx = 0, vy = 0;
        int64_t captured_at = 0, seen_at = 0;
        bool missed = false;

        bool recent(int64_t now) const;
        Detection project(int64_t stamp) const;
        void observe(const Detection& detection, int64_t stamp, int64_t now, bool continued);
    };
    Track target_, base_;
    double residual_x_ = 0, residual_y_ = 0, smooth_x_ = 0, smooth_y_ = 0;
    std::array<double, 2> jerk_velocity_{}, jerk_acceleration_{};
    int64_t last_ = 0;
    int64_t acquired_ = 0, jitter_at_ = 0, noise_at_ = 0;
    double jitter_x_ = 0, jitter_y_ = 0, noise_from_ = 0, noise_to_ = 0;
    std::mt19937 random_;
    TargetPredictor predictor_;
    TimedRoute timed_;
    void reset_motion();
    std::pair<int, int> minimum_jerk_correction(std::array<double, 2> goal, double elapsed, double horizon,
                                               const std::array<int, 2>& lower, const std::array<int, 2>& upper);

  public:
    explicit Controller(uint32_t seed = std::random_device{}()) : random_(seed) {}
    void reset();
    Correction update(const std::vector<Detection>& detections, int width, int height, const Settings& s,
                      const Telemetry& limits, int64_t now, MotionEstimate motion = {},
                      int64_t capture_ns = 0, const ColorMask* colors = nullptr, bool target_only = false,
                      PredictionTiming timing = {}, Offset offset = {}, bool radius_latched = false);
};
} // namespace receiver
