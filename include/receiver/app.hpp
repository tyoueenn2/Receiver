#pragma once
#include "backend.hpp"
#include "injection.hpp"
#include "network.hpp"
#include "performance.hpp"
#include "cursor_protocol.hpp"
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>
namespace receiver {
struct Samples {
    // Heap storage avoids large Debug stack frames in full timing snapshots.
    std::vector<double> values = std::vector<double>(2048);
    uint64_t count = 0;
    void add(double v) {
        values[count++ % values.size()] = v;
    }
    double percentile(double p) const;
    double percentile_since(uint64_t since, double p) const;
    std::array<double, 3> percentiles() const;
};
struct AppStatus {
    ReassemblyStats network;
    InjectionMetrics injection;
    uint64_t inferred = 0, sent = 0, synthetic_snapshots = 0, release_snapshots = 0, hold_heartbeats = 0,
             replaced = 0, stale = 0, telemetry_rejected = 0;
    bool running = false, armed = false, active = false, synchronized = false, pi_ready = false,
         calibration_only = false, reacquiring_target = false;
    int width = 0, height = 0;
    int64_t video_complete_ns = 0;
    uint8_t physical = 0;
    Offset rcs_offset;
    bool second_radius = false, rcs_playing = false;
    double clock_uncertainty_ms = 0, frame_age_ms = 0;
    double gpu_free_mib = 0, gpu_total_mib = 0;
    bool motion_available = false;
    PredictionTiming prediction_age;
    double mouse_speed = 0, assist_strength = 0;
    std::string status = "Stopped", backend = "Not loaded", error;
    std::vector<std::string> model_classes;
    bool model_loading = false, benchmarking = false;
    uint64_t collected_frames = 0, auto_triggered = 0;
    size_t replay_frames = 0;
    bool capture_pending = false, capture_recording = false;
    std::string collection_error, trigger_status, movement_status, flick_status;
    uint64_t model_revision = 0;
    std::string model_message, model_error;
    BenchmarkReport benchmark;
    StreamReport stream_report;
    std::string frame_memory = "heap";
    uint64_t detection_frames = 0;
    int64_t first_detection_ns = 0, last_detection_ns = 0;
};
struct Stats : AppStatus {
    Samples reassembly, upload, inference, postprocess, submit, receiver_total, capture_age, control_handoff;
    Samples capture_to_detection;
};
struct Preview {
    std::shared_ptr<const Frame> frame;
    std::vector<Detection> detections;
    Correction correction;
    std::shared_ptr<const ColorMask> colors;
};
class App {
    struct Result {
        std::shared_ptr<const Frame> frame;
        std::vector<Detection> detections;
        uint64_t epoch = 0, id = 0;
        int64_t deadline = 0, completed_ns = 0;
        std::shared_ptr<const ColorMask> colors;
        double capture_to_inference_ms = 0;
    };
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    ControlWake control_wake_, receive_wake_, inference_wake_;
    std::atomic<bool> pipelining_{false};
    InjectedButtonManager injected_;
    Settings settings_;
    Stats stats_;
    AssistanceInput buttons_;
    std::atomic<bool> stop_{true};
    std::atomic<int64_t> shortcut_arm_until_{0};
    bool arm_locked(bool enabled, int64_t shortcut_arm_until);
    std::atomic<int64_t> sender_seen_{0};
    std::thread receive_thread_, inference_thread_, pi_thread_;
    std::shared_ptr<const Frame> latest_;
    std::optional<Result> result_;
    std::array<TimingSample, 256> timing_history_{};
    size_t timing_count_ = 0;
    Preview preview_;
    std::deque<Preview> replay_;
    size_t replay_bytes_ = 0;
    int64_t capture_request_ns_ = 0, manual_capture_ns_ = 0;
    void clear_collection_locked();
    ClockSync clock_;
    uint64_t epoch_ = 0, result_id_ = 0;
    bool simulated_ = false, calibration_only_ = false;
    std::thread calibration_thread_;
    std::atomic<bool> calibration_cancel_{false};
    CalibrationStatus calibration_state_;
    move_protocol::Capabilities move_capabilities_;
    int64_t capabilities_at_ = 0, move_next_send_ = 0, move_deadline_ = 0, move_stage_at_ = 0;
    std::optional<move_protocol::Request> move_request_;
    move_protocol::Ack move_result_;
    cursor_protocol::Sample cursor_sample_;
    int64_t cursor_received_ = 0, cursor_requested_ = 0;
    std::shared_ptr<const Frame> calibration_frame_;
    bool action_latched_ = false;
    std::optional<std::pair<double, double>> move_target_, move_origin_;
    int64_t move_completed_at_ = 0;
    uint64_t submit_move_locked(int dx, int dy, int button, bool midpoint, uint64_t expires_ns = 0,
                                uint32_t step_fraction = 0);
    void submit_target_locked(const Result& result, const Correction& target, int button, bool midpoint,
                              int64_t now, uint64_t expires_ns = 0);
    void calibration_loop(int context, bool verify);
    move_protocol::Ack wait_move(uint64_t id, bool midpoint);
    void continue_move(uint64_t id);
    void cancel_move_locked();
    std::pair<double, double> observe_cursor(int64_t after);
    std::shared_ptr<const Frame> observe_frame(int64_t after);
    bool calibration_compatible_locked() const;
    BackendFactory backend_factory_;
    std::atomic<std::shared_ptr<FrameMemoryResource>> frame_memory_;
    std::optional<Settings> pending_model_;
    std::optional<PerformanceGoal> pending_benchmark_;
    std::shared_ptr<const Frame> benchmark_frame_;
    std::atomic<bool> benchmark_cancel_{false};
    struct StreamTest {
        struct Trial { int cap, format; };
        std::vector<Trial> trials;
        int64_t requested_at = 0, acknowledged_at = 0, sample_started = 0;
        uint64_t completed = 0, incomplete = 0, detections = 0, age_samples = 0;
    };
    bool format_capable_ = false;
    std::optional<StreamTest> stream_test_;
    void measure_stream_locked(int64_t now, bool sender_alive, int acknowledged_cap, int64_t acknowledged_at);
    void finish_stream_test_locked(std::string message);
    void receive_loop();
    void inference_loop();
    void pi_loop();
    void fail(const std::string& error, ReleaseReason reason);

  public:
    explicit App(BackendFactory factory = make_backend);
    ~App() {
        stop();
    }
    void start(const Settings& settings, bool simulated = false, bool calibration_only = false);
    void stop();
    bool arm(bool enabled, int64_t shortcut_arm_until = 0);
    void renew_shortcut_arm(int64_t deadline);
    void end_shortcut_arm();
    void configure(const Settings& settings, bool reload_model = false);
    Settings settings() const;
    void benchmark(PerformanceGoal goal);
    void tune_live_stream();
    void cancel_benchmark();
    void start_calibration(const Settings& settings, int context, bool verify = false);
    void cancel_calibration();
    CalibrationStatus calibration_status() const;
    uint64_t move_click_return(double x, double y, bool desktop = false, bool click = true);
    void cancel_flick();
    void clear_calibration();
    void button_down(int button);
    void button_up(int button);
    void set_button(int button, bool state);
    void release_all();
    InjectedButtonManager::Hold hold(int button);
    uint64_t click(int button, uint32_t count = 1,
                   std::chrono::microseconds press_duration = std::chrono::milliseconds(10),
                   std::chrono::microseconds interval = std::chrono::milliseconds(10));
    AppStatus status() const;
    Stats stats() const;
    void reset_detection_metrics();
    Preview preview() const;
    bool capture_frame();
    std::vector<Preview> instant_replay() const;
    bool start_capture_clip();
    std::vector<Preview> finish_capture_clip();
    void export_metrics(const std::string& path) const;
};
} // namespace receiver
