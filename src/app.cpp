#include "receiver/app.hpp"
#include "abcurves_worker.hpp"
#include "receiver/color.hpp"
#include "receiver/capture.hpp"
#include "receiver/assist.hpp"
#include "receiver/local_mouse.hpp"
#include "receiver/makcu.hpp"
#include "receiver/model.hpp"
#include "receiver/stream_rate.hpp"
#include "receiver/receiver_stats_wire.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif
namespace receiver {
namespace {
const char* frame_memory_status(const std::shared_ptr<FrameMemoryResource>& memory) {
    if (!memory)
        return "heap";
    if (memory->failed())
        return "heap fallback (pooled frame allocation failed)";
    return memory->cuda_pinned() ? "CUDA pinned" : "backend resource";
}
} // namespace

App::App(BackendFactory factory) : injected_(random_id()), backend_factory_(std::move(factory)) {
    injected_.set_wake([this] { control_wake_.notify(); });
}
double Samples::percentile(double p) const {
    return percentile_since(0, p);
}
double Samples::percentile_since(uint64_t since, double p) const {
    if (since >= count)
        return 0;
    const auto first = count - std::min<uint64_t>(count - since, values.size());
    std::vector<double> sorted;
    sorted.reserve(size_t(count - first));
    for (auto i = first; i < count; ++i)
        sorted.push_back(values[i % values.size()]);
    const auto position = size_t(std::ceil(p * (sorted.size() - 1)));
    std::nth_element(sorted.begin(), sorted.begin() + position, sorted.end());
    return sorted[position];
}
std::array<double, 3> Samples::percentiles() const {
    const auto n = size_t(std::min<uint64_t>(count, values.size()));
    if (!n)
        return {};
    auto sorted = values;
    std::sort(sorted.begin(), sorted.begin() + n);
    const auto pick = [&](double p) { return sorted[size_t(std::ceil(p * (n - 1)))]; };
    return {pick(.5), pick(.95), pick(.99)};
}
void App::fail(const std::string& error, ReleaseReason reason) {
    std::lock_guard lock(mutex_);
    if (stream_test_)
        finish_stream_test_locked("Session ended during stream tuning.");
    stats_.error = error;
    stats_.status = "Failed";
    stats_.armed = stats_.active = false;
    ++epoch_;
    result_.reset();
    stop_ = true;
    cancel_move_locked();
    receive_wake_.notify();
    inference_wake_.notify();
    injected_.release_all(reason, true);
    cv_.notify_all();
    control_wake_.notify();
}
void App::start(const Settings& settings, bool simulated, bool calibration_only) {
    stop();
    validate(settings);
    const bool local_capture = settings.frame_source == "local";
    if (local_capture && !local_capture_supported())
        throw std::runtime_error(
            "Local desktop capture requires Windows 10/11. Select the UDP frame source.");
    Address sender{};
    if (!local_capture) {
        address(settings.bind_ip, settings.frame_port);
        sender = address(settings.sender_ip, 0);
    }
    auto pi = address(settings.mouse_backend == 0 ? settings.pi_ip : "127.0.0.1", settings.pi_port);
    auto local = address("127.0.0.1", 0);
    if (simulated &&
        ((!local_capture && sender.ip != local.ip) || (settings.mouse_backend == 0 && pi.ip != local.ip)))
        throw std::runtime_error("Simulation requires both sender and Pi to be 127.0.0.1");
    {
        std::lock_guard lock(mutex_);
        settings_ = settings;
        format_capable_ = false;
        stats_ = {};
        buttons_ = {};
        buttons_.prepare(settings_);
        timing_count_ = 0;
        stats_.running = true;
        stats_.calibration_only = calibration_only;
        stats_.status = "Starting";
        latest_.reset();
        result_.reset();
        preview_ = {};
        clear_collection_locked();
        clock_.reset();
        ++epoch_;
        simulated_ = simulated;
        calibration_only_ = calibration_only;
        move_request_.reset();
        move_target_.reset();
        move_origin_.reset();
        move_completed_at_ = 0;
        move_result_ = {};
        move_capabilities_ = {};
        capabilities_at_ = 0;
        cursor_sample_ = {};
        cursor_received_ = cursor_requested_ = 0;
        calibration_frame_.reset();
        calibration_state_ = {};
        calibration_cancel_ = false;
        action_latched_ = false;
        pending_model_.reset();
        pending_benchmark_.reset();
        benchmark_frame_.reset();
        benchmark_cancel_ = false;
        stats_.model_loading = !simulated && !calibration_only && settings.color.mode != 1;
        stop_ = false;
        sender_seen_ = 0;
    }
    injected_.reset(random_id());
#ifdef _WIN32
    timeBeginPeriod(1);
#endif
    if (!local_capture)
        receive_thread_ = std::thread([this] {
            try {
                receive_loop();
            } catch (const std::exception& e) {
                fail(e.what(), ReleaseReason::sender_loss);
            }
        });
    inference_thread_ = std::thread([this] {
        try {
            inference_loop();
        } catch (const std::exception& e) {
            if (!stop_)
                fail(e.what(), ReleaseReason::gpu_error);
        }
    });
    pi_thread_ = std::thread([this] {
        try {
            pi_loop();
        } catch (const std::exception& e) {
            fail(e.what(), ReleaseReason::pi_error);
        }
    });
}
void App::stop() {
    calibration_cancel_ = true;
    bool had_threads = inference_thread_.joinable();
    {
        std::lock_guard lock(mutex_);
        if (had_threads && stats_.error.empty())
            injected_.release_all(ReleaseReason::shutdown, true);
        stop_ = true;
        shortcut_arm_until_ = 0;
        stats_.armed = stats_.active = false;
        ++epoch_;
        result_.reset();
        cancel_move_locked();
    }
    receive_wake_.notify();
    inference_wake_.notify();
    cv_.notify_all();
    control_wake_.notify();
    if (calibration_thread_.joinable())
        calibration_thread_.join();
    for (auto* t : {&receive_thread_, &inference_thread_, &pi_thread_})
        if (t->joinable())
            t->join();
    {
        std::lock_guard lock(mutex_);
        stats_.running = false;
        stats_.model_loading = stats_.benchmarking = false;
        if (stream_test_)
            finish_stream_test_locked("Session stopped.");
        benchmark_frame_.reset();
        pending_model_.reset();
        pending_benchmark_.reset();
        latest_.reset();
        preview_ = {};
        clear_collection_locked();
        stats_.video_complete_ns = 0;
        calibration_frame_.reset();
        if (auto memory = frame_memory_.exchange({}))
            stats_.frame_memory = frame_memory_status(memory);
        if (stats_.error.empty())
            stats_.status = "Stopped";
    }
#ifdef _WIN32
    if (had_threads)
        timeEndPeriod(1);
#else
    (void)had_threads;
#endif
}
bool App::arm_locked(bool enabled, int64_t shortcut_arm_until) {
    if (enabled && (calibration_only_ || calibration_state_.running))
        throw std::runtime_error("Finish calibration and start a normal session before arming");
    if (enabled && move_request_ && !move_protocol::terminal(move_result_.status))
        throw std::runtime_error("Wait for the current move to finish before arming");
    if (!enabled) {
        calibration_cancel_ = true;
        cancel_move_locked();
    }
    if (enabled) {
        action_latched_ = false;
        stats_.flick_status.clear();
    }
    buttons_.update(settings_, stats_.physical, false, 0);
    stats_.armed = enabled && !stop_ && stats_.error.empty() && !stats_.benchmarking && !pending_model_;
    shortcut_arm_until_ = stats_.armed ? shortcut_arm_until : 0;
    ++epoch_;
    result_.reset();
    stats_.active = false;
    if (!enabled)
        injected_.release_all(ReleaseReason::disarm, true);
    return stats_.armed;
}
bool App::arm(bool enabled, int64_t shortcut_arm_until) {
    std::lock_guard lock(mutex_);
    if (enabled && shortcut_arm_until && shortcut_arm_until <= now_ns())
        return false;
    const bool armed = arm_locked(enabled, shortcut_arm_until);
    control_wake_.notify();
    return armed;
}
void App::renew_shortcut_arm(int64_t deadline) {
    std::lock_guard lock(mutex_);
    const auto previous = shortcut_arm_until_.load();
    if (stats_.armed && previous && now_ns() < previous && previous < deadline)
        shortcut_arm_until_ = deadline;
}
void App::end_shortcut_arm() {
    std::lock_guard lock(mutex_);
    if (shortcut_arm_until_ && stats_.armed) {
        arm_locked(false, 0);
        control_wake_.notify();
    } else {
        shortcut_arm_until_ = 0;
    }
}
void App::configure(const Settings& s, bool reload_model) {
    validate(s);
    bool restart;
    {
        std::lock_guard lock(mutex_);
        if (calibration_state_.running)
            throw std::runtime_error("Finish or cancel calibration before changing settings");
        if (move_request_ && !move_protocol::terminal(move_result_.status))
            throw std::runtime_error("Wait for the move and return operation to finish");
        if (stats_.model_loading || stats_.benchmarking)
            throw std::runtime_error("Wait for the model or stream measurement to finish");
        restart = connection_settings_changed(s, settings_);
        if (restart) {
            stats_.armed = stats_.active = false;
            ++epoch_;
            result_.reset();
            injected_.release_all(ReleaseReason::configuration_restart, true);
        } else if ((reload_model || model_settings_changed(s, settings_)) && !stop_) {
            pending_model_ = s;
            stats_.model_loading = true;
            stats_.model_error.clear();
            stats_.model_message = "Loading selected model";
            // Applying just the recommended resolution must leave the other rows available.
            auto resized = settings_;
            resized.input_size = stats_.benchmark.recommended_size;
            resized.auto_size = false;
            if (reload_model || model_settings_changed(s, resized))
                stats_.benchmark = {};
            stats_.stream_report = {};
            stats_.armed = stats_.active = false;
            ++epoch_;
            result_.reset();
            preview_ = {};
            clear_collection_locked();
            injected_.release_all(ReleaseReason::configuration_restart, true);
        } else {
            if (s.inference_fps != settings_.inference_fps || s.color.mode != settings_.color.mode)
                stats_.stream_report = {};
            if (s.rcs != settings_.rcs) {
                buttons_.prepare(s);
                buttons_.play.down = stats_.physical & (1u << (s.rcs.button - 1));
            }
            if (s.tracking.fov_click != settings_.tracking.fov_click ||
                s.tracking.dynamic_fov != settings_.tracking.dynamic_fov ||
                s.tracking.fov_button != settings_.tracking.fov_button)
                buttons_.radius = {bool(stats_.physical & (1u << (s.tracking.fov_button - 1))), false};
            if (s.primary_click != settings_.primary_click || s.alternate_click != settings_.alternate_click ||
                s.activation_button != settings_.activation_button ||
                s.secondary_button != settings_.secondary_button ||
                s.color.mode != settings_.color.mode || s.flick != settings_.flick ||
                s.constant_tracking != settings_.constant_tracking ||
                s.trigger.enabled != settings_.trigger.enabled ||
                s.trigger.spray != settings_.trigger.spray || s.trigger.button != settings_.trigger.button ||
                s.trigger.delay_ms != settings_.trigger.delay_ms ||
                s.trigger.interval_ms != settings_.trigger.interval_ms ||
                s.trigger.press_ms != settings_.trigger.press_ms ||
                s.trigger.color_radius != settings_.trigger.color_radius ||
                s.trigger.color_tolerance != settings_.trigger.color_tolerance) {
                stats_.armed = stats_.active = false;
                stats_.flick_status.clear();
                injected_.release_all(ReleaseReason::configuration_restart, true);
            }
            if (s.color.mode != settings_.color.mode)
                preview_ = {};
            if (s.collection != settings_.collection)
                clear_collection_locked();
            if (s.inference_fps != settings_.inference_fps || s.max_age_ms != settings_.max_age_ms ||
                s.color.mode != settings_.color.mode)
                timing_count_ = 0;
            settings_ = s;
            ++epoch_;
            result_.reset();
            if (!s.preview)
                preview_ = {};
        }
    }
    control_wake_.notify();
    receive_wake_.notify();
    inference_wake_.notify();
    cv_.notify_all();
    if (restart)
        throw std::runtime_error("Stop and restart to change frame source, capture display, or connections");
}
Settings App::settings() const {
    std::lock_guard lock(mutex_);
    return settings_;
}
void App::benchmark(PerformanceGoal goal) {
    std::lock_guard lock(mutex_);
    if (move_request_ && !move_protocol::terminal(move_result_.status))
        throw std::runtime_error("Wait for the current move to finish before benchmarking");
    if (stop_ || simulated_ || settings_.color.mode == 1 || stats_.model_loading || stats_.benchmarking)
        throw std::runtime_error("Start a real model and wait for loading to finish before benchmarking");
    benchmark_frame_ = latest_ ? latest_ : result_ ? result_->frame : preview_.frame;
    if (!benchmark_frame_)
        throw std::runtime_error("Waiting for a benchmark frame");
    stats_.armed = stats_.active = false;
    ++epoch_;
    result_.reset();
    injected_.release_all(ReleaseReason::configuration_restart, true);
    benchmark_cancel_ = false;
    pending_benchmark_ = goal;
    stats_.benchmarking = true;
    stats_.model_error.clear();
    stats_.benchmark = {};
    inference_wake_.notify();
    cv_.notify_all();
    control_wake_.notify();
}
void App::cancel_benchmark() {
    {
        std::lock_guard lock(mutex_);
        if (stream_test_)
            finish_stream_test_locked("Stream tuning canceled.");
    }
    benchmark_cancel_ = true;
    receive_wake_.notify();
    cv_.notify_all();
}

void App::tune_live_stream() {
    std::lock_guard lock(mutex_);
    const auto now = now_ns();
    if (stop_ || simulated_ || calibration_only_ || settings_.frame_source != "udp" ||
        settings_.color.mode == 1 || stats_.model_loading || stats_.benchmarking ||
        !stats_.synchronized || !stats_.last_detection_ns || now - stats_.last_detection_ns > 1'000'000'000)
        throw std::runtime_error("Start a live UDP model session with a fresh, synchronized picture.");
    if (calibration_state_.running || (move_request_ && !move_protocol::terminal(move_result_.status)))
        throw std::runtime_error("Finish calibration or movement before tuning the stream.");

    StreamTest test;
    const int current = format_capable_ ? settings_.sender_format : 0;
    test.trials.push_back({settings_.sender_fps, current});
    for (int format = format_capable_ ? 1 : 0; format <= (format_capable_ ? 4 : 0); ++format) {
        for (int cap : {settings_.sender_fps, 60, 120, 240}) {
            if (std::none_of(test.trials.begin(), test.trials.end(), [&](const auto& t) {
                    return t.cap == cap && t.format == format;
                }))
                test.trials.push_back({cap, format});
        }
    }
    test.requested_at = now;
    arm_locked(false, 0);
    stats_.benchmarking = true;
    stats_.stream_report = {};
    stats_.stream_report.running = true;
    stats_.stream_report.message = "Waiting for FrameSender to confirm the FPS cap.";
    stream_test_ = std::move(test);
    receive_wake_.notify();
    control_wake_.notify();
}

void App::finish_stream_test_locked(std::string message) {
    stream_test_.reset();
    stats_.benchmarking = false;
    stats_.stream_report.running = false;
    stats_.stream_report.message = std::move(message);
}

void App::measure_stream_locked(int64_t now, bool sender_alive, int acknowledged_cap, int64_t acknowledged_at) {
    auto& test = *stream_test_;
    auto& report = stats_.stream_report;
    const auto [cap, format] = test.trials[report.samples.size()];
    if (!sender_alive || acknowledged_cap != cap || acknowledged_at < test.requested_at ||
        now - acknowledged_at >= stream_rate::lease_ns) {
        if (now - test.requested_at >= 2'000'000'000)
            finish_stream_test_locked(sender_alive ? "Stream settings were not confirmed. Use an updated FrameSender."
                                                   : "FrameSender disconnected during the test.");
        return;
    }
    if (!test.acknowledged_at) {
        test.acknowledged_at = now;
        report.message = "Testing stream " + std::to_string(report.samples.size() + 1) + " of " +
                         std::to_string(test.trials.size()) + ".";
    }
    if (now - test.acknowledged_at < 750'000'000)
        return;
    if (!test.sample_started) {
        test.sample_started = now;
        test.completed = stats_.network.completed;
        test.incomplete = stats_.network.incomplete();
        test.detections = stats_.detection_frames;
        test.age_samples = stats_.capture_to_detection.count;
        return;
    }
    if (now - test.sample_started < 2'500'000'000)
        return;
    if (stats_.detection_frames < test.detections || stats_.capture_to_detection.count < test.age_samples) {
        finish_stream_test_locked("Timing counters were reset during the test.");
        return;
    }
    const double seconds = double(now - test.sample_started) / 1e9;
    const auto detections = stats_.detection_frames - test.detections;
    const auto timed = stats_.capture_to_detection.count - test.age_samples;
    StreamSample sample{cap, (stats_.network.completed - test.completed) / seconds,
                        detections / seconds, {}, stats_.network.incomplete() - test.incomplete,
                        stats_.network.completed - test.completed, format};
    if (timed >= 6 && timed >= detections - detections / 4)
        sample.p95_ms = stats_.capture_to_detection.percentile_since(test.age_samples, .95);
    report.samples.push_back(sample);
    if (report.samples.size() < test.trials.size()) {
        test.requested_at = now;
        test.sample_started = test.acknowledged_at = 0;
        report.message = "Switching stream settings.";
        return;
    }
    double peak = 0;
    for (const auto& row : report.samples)
        if (row.p95_ms)
            peak = std::max(peak, row.detection_fps);
    const StreamSample* best = nullptr;
    for (const auto& row : report.samples)
        if (row.p95_ms && row.detection_fps >= peak * .95 &&
            (!best || row.loss() < best->loss() ||
             (row.loss() == best->loss() && row.p95_ms < best->p95_ms)))
            best = &row;
    if (best) {
        report.recommended_cap = best->cap;
        report.recommended_format = best->format;
    }
    finish_stream_test_locked(best ? "Stream tuning complete."
                                   : "Too few timed detections. Try again with continuous movement in view.");
}
namespace {
void require_synthetic_ready(bool stopped, const Stats& stats, const Settings& settings,
                             int64_t sender_seen) {
    if (stopped || !stats.running || !stats.armed || !stats.error.empty())
        throw std::runtime_error("Synthetic buttons require a running, armed Receiver");
    if (settings.mouse_backend != 0)
        throw std::runtime_error("Synthetic buttons require the Pi UDP backend");
    if (settings.flick.mode != AimMode::tracking)
        throw std::runtime_error("The selected aim mode owns synthetic output");
    const auto now = now_ns();
    if (!stats.pi_ready || !sender_seen || now < sender_seen || now - sender_seen > 100'000'000)
        throw std::runtime_error("Synthetic buttons require fresh sender and Pi telemetry");
}
} // namespace
void App::button_down(int button) {
    std::lock_guard lock(mutex_);
    require_synthetic_ready(stop_, stats_, settings_, sender_seen_);
    if (calibration_state_.running || (move_request_ && !move_protocol::terminal(move_result_.status)))
        throw std::runtime_error("Calibration or move and return owns mouse output");
    injected_.button_down(button);
}
void App::button_up(int button) {
    std::lock_guard lock(mutex_);
    injected_.button_up(button);
}
void App::set_button(int button, bool state) {
    if (state)
        button_down(button);
    else
        button_up(button);
}
void App::release_all() {
    std::lock_guard lock(mutex_);
    calibration_cancel_ = true;
    cancel_move_locked();
    injected_.release_all(ReleaseReason::manual, true);
}
InjectedButtonManager::Hold App::hold(int button) {
    std::lock_guard lock(mutex_);
    require_synthetic_ready(stop_, stats_, settings_, sender_seen_);
    if (calibration_state_.running || (move_request_ && !move_protocol::terminal(move_result_.status)))
        throw std::runtime_error("Calibration or move and return owns mouse output");
    return injected_.hold(button);
}
uint64_t App::click(int button, uint32_t count, std::chrono::microseconds press_duration,
                    std::chrono::microseconds interval) {
    std::lock_guard lock(mutex_);
    require_synthetic_ready(stop_, stats_, settings_, sender_seen_);
    if (calibration_state_.running || (move_request_ && !move_protocol::terminal(move_result_.status)))
        throw std::runtime_error("Calibration or move and return owns mouse output");
    return injected_.click(button, count, press_duration, interval);
}
AppStatus App::status() const {
    auto injection = injected_.metrics();
    std::lock_guard lock(mutex_);
    AppStatus status = stats_;
    status.injection = std::move(injection);
    status.running = !stop_;
    status.replay_frames = replay_.size();
    status.capture_pending = capture_request_ns_ && now_ns() - capture_request_ns_ <= 1'000'000'000;
    status.capture_recording = manual_capture_ns_ &&
        now_ns() - manual_capture_ns_ < int64_t(settings_.collection.replay_seconds) * 1'000'000'000;
    if (capture_request_ns_ && !status.capture_pending)
        status.collection_error = "No live frame arrived for the requested capture.";
    if (auto memory = frame_memory_.load())
        status.frame_memory = frame_memory_status(memory);
    return status;
}
void App::reset_detection_metrics() {
    std::lock_guard lock(mutex_);
    stats_.detection_frames = 0;
    stats_.first_detection_ns = stats_.last_detection_ns = 0;
    stats_.capture_to_detection.count = 0;
}
Stats App::stats() const {
    auto injection = injected_.metrics();
    std::lock_guard lock(mutex_);
    auto s = stats_;
    s.injection = std::move(injection);
    s.running = !stop_;
    if (auto memory = frame_memory_.load())
        s.frame_memory = frame_memory_status(memory);
    return s;
}
Preview App::preview() const {
    std::lock_guard lock(mutex_);
    return preview_;
}
void App::clear_collection_locked() {
    replay_.clear();
    replay_bytes_ = 0;
    capture_request_ns_ = manual_capture_ns_ = 0;
}
bool App::capture_frame() {
    std::lock_guard lock(mutex_);
    if (stop_ || stats_.calibration_only || stats_.model_loading || stats_.benchmarking ||
        !settings_.collection.enabled || settings_.collection.mode != CollectionMode::hotkey)
        return false;
    capture_request_ns_ = now_ns();
    stats_.collection_error.clear();
    return true;
}
std::vector<Preview> App::instant_replay() const {
    std::lock_guard lock(mutex_);
    if (!settings_.collection.enabled || settings_.collection.mode != CollectionMode::replay)
        return {};
    return {replay_.begin(), replay_.end()};
}
bool App::start_capture_clip() {
    std::lock_guard lock(mutex_);
    if (stop_ || stats_.calibration_only || stats_.model_loading || stats_.benchmarking ||
        !settings_.collection.enabled || settings_.collection.mode != CollectionMode::manual)
        return false;
    clear_collection_locked();
    manual_capture_ns_ = now_ns();
    stats_.collection_error.clear();
    return true;
}
std::vector<Preview> App::finish_capture_clip() {
    std::lock_guard lock(mutex_);
    if (!settings_.collection.enabled || settings_.collection.mode != CollectionMode::manual)
        return {};
    std::vector<Preview> clip(replay_.begin(), replay_.end());
    clear_collection_locked();
    return clip;
}
void App::receive_loop() {
    Settings cfg;
    {
        std::lock_guard lock(mutex_);
        cfg = settings_;
    }
    UdpSocket socket(cfg.bind_ip, cfg.frame_port);
    auto allowed = address(cfg.sender_ip, 0);
    Address peer{};
    uint64_t session = 0;
    int64_t last_hello = 0, last_ping = 0, pending_ping = 0, last_resolution = 0, next_network_update = 0;
    int requested_size = 0;
    std::optional<stream_rate::Request> rate;
    uint64_t rate_revision = 0;
    int64_t rate_acknowledged = 0, last_rate_request = 0;
    int64_t last_stats_reply = 0;
    uint64_t previous_complete = 0, previous_detections = 0;
    int64_t last_cursor_request = 0;
    uint64_t cursor_token = random_id();
    std::array<std::pair<uint64_t, int64_t>, 8> cursor_queries{};
    size_t cursor_query_index = 0;
    std::array<uint64_t, 16> retired{};
    size_t retire_at = 0;
    Reassembler reassembly(&frame_memory_);
    bool sender_lost = false;
    std::array<uint8_t, 2048> data{};
    constexpr size_t max_batch = 64;
    constexpr int64_t batch_ns = 250'000;
    std::array<double, max_batch> reassembly_times;
    size_t completed = 0, replaced = 0;
    int width = 0, height = 0;
    auto process_packet = [&](int n, const Address& from, int64_t now) {
        if (n > 0 && from.ip == allowed.ip) {
            Bytes p(data.data(), size_t(n));
            if (n == 16 && !std::memcmp(data.data(), "UVH1", 4) && be32(data.data() + 4) == 0) {
                uint64_t next = be64(data.data() + 8);
                if (next && std::find(retired.begin(), retired.end(), next) == retired.end() &&
                    (!session || from == peer || now - last_hello > 100'000'000)) {
                    bool restarted = false;
                    if (next != session || from != peer) {
                        restarted = session != 0;
                        if (session && session != next)
                            retired[retire_at++ % retired.size()] = session;
                        session = next;
                        peer = from;
                        reassembly.reset(session);
                        pending_ping = last_ping = 0;
                        last_resolution = 0;
                        requested_size = 0;
                        rate.reset();
                        rate_acknowledged = last_rate_request = 0;
                        last_stats_reply = 0;
                        next_network_update = now;
                        std::lock_guard lock(mutex_);
                        format_capable_ = false;
                        clock_.reset();
                        timing_count_ = 0;
                        cursor_received_ = 0;
                        cursor_sample_ = {};
                        calibration_frame_.reset();
                        latest_.reset();
                        result_.reset();
                        preview_ = {};
                        clear_collection_locked();
                        stats_.video_complete_ns = 0;
                        ++epoch_;
                        if (restarted) {
                            if (stream_test_)
                                finish_stream_test_locked("FrameSender restarted during the test.");
                            cancel_move_locked();
                            injected_.release_all(ReleaseReason::sender_restart, true);
                        }
                    }
                    last_hello = now;
                    sender_seen_ = now;
                    sender_lost = false;
                }
            } else if (session && from == peer) {
                if (n == 16 && !std::memcmp(data.data(), "UVFA", 4) &&
                    be32(data.data() + 4) == 0x01030000 && be64(data.data() + 8) == session) {
                    std::lock_guard lock(mutex_);
                    format_capable_ = true;
                } else if (n == 40 && !std::memcmp(data.data(), "UVS1", 4) && be32(data.data() + 4) == 0 &&
                    be64(data.data() + 8) == session && be64(data.data() + 16) == uint64_t(pending_ping) &&
                    pending_ping) {
                    auto t1 = be64(data.data() + 24), t2 = be64(data.data() + 32);
                    if (t1 <= INT64_MAX && t2 <= INT64_MAX) {
                        std::lock_guard lock(mutex_);
                        clock_.observe(pending_ping, int64_t(t1), int64_t(t2), now);
                    }
                    pending_ping = 0;
                } else if (n == 112 && !std::memcmp(data.data(), "UVG1", 4)) {
                    cursor_protocol::Sample sample;
                    if (cursor_protocol::parse(data.data(), size_t(n), sample) && sample.session == session) {
                        for (const auto& issued : cursor_queries)
                            if (issued.first == sample.token && issued.second &&
                                now - issued.second <= 200'000'000) {
                                std::lock_guard lock(mutex_);
                                if (!cursor_received_ || newer(sample.sequence, cursor_sample_.sequence)) {
                                    cursor_sample_ = sample;
                                    cursor_received_ = now;
                                    cursor_requested_ = issued.second;
                                    cv_.notify_all();
                                }
                                break;
                            }
                    }
                } else if (n == int(receiver_stats_wire::query_size) && !std::memcmp(data.data(), "UVIQ", 4)) {
                    const auto query = receiver_stats_wire::parse_query(p, session);
                    if (!query || now - last_hello > 100'000'000 ||
                        (last_stats_reply && now - last_stats_reply < 200'000'000))
                        return;
                    using namespace receiver_stats_wire;
                    Sample sample;
                    sample.query = *query;
                    const auto bounded = [](double value) {
                        return uint32_t(std::clamp(value, 0., double(unavailable - 1)));
                    };
                    {
                        std::lock_guard lock(mutex_);
                        const auto recent = stats_.video_complete_ns && now >= stats_.video_complete_ns &&
                                            now - stats_.video_complete_ns <= 250'000'000;
                        sample.flags = (recent ? video_live : 0) | (stats_.model_revision ? model_ready : 0) |
                            (stats_.model_loading ? model_loading : 0) | (stats_.pi_ready ? mouse_ready : 0) |
                            (stats_.armed ? armed : 0) | (stats_.active ? active : 0) |
                            (stats_.error.empty() ? 0 : error);
                        sample.width = uint16_t(width);
                        sample.height = uint16_t(height);
                        const auto rate_since = [&](uint64_t count, uint64_t previous) {
                            return last_stats_reply && count >= previous
                                       ? bounded(double(count - previous) * 1e12 / double(now - last_stats_reply))
                                       : 0u;
                        };
                        sample.video_mfps = rate_since(reassembly.stats.completed, previous_complete);
                        sample.detection_mfps = rate_since(stats_.detection_frames, previous_detections);
                        previous_complete = reassembly.stats.completed;
                        previous_detections = stats_.detection_frames;
                        if (stats_.video_complete_ns)
                            sample.last_frame_us = bounded(double(now - stats_.video_complete_ns) / 1000);
                        if (stats_.synchronized && stats_.capture_to_detection.count)
                            sample.capture_p95_us = bounded(stats_.capture_to_detection.percentile(.95) * 1000);
                        if (stats_.inference.count)
                            sample.inference_p95_us = bounded(stats_.inference.percentile(.95) * 1000);
                        sample.completed = bounded(double(reassembly.stats.completed));
                        sample.incomplete = bounded(double(reassembly.stats.incomplete()));
                        sample.stale = bounded(double(stats_.stale));
                    }
                    last_stats_reply = now;
                    socket.send(receiver_stats_wire::encode(sample), peer);
                } else if (n == int(stream_rate::packet_size)) {
                    const auto reply = stream_rate::decode(p, session, true);
                    if (reply && reply == rate)
                        rate_acknowledged = now;
                } else if (n >= 48 && !std::memcmp(data.data(), "UVF1", 4)) {
                    auto frame = reassembly.accept(p, now);
                    if (frame) {
                        width = frame->header.width;
                        height = frame->header.height;
                        reassembly_times[completed++] = double(frame->complete_ns - frame->first_ns) / 1e6;
                        {
                            std::lock_guard lock(mutex_);
                            if (latest_)
                                ++replaced;
                            calibration_frame_ = frame;
                            latest_ = std::move(frame);
                            stats_.video_complete_ns = latest_->complete_ns;
                        }
                        if (pipelining_)
                            inference_wake_.notify();
                        cv_.notify_one();
                    }
                }
            }
        }
    };

    while (!stop_) {
        Address from;
        bool would_block, oversized;
        int n = socket.receive_now(data, from, would_block, &oversized);
        auto now = now_ns();
        const auto deadline = now + batch_ns;
        for (size_t count = 0; n >= 0 && !stop_; ++count) {
            if (oversized)
                ++reassembly.stats.oversized;
            else
                process_packet(n, from, now);
            if (count + 1 == max_batch || now_ns() >= deadline)
                break;
            n = socket.receive_now(data, from, would_block, &oversized);
            now = now_ns();
        }
        now = now_ns();
        reassembly.expire(now);
        auto seen = sender_seen_.load();
        if (seen && now >= seen && now - seen > 100'000'000 && !sender_lost) {
            sender_seen_ = 0;
            std::lock_guard lock(mutex_);
            stats_.active = false;
            timing_count_ = 0;
            ++epoch_;
            result_.reset();
            cancel_move_locked();
            injected_.release_all(ReleaseReason::sender_loss, true);
            sender_lost = true;
        }
        if (session && !sender_lost && now - last_cursor_request >= 20'000'000) {
            auto request = cursor_protocol::request(session, ++cursor_token);
            if (socket.send(request, peer)) {
                cursor_queries[cursor_query_index++ % cursor_queries.size()] = {cursor_token, now};
                last_cursor_request = now;
            }
        }
        if (session && now - last_ping >= 250'000'000) {
            std::array<uint8_t, 24> ping{};
            std::memcpy(ping.data(), "UVC1", 4);
            put64(ping.data() + 8, session);
            put64(ping.data() + 16, uint64_t(now));
            if (socket.send(ping, peer)) {
                pending_ping = last_ping = now;
            }
        }
        int size = 0;
        std::optional<int> rate_cap;
        uint8_t rate_format = 0;
        if (completed || now >= next_network_update) {
            next_network_update = now + 1'000'000;
            std::lock_guard lock(mutex_);
            // A pending or failed model replacement must not change the capture dimensions.
            if (session && !sender_lost && (calibration_only_ || stats_.model_revision != 0))
                size = settings_.input_size;
            stats_.network = reassembly.stats;
            stats_.synchronized = clock_.synchronized(now);
            stats_.clock_uncertainty_ms = clock_.uncertainty_ms();
            if (stream_test_)
                measure_stream_locked(now, session && !sender_lost,
                                      rate && rate->format == stream_test_->trials[stats_.stream_report.samples.size()].format
                                          ? int(rate->fps) : -1,
                                      rate_acknowledged);
            if (session && !sender_lost) {
                if (stream_test_) {
                    const auto trial = stream_test_->trials[stats_.stream_report.samples.size()];
                    rate_cap = trial.cap;
                    rate_format = uint8_t(trial.format);
                } else if (settings_.sender_fps || settings_.sender_format || rate) {
                    rate_cap = settings_.sender_fps;
                    if (format_capable_)
                        rate_format = uint8_t(settings_.sender_format);
                }
            }
            stats_.replaced += replaced;
            if (completed) {
                stats_.width = width;
                stats_.height = height;
                for (size_t i = 0; i < completed; ++i)
                    stats_.reassembly.add(reassembly_times[i]);
            }
        }
        completed = replaced = 0;
        if (size && (size != requested_size || now - last_resolution >= 250'000'000)) {
            std::array<uint8_t, 16> formats{'U','V','T','1',1,3};
            put64(formats.data()+8, session);
            socket.send(formats, peer);
            auto request = encode_resolution_request(session, uint16_t(size), uint16_t(size));
            if (socket.send(request, peer)) {
                requested_size = size;
                last_resolution = now;
            }
        }
        if (rate_cap) {
            if (!rate || rate->fps != *rate_cap || rate->format != rate_format) {
                rate_revision = std::max(rate_revision + 1, uint64_t(now));
                rate = stream_rate::Request{session, rate_revision, uint16_t(*rate_cap), rate_format};
                rate_acknowledged = last_rate_request = 0;
            }
            if (!last_rate_request || now - last_rate_request >= stream_rate::renewal_ns) {
                socket.send(stream_rate::encode(*rate), peer);
                last_rate_request = now;
            }
        }
        if (would_block && !stop_) {
            // Packet readiness wakes immediately. The timer maintains receive
            // housekeeping when the sender pauses, without a 2 ms idle poll.
            int64_t wake_at = reassembly.next_expiry(now + 10'000'000);
            if (seen && !sender_lost)
                wake_at = std::min(wake_at, seen + 100'000'001);
            if (session && !sender_lost && last_cursor_request + 20'000'000 > now)
                wake_at = std::min(wake_at, last_cursor_request + 20'000'000);
            receive_wake_.wait(&socket, false, wake_at);
        }
    }
    if (rate && (rate->fps || rate->format)) {
        const auto revision = std::max(rate_revision + 1, uint64_t(now_ns()));
        socket.send(stream_rate::encode({session, revision, 0}), peer);
    }
    std::lock_guard lock(mutex_);
    stats_.network = reassembly.stats;
}
void App::inference_loop() {
    Settings initial;
    {
        std::lock_guard lock(mutex_);
        initial = settings_;
    }
    std::unique_ptr<Backend> backend;
    std::shared_ptr<FrameMemoryResource> session_memory;
    auto progress = [this](const std::string& message) {
        std::lock_guard lock(mutex_);
        stats_.model_message = message;
    };
    auto load = [&](Settings& config) {
        if (config.color.mode == 1)
            return std::unique_ptr<Backend>{};
        config = prepare_model_settings(config);
        auto loading = config;
        loading.classes.clear();
        loading.selected_class_names.clear();
        auto next = backend_factory_(loading, progress, [this] { return stop_.load(); });
        if (next->input_size())
            config.input_size = next->input_size();
        reconcile_classes(config, next->class_names());
        return next;
    };
    auto publish = [&](const Settings& config, std::shared_ptr<FrameMemoryResource> memory) {
        settings_ = config;
        buttons_.prepare(settings_);
        stats_.backend = config.color.mode == 1 ? "HSV color targeting (CPU, no model)"
                         : simulated_           ? "SIMULATION (fixed test detection, loopback only)"
                                                : backend->description();
        stats_.model_classes = backend                  ? backend->class_names()
                               : config.color.mode == 1 ? std::vector<std::string>{}
                                                        : std::vector<std::string>{"Example object"};
        stats_.gpu_free_mib = stats_.gpu_total_mib = 0;
        if (backend) {
            auto [free, total] = backend->device_memory();
            stats_.gpu_free_mib = double(free) / (1024 * 1024);
            stats_.gpu_total_mib = double(total) / (1024 * 1024);
        }
        stats_.model_loading = false;
        ++stats_.model_revision;
        stats_.frame_memory = frame_memory_status(memory);
        if (memory)
            session_memory = memory;
        frame_memory_.store(std::move(memory));
    };
    if (!simulated_ && !calibration_only_)
        backend = load(initial);
    {
        std::lock_guard lock(mutex_);
        if (calibration_only_) {
            stats_.model_loading = false;
            stats_.backend = "Calibration only";
            ++stats_.model_revision;
        } else
            publish(initial, backend ? backend->frame_memory_resource(session_memory) : nullptr);
        stats_.model_message = initial.color.mode == 1 ? "HSV color targeting ready."
                               : simulated_            ? ""
                                                       : "Model ready.";
    }
    int64_t last_preview = 0, next_inference = 0, last_collection = 0, last_replay = 0;
    uint64_t capture_index = 0;
    ColorMatcher color_matcher;
    std::unique_ptr<LocalCapture> capture;
    if (initial.frame_source == "local")
        capture = std::make_unique<LocalCapture>(initial.capture_output);
    const auto collection_session = std::to_string(random_id());
    std::unique_ptr<SampleCollector> collector;
    struct FrameWork {
        std::shared_ptr<const Frame> frame;
        std::shared_ptr<const Settings> settings;
        uint64_t epoch;
        int64_t deadline = 0;
    };
    std::array<std::optional<FrameWork>, 2> queued;
    size_t queued_count = 0;
    auto bind_pipeline = [this](Backend* candidate) {
        auto* pipeline = candidate ? candidate->pipeline() : nullptr;
        if (pipeline)
            pipeline->set_wake([this] { inference_wake_.notify(); });
        return pipeline;
    };
    auto* pipeline = bind_pipeline(backend.get());
    pipelining_ = pipeline != nullptr;
    receive_wake_.notify();
    struct ResetPipelining {
        std::atomic<bool>& enabled;
        ~ResetPipelining() {
            enabled = false;
        }
    } reset_pipelining{pipelining_};
    // Share a read-only snapshot across queued frames. Copying the pattern under the
    // app mutex for every frame would add work proportional to the number of dots.
    std::shared_ptr<const Settings> snapshot;
    uint64_t snapshot_epoch = 0;
    // Called with the App mutex held.
    auto select_latest = [&](int64_t at) -> std::optional<FrameWork> {
        if (!snapshot || snapshot_epoch != epoch_) {
            snapshot = std::make_shared<const Settings>(settings_);
            snapshot_epoch = epoch_;
        }
        FrameWork work{std::move(latest_), snapshot, epoch_};
        next_inference = work.settings->inference_fps ? at + 1'000'000'000ll / work.settings->inference_fps : 0;
        auto age = capture ? std::optional<int64_t>(std::max<int64_t>(0, at - work.frame->header.capture_ns))
                           : clock_.age_upper(work.frame->header.capture_ns, at);
        const int64_t horizon = int64_t(work.settings->max_age_ms) * 1'000'000;
        if (age) {
            stats_.frame_age_ms = double(*age) / 1e6;
            work.deadline = at + horizon - *age - horizon / 5000;
        }
        if ((work.deadline && at > work.deadline) || at - work.frame->first_ns > horizon) {
            ++stats_.stale;
            return {};
        }
        return work;
    };
    while (!stop_) {
        std::optional<Settings> requested;
        std::optional<PerformanceGoal> goal;
        std::shared_ptr<const Frame> sample;
        {
            std::lock_guard lock(mutex_);
            requested = pending_model_;
            goal = pending_benchmark_;
            if (goal)
                sample = std::move(benchmark_frame_);
        }
        if ((requested || goal) && pipeline) {
            pipeline->discard();
            queued = {};
            queued_count = 0;
        }
        if (requested) {
            try {
                auto config = *requested;
                auto replacement = simulated_ ? std::unique_ptr<Backend>{} : load(config);
                if (stop_)
                    break;
                auto memory = replacement ? replacement->frame_memory_resource(session_memory) : nullptr;
                auto* next_pipeline = bind_pipeline(replacement.get());
                auto old = std::move(backend);
                backend = std::move(replacement);
                pipeline = next_pipeline;
                pipelining_ = pipeline != nullptr;
                {
                    std::lock_guard lock(mutex_);
                    publish(config, std::move(memory));
                    timing_count_ = 0;
                    pending_model_.reset();
                    ++epoch_;
                    result_.reset();
                    latest_.reset();
                    stats_.model_message = config.color.mode == 1 ? "HSV color targeting ready." : "Model ready.";
                }
                // Destroy the old session only after the replacement was fully validated.
            } catch (const std::exception& e) {
                if (stop_)
                    break;
                std::lock_guard lock(mutex_);
                pending_model_.reset();
                stats_.model_loading = false;
                ++stats_.model_revision;
                stats_.model_error = e.what();
                stats_.model_message = "Previous model retained.";
                ++epoch_;
                result_.reset();
            }
            next_inference = 0;
            receive_wake_.notify();
            control_wake_.notify();
            continue;
        }
        if (goal) {
            try {
                if (!sample)
                    throw std::runtime_error("No benchmark picture available");
                const auto config = settings();
                std::vector<TimingSample> timings;
                {
                    std::lock_guard lock(mutex_);
                    const size_t count = std::min(timing_count_, timing_history_.size());
                    timings.reserve(count);
                    for (size_t i = timing_count_ - count; i < timing_count_; ++i)
                        timings.push_back(timing_history_[i % timing_history_.size()]);
                }
                auto report = benchmark_model(config, *sample, backend_factory_, *goal, progress,
                                              [this] { return stop_.load() || benchmark_cancel_.load(); });
                benchmark_setup(report, timings, config);
                if (stop_ || benchmark_cancel_)
                    throw std::runtime_error("Benchmark cancelled");
                std::lock_guard lock(mutex_);
                stats_.benchmark = std::move(report);
                stats_.model_message = "Benchmark complete.";
            } catch (const std::exception& e) {
                std::lock_guard lock(mutex_);
                stats_.model_error = e.what();
                stats_.model_message = "Benchmark stopped.";
            }
            {
                std::lock_guard lock(mutex_);
                pending_benchmark_.reset();
                stats_.benchmarking = false;
                ++epoch_;
                result_.reset();
                latest_.reset();
            }
            next_inference = 0;
            control_wake_.notify();
            continue;
        }
        if (capture) {
            int size;
            {
                std::unique_lock lock(mutex_);
                const auto at = now_ns();
                if (at < next_inference)
                    cv_.wait_for(lock, std::chrono::nanoseconds(next_inference - at),
                                 [&] { return stop_ || pending_model_ || pending_benchmark_; });
                if (stop_ || pending_model_ || pending_benchmark_)
                    continue;
                size = settings_.input_size;
            }
            // Capture only when inference is ready. DXGI retains the newest desktop;
            // no transport, compression, conversion, or extra capture thread is needed.
            auto picture = capture->next(size, frame_memory_.load());
            auto cursor = capture->cursor();
            sender_seen_ = now_ns(); // A successful bounded poll also proves capture is healthy.
            std::lock_guard lock(mutex_);
            cursor_sample_ = cursor;
            cursor_received_ = cursor_requested_ = now_ns();
            stats_.synchronized = true; // Local timestamps already share our steady clock.
            if (!picture)
                continue;
            stats_.width = picture->header.width;
            stats_.height = picture->header.height;
            stats_.video_complete_ns = picture->complete_ns;
            calibration_frame_ = picture;
            latest_ = std::move(picture);
        }
        if (calibration_only_) {
            std::unique_lock lock(mutex_);
            if (latest_) {
                preview_.frame = latest_;
                latest_.reset();
                ++stats_.inferred;
            }
            cv_.wait_for(lock, std::chrono::milliseconds(5));
            continue;
        }
        std::optional<FrameWork> work;
        std::optional<Inference> completed_inference;
        if (pipeline) {
            const bool complete = queued_count && pipeline->ready();
            const bool has_capacity = queued_count < queued.size();
            int64_t wake_at = 0;
            {
                std::lock_guard lock(mutex_);
                if (stop_ || pending_model_ || pending_benchmark_)
                    continue;
                const auto at = now_ns();
                if (has_capacity && latest_) {
                    if (at >= next_inference)
                        work = select_latest(at);
                    else
                        wake_at = next_inference;
                }
            }
            if (work) {
                pipeline->submit(work->frame);
                queued[queued_count++] = std::move(work);
                if (!complete)
                    continue;
            } else if (!complete) {
                inference_wake_.wait(nullptr, false, wake_at);
                continue;
            }
            // Submit a fresh frame before decoding the previous result, while
            // retaining only one frame beyond the work already running.
            completed_inference = pipeline->take();
            work = std::move(queued[0]);
            queued[0] = std::move(queued[1]);
            queued[1].reset();
            --queued_count;
            {
                std::lock_guard lock(mutex_);
                const auto at = now_ns();
                if (work->epoch != epoch_ || (work->deadline && at > work->deadline) ||
                    at - work->frame->first_ns > int64_t(work->settings->max_age_ms) * 1'000'000) {
                    ++stats_.stale;
                    continue;
                }
            }
        } else {
            std::unique_lock lock(mutex_);
            cv_.wait_for(lock, std::chrono::milliseconds(10),
                         [&] { return stop_ || pending_model_ || pending_benchmark_ || bool(latest_); });
            if (stop_)
                break;
            if (pending_model_ || pending_benchmark_ || !latest_)
                continue;
            const auto at = now_ns();
            if (at < next_inference) {
                cv_.wait_for(lock, std::chrono::nanoseconds(next_inference - at),
                             [&] { return stop_ || pending_model_ || pending_benchmark_; });
                continue;
            }
            work = select_latest(at);
            if (!work)
                continue;
        }
        const auto& [frame, config, epoch, deadline] = *work;
        const auto& cfg = *config;
        std::vector<Detection> detections;
        double upload = 0, infer = 0;
        auto post_start = now_ns();
        if (cfg.color.mode == 1) {
            // Pure color mode intentionally never loads or runs a model.
        } else if (simulated_) {
            detections.push_back({frame->header.width * .60f, frame->header.height * .4f,
                                  frame->header.width * .2f, frame->header.height * .2f, .95f, 0});
        } else {
            auto result = completed_inference ? *completed_inference : backend->run(*frame);
            upload = result.upload_ms;
            infer = result.inference_ms;
            post_start = now_ns();
            detections = decode_yolo(result.output, result.candidates, result.classes, frame->header.width,
                                     frame->header.height, cfg.input_size, cfg);
        }
        auto colors = cfg.color.mode ? color_matcher.build(*frame, cfg.color) : nullptr;
        const auto inference_end = cfg.color.mode == 1 ? now_ns() : post_start;
        auto done = now_ns();
        bool collect = false, buffer = false;
        int64_t request = 0, recording = 0;
        std::vector<Detection> labels;
        {
            std::lock_guard lock(mutex_);
            ++stats_.inferred;
            stats_.upload.add(upload);
            stats_.inference.add(infer);
            stats_.postprocess.add(double(done - post_start) / 1e6);
            if (epoch == epoch_ && !stop_) {
                if (cfg.collection.enabled && !calibration_only_) {
                    if (capture_request_ns_ && done - capture_request_ns_ > 1'000'000'000) {
                        capture_request_ns_ = 0;
                        stats_.collection_error = "No live frame arrived for the requested capture.";
                    }
                    if (cfg.collection.mode == CollectionMode::hotkey) {
                        request = capture_request_ns_;
                        collect = request && frame->complete_ns >= request;
                    } else if (cfg.collection.mode == CollectionMode::interval) {
                        collect = done - last_collection >= int64_t(cfg.collection.interval_ms) * 1'000'000;
                    } else if (cfg.collection.mode == CollectionMode::replay) {
                        buffer = done - last_replay >= 66'666'666;
                    } else if (manual_capture_ns_) {
                        if (done - manual_capture_ns_ >= int64_t(cfg.collection.replay_seconds) * 1'000'000'000) {
                            manual_capture_ns_ = 0;
                        } else {
                            recording = manual_capture_ns_;
                            buffer = frame->complete_ns >= recording && done - last_replay >= 66'666'666;
                        }
                    }
                    if (buffer || (collect && cfg.collection.auto_label))
                        labels = detections;
                }
                const auto published = now_ns();
                const double current_age = capture
                    ? double(published - frame->header.capture_ns) / 1e6
                    : clock_.estimated_age_ms(frame->header.capture_ns, published);
                const double inference_age = std::max(0., current_age - double(published - inference_end) / 1e6);
                result_ = Result{frame, std::move(detections), epoch, ++result_id_, deadline, done, colors,
                                 inference_age};
                if (cfg.color.mode != 1) {
                    const auto published_at = now_ns();
                    if (!stats_.detection_frames++)
                        stats_.first_detection_ns = published_at;
                    stats_.last_detection_ns = published_at;
                    const auto age = capture
                        ? std::optional<int64_t>(std::max<int64_t>(0, published_at - frame->header.capture_ns))
                        : clock_.age_upper(frame->header.capture_ns, published_at);
                    if (age)
                        stats_.capture_to_detection.add(double(*age) / 1e6);
                }
                control_wake_.notify();
                if (cfg.preview && done - last_preview >= 33'333'333) {
                    preview_ = {frame, result_->detections, {}, colors};
                    last_preview = done;
                }
            }
        }
        if (buffer) {
            last_replay = done;
            try {
                auto copy = copy_capture_frame(*frame);
                std::lock_guard lock(mutex_);
                if (epoch == epoch_ && !stop_ && (!recording || recording == manual_capture_ns_)) {
                    constexpr size_t replay_capacity = 64 * 1024 * 1024;
                    if (!replay_.empty()) {
                        const auto& last = replay_.back().frame->header;
                        if (last.session != copy->header.session || last.width != copy->header.width ||
                            last.height != copy->header.height || last.format != copy->header.format)
                            clear_collection_locked();
                    }
                    if (recording && replay_bytes_ + copy->pixels.size() > replay_capacity)
                        manual_capture_ns_ = 0;
                    if (!recording || manual_capture_ns_) {
                        const auto cutoff = copy->complete_ns - int64_t(cfg.collection.replay_seconds) * 1'000'000'000;
                        while (!replay_.empty() && (replay_bytes_ + copy->pixels.size() > replay_capacity ||
                                                   replay_.front().frame->complete_ns < cutoff)) {
                            replay_bytes_ -= replay_.front().frame->pixels.size();
                            replay_.pop_front();
                        }
                        replay_bytes_ += copy->pixels.size();
                        replay_.push_back({std::move(copy), std::move(labels), {}, {}});
                    }
                }
            } catch (const std::exception& e) {
                std::lock_guard lock(mutex_);
                stats_.collection_error = e.what();
            }
        }
        if (collect) {
            try {
                if (!collector)
                    collector = std::make_unique<SampleCollector>([this](const std::string& error) {
                        std::lock_guard lock(mutex_);
                        if (error.empty())
                            ++stats_.collected_frames;
                        stats_.collection_error = error;
                    });
                const auto name = collection_session + "-" + std::to_string(frame->header.session) + "-" +
                                  std::to_string(frame->header.sequence) + "-" + std::to_string(++capture_index);
                if (collector->enqueue(*frame, labels, cfg.collection, name)) {
                    last_collection = done;
                    if (request) {
                        std::lock_guard lock(mutex_);
                        if (capture_request_ns_ == request)
                            capture_request_ns_ = 0;
                    }
                }
            } catch (const std::exception& e) {
                last_collection = done;
                std::lock_guard lock(mutex_);
                stats_.collection_error = e.what();
            }
        }
    }
}
void App::pi_loop() {
    Settings initial;
    {
        std::lock_guard lock(mutex_);
        initial = settings_;
    }
    UdpSocket socket("0.0.0.0", 0);
    const bool pi_udp = initial.mouse_backend == 0;
    auto pi = address(pi_udp ? initial.pi_ip : "127.0.0.1", initial.pi_port);
    const uint64_t client = random_id();
    TelemetryGate gate;
    gate.reset(client);
    uint64_t timed_result = 0;
    uint64_t token = random_id(), last_result = 0, last_epoch = 0, sent_revision = 0;
    uint32_t sequence = uint32_t(random_id());
    int64_t renewal = 0, last_snapshot = 0, last_capability = 0;
    std::array<uint64_t, size_t(move_protocol::Feature::guidance) + 1> capability_tokens{};
    std::optional<move_protocol::Capabilities> guidance_capabilities;
    int64_t guidance_capabilities_at = 0;
    bool have_sent_revision = false;
    std::unique_ptr<LocalMouse> local_mouse;
    std::unique_ptr<MakcuMouse> makcu_mouse;
    if (initial.mouse_backend == 1)
        local_mouse = std::make_unique<LocalMouse>();
    else if (initial.mouse_backend == 2)
        makcu_mouse = std::make_unique<MakcuMouse>(initial.makcu_port);
    auto input_fresh = [&](int64_t at) {
        return local_mouse ? local_mouse->fresh(at) : makcu_mouse ? makcu_mouse->fresh(at) : gate.fresh(at);
    };
    Controller controller;
    std::unique_ptr<AbcurvesWorker> curve_worker;
    using CurveMode = mouse_history::SteeringMode;
    struct CurveFrame {
        uint64_t id;
        int64_t deadline;
        int64_t first_ns;
        double x, y;
        CurveMode mode;
    };
    struct CurvePlan {
        CurveFrame frame;
        uint64_t epoch, generation, end_ms;
        std::optional<AbcurvesWorker::Reply> reply;
    };
    struct CurvePlayback {
        CurveFrame frame;
        std::vector<std::array<double, 2>> path;
        uint64_t at_ms;
        size_t position_ms;
    };
    std::optional<CurveFrame> curve_next;
    std::optional<CurveFrame> curve_inner;
    std::optional<CurvePlan> curve_plan;
    std::optional<CurvePlayback> curve_playback;
    double curve_residual_x = 0, curve_residual_y = 0;
    std::optional<mouse_history::Reply> curve_history;
    std::optional<mouse_history::Steering> steering_sent;
    std::optional<mouse_guidance::Plan> guidance_sent;
    uint64_t guidance_engagement = 0;
    bool guidance_held = false;
    struct CurveTangent {
        uint64_t through_ms;
        std::array<int, 2> direction;
    };
    std::optional<CurveTangent> inner_tangent;
    uint64_t history_token = 0, last_curve_end = 0;
    int64_t history_issued = 0, history_received = 0, history_due = 0;
    constexpr int64_t history_period_ns = 5'000'000;
    constexpr int64_t history_fresh_ns = 10'000'000;
    auto reset_curve = [&] {
        if (steering_sent) {
            mouse_history::Steering cancel;
            cancel.session = steering_sent->session;
            cancel.token = ++token;
            cancel.epoch = steering_sent->epoch;
            cancel.generation = steering_sent->generation;
            socket.send(mouse_history::packet(cancel), pi);
            steering_sent.reset();
        }
        curve_next.reset();
        curve_inner.reset();
        curve_plan.reset();
        curve_playback.reset();
        curve_residual_x = curve_residual_y = 0;
        inner_tangent.reset();
    };
    auto reset_guidance = [&] {
        if (guidance_sent) {
            mouse_guidance::Plan cancel;
            cancel.session = client;
            cancel.token = ++token;
            cancel.epoch = guidance_sent->epoch;
            cancel.generation = guidance_sent->generation;
            socket.send(mouse_guidance::packet(cancel), pi);
            guidance_sent.reset();
        }
    };
    auto reset_controller = [&] {
        stats_.reacquiring_target = false;
        controller.reset();
        reset_curve();
        reset_guidance();
    };
    AutoTrigger trigger;
    uint64_t auto_command = 0;
    auto cancel_auto_trigger = [&](bool forget_target = true) {
        if (forget_target)
            trigger.reset();
        else
            trigger.suspend();
        if (auto_command) {
            injected_.release_all(ReleaseReason::manual, true);
            auto_command = 0;
        }
    };
    MotionTracker motion_tracker;
    bool was_active = false;
    ReleaseReason unsafe_reason = ReleaseReason::none;
    bool had_input = false;
    enum class Probe { initial_v3, selected_v1, selected_v3 };
    constexpr int64_t initial_probe_ns = 100'000'000;
    constexpr int64_t upgrade_response_ns = 50'000'000;
    constexpr int64_t upgrade_backoff_min_ns = 250'000'000;
    constexpr int64_t upgrade_backoff_max_ns = 4'000'000'000;
    Probe probe = Probe::initial_v3;
    int64_t probe_started = now_ns(), shutdown_deadline = 0;
    int64_t next_upgrade_probe = 0, upgrade_deadline = 0;
    int64_t upgrade_backoff = upgrade_backoff_min_ns;
    uint64_t upgrade_token = 0;
    bool last_direction = initial.direction.enabled, was_input_fresh = false;
    uint64_t flick_epoch = 0, flick_server = 0, flick_generation = 0;
    uint64_t last_auto_flick_result = 0;
    int64_t telemetry_received = 0, flick_ready_at = 0;
    // Empty until a release has been observed in the current armed/input epoch.
    std::optional<bool> flick_button;
    std::array<uint8_t, 2048> bytes{};
    while (true) {
        std::optional<uint64_t> flick_tap;
        // Only Pi UDP needs the shutdown interval for synthetic-button release acknowledgments.
        if (stop_ && !pi_udp)
            break;
        auto loop_start = now_ns();
        if (stop_ && !shutdown_deadline) {
            reset_curve();
            reset_guidance();
            shutdown_deadline = loop_start + 100'000'000;
        }
        if (shutdown_deadline && loop_start >= shutdown_deadline)
            break;
        control_wake_.wait(pi_udp ? &socket : nullptr, bool(local_mouse),
                           shutdown_deadline ? 0 : history_due);
        auto now = now_ns();
        if (const auto deadline = shortcut_arm_until_.load(); deadline && now >= deadline) {
            std::lock_guard lock(mutex_);
            const auto current = shortcut_arm_until_.load();
            if (current && now >= current) {
                if (stats_.armed)
                    arm_locked(false, 0);
                else
                    shortcut_arm_until_ = 0;
            }
        }
#ifdef _WIN32
        if (GetAsyncKeyState(VK_DELETE) & 0x8000)
            arm(false);
#endif
        if (pi_udp) {
            bool want_capabilities, want_flick, want_steps, have_flick, have_steps, want_guidance;
            {
                std::lock_guard lock(mutex_);
                want_flick = settings_.flick.mode != AimMode::tracking;
                want_steps = want_flick && settings_.flick.step_px > 0;
                const bool caps_fresh = now - capabilities_at_ < 500'000'000;
                have_flick = caps_fresh && move_capabilities_.flick();
                have_steps = caps_fresh && move_capabilities_.pixel_steps();
                want_capabilities = calibration_state_.running || settings_.return_action.enabled ||
                                    settings_.calibration.verified || calibration_only_ || want_flick;
                want_guidance = gate.state.kind == Telemetry::Kind::upt3 && !want_flick &&
                                !calibration_only_ && !settings_.return_action.enabled &&
                                settings_.humanization.uses_guidance();
            }
            if ((want_capabilities || want_guidance) && !shutdown_deadline &&
                now - last_capability >= 100'000'000) {
                using move_protocol::Feature;
                auto request_capability = [&](Feature feature) {
                    capability_tokens[size_t(feature)] = ++token;
                    socket.send(move_protocol::query(client, token, feature), pi);
                };
                if (want_capabilities && (!want_flick || !have_flick))
                    request_capability(Feature::move);
                if (want_flick && (!want_steps || !have_steps))
                    request_capability(Feature::flick);
                if (want_steps)
                    request_capability(Feature::pixel_steps);
                if (want_guidance)
                    request_capability(Feature::guidance);
                last_capability = now;
            }
            bool need_motion;
            {
                std::lock_guard lock(mutex_);
                need_motion = settings_.direction.enabled && !settings_.humanization.uses_timed();
            }
            if (need_motion != last_direction && !shutdown_deadline) {
                motion_tracker.reset();
                if (need_motion && probe == Probe::selected_v1 && !upgrade_token) {
                    next_upgrade_probe = now;
                    upgrade_backoff = upgrade_backoff_min_ns;
                }
                last_direction = need_motion;
            }
            if (probe == Probe::initial_v3 && now - probe_started >= initial_probe_ns) {
                probe = Probe::selected_v1;
                renewal = 0;
                gate.reset(client);
                upgrade_token = 0;
                upgrade_deadline = 0;
                next_upgrade_probe = now + upgrade_backoff_min_ns;
                upgrade_backoff = upgrade_backoff_min_ns;
            }
            if (probe == Probe::selected_v1 && upgrade_token && now >= upgrade_deadline) {
                upgrade_token = 0;
                upgrade_deadline = 0;
                next_upgrade_probe = now + upgrade_backoff;
                upgrade_backoff = std::min(upgrade_backoff * 2, upgrade_backoff_max_ns);
            }
            if (!shutdown_deadline && now - renewal >= 20'000'000) {
                const auto version = (probe == Probe::initial_v3 || probe == Probe::selected_v3)
                                         ? SubscriptionVersion::v3
                                         : SubscriptionVersion::v1;
                const auto issued_token = ++token;
                auto p = subscribe(client, issued_token, version);
                gate.issue(issued_token, now, version);
                if (!socket.send(p, pi))
                    throw std::runtime_error("Pi subscription send failed");
                renewal = now;
            }
            if (!shutdown_deadline && probe == Probe::selected_v1 && !upgrade_token && next_upgrade_probe &&
                now >= next_upgrade_probe) {
                upgrade_token = ++token;
                auto p = subscribe(client, upgrade_token, SubscriptionVersion::v3);
                gate.issue(upgrade_token, now, SubscriptionVersion::v3);
                if (!socket.send(p, pi))
                    throw std::runtime_error("Pi UPT3 upgrade probe send failed");
                upgrade_deadline = now + upgrade_response_ns;
                next_upgrade_probe = 0;
            }
        }
        Address from;
        int n = 0;
        if (!pi_udp) {
            gate.state = local_mouse ? local_mouse->poll() : makcu_mouse->poll();
            float window;
            {
                std::lock_guard lock(mutex_);
                window = settings_.direction.window_ms;
            }
            motion_tracker.observe(gate.state, now_ns(), window);

        }
        bool proxy_error = false;
        bool protocol_error = false;
        // Progress acknowledgments share this socket with telemetry. Drain a bounded
        // burst before deciding freshness so queued acknowledgments cannot hide a
        // current telemetry packet behind another control-loop wait.
        for (unsigned received = 0; pi_udp && received < 64; ++received) {
            n = socket.receive(bytes, from, 0);
            now = now_ns();
            if (n <= 0)
                break;
            if (from != pi)
                continue;
            if (n >= 4 && !std::memcmp(bytes.data(), "UPH1", 4)) {
                mouse_history::Reply history;
                if (mouse_history::parse_reply(bytes.data(), size_t(n), history) &&
                    history.session == client && history.token == history_token &&
                    now - history_issued <= history_fresh_ns && history.epoch == gate.state.server &&
                    history.generation == gate.state.motion_generation) {
                    const bool same_source = curve_history && history.epoch == curve_history->epoch &&
                                             history.generation == curve_history->generation;
                    if (!same_source || history.end_ms > curve_history->end_ms) {
                        if (!same_source) {
                            if (curve_history)
                                reset_curve();
                            last_curve_end = 0;
                        }
                        curve_history = history;
                        history_received = now;
                    }
                    history_token = 0;
                }
                continue;
            }
            if (n >= 4 && (!std::memcmp(bytes.data(), "UPT1", 4) || !std::memcmp(bytes.data(), "UPT2", 4) ||
                           !std::memcmp(bytes.data(), "UPT3", 4))) {
                const bool wire_v1 = !std::memcmp(bytes.data(), "UPT1", 4);
                const bool wire_v3 = !std::memcmp(bytes.data(), "UPT3", 4);
                auto parsed = parse_telemetry(Bytes(bytes.data(), size_t(n)));
                const bool primary_wire =
                    ((probe == Probe::initial_v3 || probe == Probe::selected_v3) && wire_v3) ||
                    (probe == Probe::selected_v1 && wire_v1);
                const bool optional_upgrade = parsed && probe == Probe::selected_v1 && wire_v3 &&
                                              upgrade_token && parsed->token == upgrade_token &&
                                              now <= upgrade_deadline;
                if (!parsed && primary_wire) {
                    protocol_error = true;
                    std::lock_guard lock(mutex_);
                    ++stats_.telemetry_rejected;
                    stats_.error = "Invalid Pi telemetry protocol";
                    stats_.armed = false;
                    ++epoch_;
                    result_.reset();
                } else if (!parsed || (!primary_wire && !optional_upgrade)) {
                    // UPT2 has incompatible 80-byte layouts with no discriminator. Never
                    // infer which one an unsolicited packet uses. Optional UPT3 upgrades
                    // must echo the one currently outstanding version-bound probe token.
                    std::lock_guard lock(mutex_);
                    ++stats_.telemetry_rejected;
                } else if (!gate.accept(Bytes(bytes.data(), size_t(n)), now)) {
                    std::lock_guard lock(mutex_);
                    ++stats_.telemetry_rejected;
                } else {
                    if (probe == Probe::initial_v3 || optional_upgrade) {
                        probe = Probe::selected_v3;
                        renewal = 0;
                        upgrade_token = 0;
                        upgrade_deadline = 0;
                        next_upgrade_probe = 0;
                        upgrade_backoff = upgrade_backoff_min_ns;
                        motion_tracker.reset();
                    }
                    const bool epoch_changed = injected_.observe_telemetry(gate.state);
                    float window;
                    {
                        std::lock_guard lock(mutex_);
                        window = settings_.direction.window_ms;
                        if (flick_epoch != epoch_ || flick_server != gate.state.server ||
                            flick_generation != gate.state.motion_generation) {
                            flick_button.reset();
                            flick_tap.reset();
                            flick_epoch = epoch_;
                            flick_server = gate.state.server;
                            flick_generation = gate.state.motion_generation;
                        }
                        const auto& flick = settings_.flick;
                        const bool button_activated = flick.mode == AimMode::silent ||
                            (flick.mode == AimMode::flick && flick.require_button);
                        const bool observe_flick = button_activated &&
                            stats_.armed && !stats_.model_loading && !stats_.benchmarking &&
                            !calibration_only_ && !calibration_state_.running && !epoch_changed &&
                            gate.state.ready && wire_v3;
                        if (!observe_flick) {
                            flick_button.reset();
                            flick_tap.reset();
                        } else {
                            const bool held = gate.state.physical & (1u << (flick.button - 1));
                            if (now < flick_ready_at ||
                                (move_request_ && !move_protocol::terminal(move_result_.status))) {
                                // Record a released baseline, but discard any press while blocked.
                                flick_button = held ? std::nullopt : std::optional(false);
                                flick_tap.reset();
                            } else {
                                if (!held && flick_button.value_or(false))
                                    flick_tap = epoch_;
                                if (!held || flick_button)
                                    flick_button = held;
                            }
                        }
                    }
                    telemetry_received = now;
                    motion_tracker.observe(gate.state, now, window);
                    had_input = true;
                    if (epoch_changed) {
                        probe = Probe::initial_v3;
                        probe_started = now;
                        renewal = 0;
                        gate.reset(client);
                        motion_tracker.reset();
                        had_input = false;
                        upgrade_token = 0;
                        upgrade_deadline = 0;
                        next_upgrade_probe = 0;
                        upgrade_backoff = upgrade_backoff_min_ns;
                    }
                }
            } else if (n == int(move_protocol::capability_size) && !std::memcmp(bytes.data(), "UPI1", 4)) {
                move_protocol::Capabilities caps;
                if (move_protocol::parse_capabilities(bytes.data(), size_t(n), caps) &&
                    caps.session == client &&
                    caps.token == capability_tokens[size_t(caps.feature)]) {
                    if (caps.feature == move_protocol::Feature::guidance) {
                        guidance_capabilities = caps;
                        guidance_capabilities_at = now;
                    } else {
                        std::lock_guard lock(mutex_);
                        if (caps.epoch == move_capabilities_.epoch && caps.generation == move_capabilities_.generation)
                            caps.feature = std::max(caps.feature, move_capabilities_.feature);
                        move_capabilities_ = caps;
                        capabilities_at_ = now;
                        cv_.notify_all();
                    }
                }
            } else if (n == int(move_protocol::ack_size) && !std::memcmp(bytes.data(), "UPR1", 4)) {
                move_protocol::Ack a;
                if (move_protocol::parse_ack(bytes.data(), size_t(n), a)) {
                    std::lock_guard lock(mutex_);
                    if (move_request_ && a.session == move_request_->session &&
                        a.command == move_request_->command) {
                        if (a.epoch != move_request_->epoch || a.generation != move_request_->generation) {
                            a.status = move_protocol::Status::EndpointChanged;
                            a.flags |= 1;
                            a.written_ns = move_result_.written_ns;
                        }
                        if (a.status != move_protocol::Status::Busy &&
                            a.status != move_protocol::Status::QueueFull &&
                            (!move_protocol::terminal(move_result_.status) ||
                             move_result_.status == move_protocol::Status::Accepted) &&
                            a.written_ns >= move_result_.written_ns) {
                            if (int64_t(a.out_x) + a.return_x != a.residual_x ||
                                int64_t(a.out_y) + a.return_y != a.residual_y ||
                                std::abs(int64_t(a.out_x)) > std::abs(int64_t(move_request_->dx)) ||
                                std::abs(int64_t(a.out_y)) > std::abs(int64_t(move_request_->dy)) ||
                                (a.status == move_protocol::Status::Completed &&
                                 (a.out_x != move_request_->dx || a.out_y != move_request_->dy ||
                                  (move_request_->stays_at_target() ? a.return_x || a.return_y || (a.flags & 6)
                                                                   : a.residual_x || a.residual_y) ||
                                  (a.flags & 1) ||
                                  (move_request_->button && (a.flags & 6) != 6)))) {
                                a.status = move_protocol::Status::Invalid;
                                a.flags |= 1;
                            }
                            if (a.stage != move_result_.stage)
                                move_stage_at_ = now;
                            if (move_protocol::terminal(a.status))
                                move_completed_at_ = now;
                            move_result_ = a;
                            calibration_state_.action = a;
                            calibration_state_.operation = move_protocol::status_name(a.status);
                            if (move_request_->flick())
                                stats_.flick_status = calibration_state_.operation;
                            cv_.notify_all();
                        }
                    }
                }
            } else if (n >= 4 && !std::memcmp(bytes.data(), "UPA1", 4)) {
                const auto ack = injected_.process_click_ack(Bytes(bytes.data(), size_t(n)), now);
                if (ack == AckResult::protocol_error) {
                    protocol_error = true;
                    std::lock_guard lock(mutex_);
                    ++stats_.telemetry_rejected;
                    stats_.error = "Pi click protocol error";
                    stats_.armed = false;
                    ++epoch_;
                    result_.reset();
                } else if (ack == AckResult::ignored) {
                    std::lock_guard lock(mutex_);
                    ++stats_.telemetry_rejected;
                }
            } else {
                std::string reply(reinterpret_cast<char*>(bytes.data()), size_t(n));
                const bool expected_probe_error =
                    (probe == Probe::initial_v3 || probe == Probe::selected_v1) &&
                    ((reply == "error command" && now - last_capability < 100'000'000) ||
                     reply.find("unknown") != std::string::npos ||
                     reply.find("unsupported") != std::string::npos ||
                     reply.find("invalid command") != std::string::npos);
                if (!(reply == "error command" && last_capability && now - last_capability < 100'000'000) &&
                    !expected_probe_error && (reply == "busy" || reply.rfind("error", 0) == 0)) {
                    {
                        std::lock_guard lock(mutex_);
                        stats_.error = "Pi: " + reply;
                        stats_.armed = false;
                        ++epoch_;
                        result_.reset();
                    }
                    proxy_error = true;
                }
            }
        }
        // Read the cross-thread publication before sampling time. A heartbeat
        // received between these reads must not look newer than our clock.
        const auto seen = sender_seen_.load();
        now = now_ns();
        const bool input_ok = input_fresh(now);
        const bool peer_lost = pi_udp && had_input && was_input_fresh && !input_ok;
        const bool peer_recovered = pi_udp && !was_input_fresh && input_ok;
        const bool sender_ok = local_mouse || (seen && now >= seen && now - seen <= 100'000'000);
        bool have_error = false;
        {
            std::lock_guard lock(mutex_);
            if (!input_ok)
                stats_.pi_ready = false;
            have_error = !stats_.error.empty();
        }
        ReleaseReason next_unsafe = ReleaseReason::none;
        if (have_error || proxy_error || protocol_error)
            next_unsafe = ReleaseReason::pi_error;
        else if (seen && !sender_ok)
            next_unsafe = ReleaseReason::sender_loss;
        else if (pi_udp && had_input && !input_ok)
            next_unsafe = ReleaseReason::stale_telemetry;
        if (!shutdown_deadline && next_unsafe != ReleaseReason::none && next_unsafe != unsafe_reason)
            injected_.release_all(next_unsafe, true);
        if (next_unsafe != ReleaseReason::none) {
            flick_button.reset();
            flick_tap.reset();
        }
        unsafe_reason = next_unsafe;
        if (!shutdown_deadline && peer_lost) {
            // There is no healthy service to preserve now. Return to the short startup
            // probe so a recovering/restarted peer gets an immediate UPT3 opportunity,
            // then fall back to UPT1 again if it is still unavailable.
            probe = Probe::initial_v3;
            probe_started = now;
            renewal = 0;
            gate.reset(client);
            motion_tracker.reset();
            upgrade_token = 0;
            upgrade_deadline = 0;
            next_upgrade_probe = 0;
            upgrade_backoff = upgrade_backoff_min_ns;
        } else if (!shutdown_deadline && peer_recovered && probe == Probe::selected_v1 && !upgrade_token) {
            // A live UPT1 response proves the peer is back. Try UPT3 promptly without
            // clearing the just-restored UPT1 state.
            next_upgrade_probe = now;
            upgrade_backoff = upgrade_backoff_min_ns;
        }
        was_input_fresh = input_ok;

        // Requests and snapshots use the same persistent socket. No state-manager mutex is
        // held across a socket operation, and ReleaseAll requests are always selected first.
        if (pi_udp) {
            auto state = injected_.snapshot();
            bool allow_schedules = false;
            {
                std::lock_guard lock(mutex_);
                allow_schedules = !shutdown_deadline && stats_.armed && sender_ok && input_ok &&
                                  stats_.error.empty() && !proxy_error && !protocol_error;
            }
            if (allow_schedules || state.release_barrier) {
                for (const auto& request : injected_.due_requests(now)) {
                    if (!request.release_all && !allow_schedules)
                        continue;
                    if (!socket.send(request.bytes, pi))
                        throw std::runtime_error("Pi UPC1 v2 request send failed");
                }
            }
            state = injected_.snapshot();
            const bool heartbeat = !state.release_barrier && state.mask && last_snapshot &&
                                   now - last_snapshot >= injected_heartbeat_ns;
            if (injected_snapshot_due(state, have_sent_revision, sent_revision, last_snapshot, now)) {
                const bool release_batch = state.release_snapshot_batches != 0;
                const uint8_t wire_mask = state.wire_mask();
                const int copies = release_batch ? 3 : 1;
                auto start = now_ns();
                for (int i = 0; i < copies; ++i) {
                    auto packet = movement(sequence++, 0, 0, 0, 0, wire_mask);
                    if (!socket.send(packet, pi))
                        throw std::runtime_error("Pi synthetic-button snapshot send failed");
                }
                last_snapshot = now_ns();
                if (release_batch)
                    have_sent_revision = false;
                else {
                    sent_revision = state.revision;
                    have_sent_revision = true;
                }
                injected_.mark_snapshot_sent(state.revision, wire_mask, release_batch);
                {
                    std::lock_guard lock(mutex_);
                    stats_.synthetic_snapshots += uint64_t(copies);
                    if (!wire_mask)
                        stats_.release_snapshots += uint64_t(copies);
                    if (heartbeat)
                        ++stats_.hold_heartbeats;
                    stats_.submit.add(double(last_snapshot - start) / 1e6);
                }
            }
        }

        if (pi_udp && !shutdown_deadline) {
            std::lock_guard lock(mutex_);
            if (move_request_ && !move_protocol::terminal(move_result_.status)) {
                if (move_target_ && move_result_.stage == move_protocol::Stage::Waiting &&
                    cursor_sample_.valid() && cursor_requested_ >= move_stage_at_ &&
                    now - cursor_received_ < 100'000'000) {
                    const double error = std::hypot(cursor_sample_.x - move_target_->first,
                                                    cursor_sample_.y - move_target_->second);
                    move_request_->operation = error <= settings_.calibration.tolerance_px
                                                   ? move_protocol::Operation::Continue
                                                   : move_protocol::Operation::Cancel;
                    if (error > settings_.calibration.tolerance_px)
                        calibration_state_.error = "Target position did not verify; click skipped";
                    move_next_send_ = 0;
                    move_target_.reset();
                }
                if (!input_ok || !sender_ok || have_error || proxy_error || protocol_error) {
                    cancel_move_locked();
                    injected_.release_all(have_error || proxy_error || protocol_error ? ReleaseReason::pi_error
                                          : !sender_ok ? ReleaseReason::sender_loss
                                                       : ReleaseReason::stale_telemetry,
                                          true);
                } else if (now >= move_deadline_) {
                    cancel_move_locked();
                    injected_.release_all(ReleaseReason::manual, true);
                    calibration_state_.error = "Move command timed out";
                } else if (now >= move_next_send_) {
                    auto packet = move_protocol::packet(*move_request_);
                    socket.send({packet.data(), packet.size()}, pi);
                    // The proxy drives all stages. After admission a retry acts as a lease renewal.
                    const bool executing = move_request_->flick() &&
                        move_request_->operation == move_protocol::Operation::Execute &&
                        move_result_.status == move_protocol::Status::Active;
                    move_next_send_ = now + (executing ? 100'000'000 : 20'000'000);
                }
            }
            if (move_origin_ && move_completed_at_) {
                if (cursor_sample_.valid() && cursor_requested_ >= move_completed_at_ &&
                    now - cursor_received_ < 100'000'000) {
                    const double error = std::hypot(cursor_sample_.x - move_origin_->first,
                                                    cursor_sample_.y - move_origin_->second);
                    calibration_state_.operation =
                        std::string(move_protocol::status_name(move_result_.status)) +
                        (error <= settings_.calibration.tolerance_px ? "; return verified"
                                                                     : "; return outside tolerance");
                    move_origin_.reset();
                } else if (now - move_completed_at_ > 1'000'000'000) {
                    calibration_state_.operation += "; return unverified (no feedback)";
                    move_origin_.reset();
                }
            }
        }
        if (shutdown_deadline)
            continue;

        std::lock_guard lock(mutex_);
        auto physical_motion = motion_tracker.estimate(now);
        stats_.motion_available = input_ok && physical_motion.available;
        stats_.mouse_speed = stats_.motion_available ? std::hypot(physical_motion.x, physical_motion.y) : 0;
        bool cursor_ok = true;
#ifdef _WIN32
        if (local_mouse && settings_.cursor_check) {
            CURSORINFO cursor{};
            cursor.cbSize = sizeof(cursor);
            cursor_ok = GetCursorInfo(&cursor) && !(cursor.flags & CURSOR_SHOWING);
        }
#endif
        const bool exclusive =
            calibration_state_.running || (move_request_ && !move_protocol::terminal(move_result_.status));
        const auto aim_mode = settings_.flick.mode;
        const bool use_curve = aim_mode == AimMode::tracking && !calibration_only_ &&
                               !settings_.return_action.enabled && settings_.humanization.uses_abcurves();
        const bool use_guidance = aim_mode == AimMode::tracking && !calibration_only_ &&
                                  !settings_.return_action.enabled && settings_.humanization.uses_guidance();
        const bool guidance_ready = pi_udp && gate.state.kind == Telemetry::Kind::upt3 &&
                                    gate.state.sample_ns &&
                                    guidance_capabilities && guidance_capabilities->ready &&
                                    now - guidance_capabilities_at < 500'000'000 &&
                                    guidance_capabilities->epoch == gate.state.server &&
                                    guidance_capabilities->generation == gate.state.motion_generation;
        const bool use_trajectory = use_curve && settings_.humanization.uses_abcurves_trajectory();
        const bool motion_ok = use_trajectory || use_guidance || settings_.humanization.uses_timed() || !settings_.direction.enabled ||
                               stats_.motion_available;
        const bool use_hand_history = use_curve && pi_udp;
        if (use_hand_history && !curve_worker)
            curve_worker = std::make_unique<AbcurvesWorker>([this] { control_wake_.notify(); });
        AbcurvesWorker::State curve_state;
        if (curve_worker) {
            curve_worker->configure(use_hand_history ? std::string_view(settings_.omni_python)
                                                     : std::string_view{});
            if (use_hand_history)
                curve_state = curve_worker->poll();
        }
        const bool can_request_history = use_hand_history && curve_state.ready && gate.state.has_motion;
        const bool have_history = can_request_history && curve_history &&
                                  curve_history->epoch == gate.state.server &&
                                  curve_history->generation == gate.state.motion_generation &&
                                  now - history_received <= history_fresh_ns;
        stats_.movement_status = !use_curve                   ? ""
                                 : !pi_udp                    ? "ABCurves requires Pi physical report history"
                                 : !curve_state.error.empty() ? curve_state.error
                                 : !curve_state.ready         ? "Loading ABCurves"
                                 : !have_history              ? "Waiting for Pi physical report history"
                                                              : "ABCurves ready";
        if (use_guidance)
            stats_.movement_status = !pi_udp       ? "Guidance and hold requires the Pi UDP mouse backend"
                                     : guidance_ready ? "Guidance and hold ready"
                                                      : "Waiting for Pi USB proxy with guidance support";
        const bool ready = aim_mode == AimMode::tracking && !exclusive && !calibration_only_ &&
                           stats_.armed && !stats_.model_loading && !stats_.benchmarking && !proxy_error &&
                           sender_ok && input_ok && motion_ok && cursor_ok && (!use_guidance || guidance_ready);
        buttons_.update(settings_, gate.state.physical, ready, now);
        stats_.rcs_offset = buttons_.offset;
        stats_.rcs_playing = buttons_.playing;
        stats_.second_radius = buttons_.second_radius;
        if (!use_guidance || !stats_.armed || input_ok) {
            // A pause in video does not end an uninterrupted physical hold.
            const bool engaged = settings_.primary_click || settings_.alternate_click
                                     ? buttons_.activated : activation_held(gate.state.physical, settings_);
            const bool held = use_guidance && stats_.armed && engaged;
            if (held && !guidance_held)
                guidance_engagement = ++token;
            guidance_held = held;
        }
        const bool active = ready && buttons_.activated;
        if (active && can_request_history) {
            if (now >= history_due) {
                const auto query_token = ++token;
                if (socket.send(mouse_history::query(client, query_token), pi)) {
                    history_token = query_token;
                    history_issued = now_ns();
                }
                history_due = now + history_period_ns;
            }
        } else {
            history_due = 0;
            history_token = 0;
            curve_history.reset();
            last_curve_end = 0;
        }
        stats_.pi_ready = input_ok;
        stats_.physical = gate.state.physical;
        if (exclusive) {
            stats_.active = false;
            stats_.status = calibration_state_.running ? calibration_state_.message
                           : move_request_->flick()    ? "Flick: " + calibration_state_.operation
                                                       : "Move and return: " + calibration_state_.operation;
            reset_controller();
            continue;
        }
        if (active != was_active) {
            ++epoch_;
            result_.reset();
            reset_controller();
            was_active = active;
            if (!active && settings_.trigger.enabled)
                injected_.release_all(ReleaseReason::manual, true);
        }
        stats_.active = active;
        if (aim_mode != AimMode::tracking) {
            stats_.assist_strength = 0;
            const bool supported = move_capabilities_.ready && move_capabilities_.flick() &&
                now - capabilities_at_ < 500'000'000 && gate.state.kind == Telemetry::Kind::upt3 &&
                gate.state.server == move_capabilities_.epoch &&
                gate.state.motion_generation == move_capabilities_.generation;
            const bool steps_supported = !settings_.flick.step_px || move_capabilities_.pixel_steps();
            const bool silent = aim_mode == AimMode::silent;
            const bool require_button = silent || settings_.flick.require_button;
            const auto buttons = move_capabilities_.buttons;
            const bool buttons_supported = (!require_button || (buttons & (1u << (settings_.flick.button - 1)))) &&
                                           (!silent || (buttons & 1));
            stats_.status = !stats_.error.empty() ? "Error - stop and restart"
                            : !stats_.armed       ? "Disarmed"
                            : !sender_ok          ? "Waiting for fresh capture"
                            : !input_ok           ? "Waiting for fresh mouse telemetry"
                            : !supported          ? "Waiting for a Pi with timed flick support"
                            : !steps_supported    ? "Waiting for a Pi with flick step support"
                            : !buttons_supported  ? "Select a flick button supported by the Pi mouse"
                            : now < flick_ready_at ? "Flick cooldown"
                            : require_button      ? "Armed - tap the flick button"
                                                  : "Armed - waiting for a target";
            if ((require_button && flick_tap != epoch_) || !stats_.armed || calibration_only_ ||
                stats_.model_loading || stats_.benchmarking || !sender_ok || !input_ok || !supported ||
                !steps_supported || !buttons_supported || have_error || proxy_error || protocol_error ||
                gate.state.physical || now < flick_ready_at)
                continue;
            const auto max_age_ns = int64_t(settings_.max_age_ms) * 1'000'000;
            const auto deadline = result_ && result_->deadline && result_->epoch == epoch_
                ? std::min(result_->deadline, result_->frame->first_ns + max_age_ns) : 0;
            if (now >= deadline) {
                if (require_button)
                    stats_.flick_status = "No fresh detection at activation";
                continue;
            }
            const auto& r = *result_;
            if (!require_button && r.id == last_auto_flick_result)
                continue;
            const auto& h = r.frame->header;
            const auto target = controller.update(r.detections, h.width, h.height, settings_, gate.state,
                                                  now, {}, h.capture_ns, r.colors.get(), true);
            if (!target.target) {
                if (require_button)
                    stats_.flick_status = "No eligible target";
                else
                    last_auto_flick_result = r.id;
                continue;
            }
            // The telemetry snapshot was taken before we received it. This is a conservative
            // proxy-clock deadline and remains valid even if an Execute is delayed or retried.
            const auto remaining = uint64_t(deadline - telemetry_received);
            const auto selected_at = now_ns();
            if (selected_at >= deadline || gate.state.sample_ns > UINT64_MAX - remaining) {
                stats_.flick_status = "Detection expired before submission";
                continue;
            }
            if (!input_fresh(selected_at)) {
                stats_.flick_status = "Mouse telemetry expired before submission";
                continue;
            }
            try {
                submit_target_locked(r, target, silent ? 1 : 0,
                                     silent && settings_.flick.verified_target, now,
                                     gate.state.sample_ns + remaining);
                if (!require_button)
                    last_auto_flick_result = r.id;
                flick_ready_at = now + int64_t(settings_.flick.cooldown_ms) * 1'000'000;
                stats_.flick_status = "Submitting";
                if (preview_.frame && preview_.frame->header.sequence == h.sequence)
                    preview_.correction = target;
            } catch (const std::exception& e) {
                stats_.flick_status = e.what();
            }
            continue;
        }
        stats_.status = !stats_.error.empty() ? "Error - stop and restart"
                        : !sender_ok    ? (settings_.frame_source == "local" ? "Waiting for local capture"
                                                                             : "Waiting for capture sender")
                        : !input_ok     ? (makcu_mouse ? "Waiting for MAKCU serial response"
                                                       : "Waiting for fresh mouse input")
                        : !stats_.armed ? "Disarmed"
                        : use_guidance && !guidance_ready ? stats_.movement_status
                        : !motion_ok    ? "Waiting for cumulative physical motion telemetry (UPT3 required)"
                        : !cursor_ok    ? "Paused - local cursor is visible"
                        : !active && (settings_.primary_click || settings_.alternate_click)
                            ? "Armed - waiting for activation"
                        : !active       ? "Armed - hold activation button"
                                        : "Active - waiting for fresh detection";
        if (!active || epoch_ != last_epoch) {
            stats_.assist_strength = 0;
            reset_controller();
            cancel_auto_trigger(!stats_.armed ||
                                (input_ok && !buttons_.activated));
            last_epoch = epoch_;
        }
        if (active && result_ && (!result_->deadline || now > result_->deadline)) {
            stats_.assist_strength = 0;
            reset_controller();
            cancel_auto_trigger(false);
            stats_.status = "Active - waiting for fresh capture";
        }
        // Measure the same handoff while disarmed. Do not send synthetic movement for the benchmark.
        const auto handoff = now_ns();
        if (result_ && result_->id != timed_result && result_->epoch == epoch_ && result_->deadline) {
            timed_result = result_->id;
            const auto& r = *result_;
            const double pipeline_ms = settings_.frame_source == "local"
                ? double(handoff - r.frame->header.capture_ns) / 1e6
                : clock_.estimated_age_ms(r.frame->header.capture_ns, handoff);
            stats_.prediction_age = {r.capture_to_inference_ms, pipeline_ms};
            const double upper = settings_.max_age_ms - double(r.deadline - handoff) / 1e6;
            timing_history_[timing_count_++ % timing_history_.size()] =
                {r.frame->header.capture_ns, stats_.prediction_age, upper};
        }
        if (!active || !result_)
            continue;

        auto submit_correction = [&](int dx, int dy, int64_t deadline, int64_t first_ns) {
            if (!dx && !dy)
                return true;
            // Serialize final gating and send against disarm and configuration changes.
            auto send_at = now_ns();
            if (send_at > deadline || !input_fresh(send_at)) {
                reset_controller();
                ++stats_.stale;
                return false;
            }
            auto state = injected_.snapshot();
            auto packet = movement(sequence++, dx, dy, 0, 0, state.wire_mask());
            const bool submitted = local_mouse   ? local_mouse->send(dx, dy)
                                   : makcu_mouse ? makcu_mouse->send(dx, dy)
                                                 : socket.send(packet, pi);
            if (!submitted) {
                stats_.armed = false;
                stats_.error = local_mouse   ? "Windows blocked local mouse output. Use a normal desktop "
                                               "window at the same privilege level."
                               : makcu_mouse ? "MAKCU serial movement failed. Stop and reconnect the device."
                                             : "Pi command send failed";
                ++epoch_;
                reset_controller();
                injected_.release_all(local_mouse ? ReleaseReason::gpu_error : ReleaseReason::pi_error, true);
                return false;
            }
            auto sent = now_ns();
            ++stats_.sent;
            stats_.submit.add(double(sent - send_at) / 1e6);
            stats_.receiver_total.add(double(sent - first_ns) / 1e6);
            stats_.capture_age.add(double(int64_t(settings_.max_age_ms) * 1'000'000 - (deadline - sent)) /
                                   1e6);
            stats_.status = "Active - correction submitted";
            return true;
        };
        const double steering_angle = settings_.humanization.abcurves_angle_deg;
        auto service_curve = [&] {
            const auto at = now_ns();
            if (!curve_state.ready || !have_history) {
                reset_curve();
                return;
            }
            const auto& hand = *curve_history;
            if ((curve_inner && at >= curve_inner->deadline) ||
                (steering_sent && steering_sent->mode == CurveMode::directional &&
                 !abcurves_aligned(hand.trace, steering_sent->aim[0], steering_sent->aim[1], steering_angle))) {
                reset_curve();
                return;
            }
            auto send_steering = [&](const CurveFrame& frame, std::array<int, 2> aim,
                                     std::array<int, 2> tangent) {
                const auto send_at = now_ns();
                const auto remaining_ms = (frame.deadline - send_at) / 1'000'000;
                if (remaining_ms <= 0 || !input_fresh(send_at))
                    return false;
                mouse_history::Steering advice;
                advice.session = client;
                advice.token = ++token;
                advice.epoch = hand.epoch;
                advice.generation = hand.generation;
                advice.sample_ms = hand.end_ms;
                advice.expires_ms = hand.end_ms + std::min(uint64_t(remaining_ms),
                                                           mouse_history::steering_lifetime_ms);
                advice.angle_cdeg = uint16_t(std::round(steering_angle * 100));
                advice.mode = frame.mode;
                advice.aim = aim;
                advice.tangent = tangent;
                if (socket.send(mouse_history::packet(advice), pi)) {
                    steering_sent = advice;
                    stats_.status = frame.mode == CurveMode::directional ? "Active - ABCurves steering update sent"
                                                                        : "Active - ABCurves inner-radius steering";
                }
                return true;
            };
            if (curve_plan && (at >= curve_plan->frame.deadline || curve_plan->epoch != hand.epoch ||
                               curve_plan->generation != hand.generation ||
                               hand.end_ms > curve_plan->end_ms + abcurves_max_plan_age_ms))
                curve_plan.reset();
            if (curve_plan && curve_state.reply && curve_state.reply->id == curve_plan->frame.id)
                curve_plan->reply = std::move(curve_state.reply);
            if (curve_plan && curve_plan->reply && hand.end_ms > curve_plan->end_ms) {
                auto completed = std::move(*curve_plan);
                curve_plan.reset();
                const auto elapsed = size_t(hand.end_ms - completed.end_ms);
                const auto [dx, dy] = completed.reply->directions[elapsed];
                const auto& frame = completed.frame;
                const auto tangent = abcurves_wire_direction(dx, dy);
                if (frame.mode == CurveMode::inner) {
                    inner_tangent = CurveTangent{completed.end_ms + abcurves_max_plan_age_ms, tangent};
                } else {
                    const auto aim = abcurves_wire_direction(frame.x, frame.y);
                    if (!abcurves_targetward(aim, tangent) ||
                        !abcurves_aligned(hand.trace, frame.x, frame.y, steering_angle) ||
                        !send_steering(frame, aim, tangent)) {
                        reset_curve();
                        return;
                    }
                }
            }
            if (curve_inner) {
                const auto& frame = *curve_inner;
                const auto aim = abcurves_wire_direction(frame.x, frame.y);
                auto tangent = aim;
                if (inner_tangent && hand.end_ms <= inner_tangent->through_ms &&
                    abcurves_targetward(aim, inner_tangent->direction))
                    tangent = inner_tangent->direction;
                if (!steering_sent || steering_sent->sample_ms != hand.end_ms || steering_sent->aim != aim ||
                    steering_sent->tangent != tangent) {
                    if (!send_steering(frame, aim, tangent)) {
                        reset_curve();
                        return;
                    }
                }
            }
            if (!curve_plan && curve_next && at < curve_next->deadline && hand.end_ms > last_curve_end) {
                const auto frame = *curve_next;
                curve_next.reset();
                const bool engaged = steering_sent && hand.end_ms < steering_sent->expires_ms;
                if (frame.mode == CurveMode::inner && current_hand_direction(hand.trace) == std::array<int, 2>{})
                    return;
                if (frame.mode == CurveMode::directional &&
                    !abcurves_aligned(hand.trace, frame.x, frame.y, steering_angle * (engaged ? 1 : .9))) {
                    reset_curve();
                    return;
                }
                curve_worker->submit({frame.id, frame.x, frame.y, hand.trace});
                curve_plan = CurvePlan{frame, hand.epoch, hand.generation, hand.end_ms, {}};
                last_curve_end = hand.end_ms;
            }
        };
        auto service_trajectory = [&] {
            if (!curve_state.ready || !have_history) {
                reset_curve();
                return;
            }
            const auto at = now_ns();
            const auto& hand = *curve_history;
            if (curve_playback && at >= curve_playback->frame.deadline) {
                curve_playback.reset();
                curve_residual_x = curve_residual_y = 0;
            }
            if (curve_playback && hand.end_ms > curve_playback->at_ms) {
                auto& playing = *curve_playback;
                const auto elapsed = hand.end_ms - playing.at_ms;
                const auto consumed = std::min<uint64_t>(elapsed, playing.path.size() - playing.position_ms);
                const auto to_ms = playing.position_ms + size_t(consumed);
                const auto from_ms = to_ms - size_t(std::min(consumed, abcurves_trajectory_max_step_ms));
                const auto from = abcurves_position(playing.path, from_ms);
                const auto to = abcurves_position(playing.path, to_ms);
                auto quantize = [&](double delta, double& residual, int minimum, int maximum) {
                    const auto cap = settings_.max_step;
                    const auto offset = std::clamp(delta + residual, double(std::max(-cap, minimum)),
                                                   double(std::min(cap, maximum)));
                    const auto counts = int(std::trunc(offset));
                    residual = offset - counts;
                    return counts;
                };
                if (elapsed > abcurves_trajectory_max_step_ms)
                    curve_residual_x = curve_residual_y = 0;
                const auto dx = quantize(to[0] - from[0], curve_residual_x, gate.state.xmin, gate.state.xmax);
                const auto dy = quantize(to[1] - from[1], curve_residual_y, gate.state.ymin, gate.state.ymax);
                playing.position_ms = to_ms;
                playing.at_ms = hand.end_ms;
                if (!submit_correction(dx, dy, playing.frame.deadline, playing.frame.first_ns))
                    return;
                if (to_ms == playing.path.size())
                    curve_playback.reset();
            }
            if (curve_plan && (at >= curve_plan->frame.deadline || curve_plan->epoch != hand.epoch ||
                               curve_plan->generation != hand.generation ||
                               hand.end_ms > curve_plan->end_ms + abcurves_max_trajectory_age_ms))
                curve_plan.reset();
            if (curve_plan && curve_state.reply && curve_state.reply->id == curve_plan->frame.id) {
                const auto& frame = curve_plan->frame;
                auto& points = curve_state.reply->positions;
                const auto elapsed = size_t(hand.end_ms - curve_plan->end_ms);
                const bool stationary = abcurves_stationary(hand.trace);
                const auto begin = abcurves_trajectory_start(points, elapsed, frame.x, frame.y, stationary);
                if (begin < points.size()) {
                    curve_playback = CurvePlayback{frame, std::move(points), hand.end_ms, begin};
                } else if (stationary) {
                    // A flat forecast can leave a still hand stuck on the same target forever.
                    // Feed a bounded targetward step through the usual pacing and quantization.
                    const auto scale = std::max({1., std::abs(frame.x), std::abs(frame.y)});
                    std::vector<std::array<double, 2>> fallback(abcurves_stationary_fallback_ms);
                    for (size_t i = 0; i < fallback.size(); ++i) {
                        const auto progress = double(i + 1) / (double(fallback.size()) * scale);
                        fallback[i] = {frame.x * progress, frame.y * progress};
                    }
                    curve_playback = CurvePlayback{frame, std::move(fallback), hand.end_ms, 0};
                } else {
                    curve_playback.reset();
                }
                curve_plan.reset();
            }
            if (!curve_plan && curve_next && at < curve_next->deadline) {
                const auto frame = *curve_next;
                curve_next.reset();
                curve_worker->submit({frame.id, frame.x, frame.y, hand.trace, true});
                curve_plan = CurvePlan{frame, hand.epoch, hand.generation, hand.end_ms, {}};
            }
        };
        if (result_->id == last_result) {
            if (use_trajectory)
                service_trajectory();
            else if (use_curve)
                service_curve();
            continue;
        }
        auto& r = *result_;
        last_result = r.id;
        if (r.epoch != epoch_ || !r.deadline || now > r.deadline ||
            now - r.frame->first_ns > int64_t(settings_.max_age_ms) * 1'000'000) {
            reset_controller();
            cancel_auto_trigger(false);
            ++stats_.stale;
            continue;
        }
        stats_.control_handoff.add(double(now_ns() - r.completed_ns) / 1e6);
        auto correction =
            controller.update(r.detections, r.frame->header.width, r.frame->header.height, settings_,
                              gate.state, now, physical_motion, r.frame->header.capture_ns, r.colors.get(),
                              false, stats_.prediction_age, buttons_.offset, buttons_.second_radius);
        stats_.assist_strength = correction.strength;
        stats_.reacquiring_target = correction.reacquiring;
        if (preview_.frame && preview_.frame->header.sequence == r.frame->header.sequence)
            preview_.correction = correction;
        if (!correction.target) {
            reset_curve();
            reset_guidance();
            cancel_auto_trigger();
            stats_.status = correction.reacquiring ? "Active - looking for the current target" : "Active - no target";
            continue;
        }
        if (settings_.return_action.enabled) {
            if (!action_latched_) {
                try {
                    submit_target_locked(r, correction, settings_.return_action.button,
                                         settings_.return_action.verified_target, now);
                    action_latched_ = true;
                    stats_.armed = false;
                    stats_.active = false;
                } catch (const std::exception& e) {
                    stats_.trigger_status = e.what();
                }
            }
            continue;
        }
        stats_.trigger_status = settings_.trigger.enabled ? "Waiting for crosshair dwell" : "Off";
        if (settings_.trigger.enabled) {
            const auto injection = injected_.metrics();
            if (!injection.pending_clicks)
                auto_command = 0;
            const auto state = injected_.snapshot();
            const bool supported =
                pi_udp && injection.has_upt3 && injection.endpoint_poll_us && !state.release_barrier;
            const bool occupied = injection.pending_clicks || ((gate.state.physical | state.mask) &
                                                               (1u << (settings_.trigger.button - 1)));
            if (!supported) {
                trigger.suspend();
                stats_.trigger_status = "Needs Pi UPT3 click support";
            } else if (trigger.update(correction, r.frame->header.width, r.frame->header.height, settings_,
                                      now, !occupied, r.colors.get())) {
                const auto send_at = now_ns();
                if (send_at <= r.deadline && input_fresh(send_at)) {
                    try {
                        auto_command = injected_.click(
                            settings_.trigger.button, 1,
                            std::chrono::microseconds(std::max<uint32_t>(settings_.trigger.press_ms * 1000u,
                                                                         injection.endpoint_poll_us)),
                            std::chrono::microseconds(0));
                        ++stats_.auto_triggered;
                        stats_.trigger_status = "Click submitted";
                    } catch (const std::exception& e) {
                        stats_.trigger_status = e.what();
                        trigger.reset();
                    }
                }
            } else if (occupied)
                stats_.trigger_status = "Waiting for button or pending click";
        } else
            cancel_auto_trigger();
        if (use_guidance) {
            const auto sent_at = now_ns();
            const auto remaining = std::min({r.deadline - sent_at,
                                             r.frame->first_ns + int64_t(settings_.max_age_ms) * 1'000'000 - sent_at,
                                             int64_t(mouse_guidance::lifetime_ns)});
            if (!correction.guidance || remaining <= 0 || !input_fresh(sent_at)) {
                reset_guidance();
                continue;
            }
            mouse_guidance::Plan plan;
            plan.session = client;
            plan.token = ++token;
            plan.epoch = gate.state.server;
            plan.generation = gate.state.motion_generation;
            plan.engagement = guidance_engagement;
            // The Pi sample preceded its receipt here. Translating from that pair keeps the deadline conservative.
            const auto offset = uint64_t(sent_at - telemetry_received + remaining);
            if (gate.state.sample_ns > UINT64_MAX - offset) {
                reset_guidance();
                continue;
            }
            plan.expires_ns = gate.state.sample_ns + offset;
            if (!settings_.constant_tracking && !buttons_.primary.latched && !buttons_.alternate.latched) {
                plan.activation = uint8_t(1u << (settings_.activation_button - 1));
                if (settings_.secondary_button)
                    plan.activation |= uint8_t(1u << (settings_.secondary_button - 1));
            }
            plan.advice = *correction.guidance;
            if (socket.send(mouse_guidance::packet(plan), pi)) {
                guidance_sent = plan;
                stats_.status = "Active - Guidance and hold";
            }
            continue;
        }
        if (!use_curve) {
            submit_correction(correction.dx, correction.dy, r.deadline, r.frame->first_ns);
            continue;
        }
        if (!correction.curve_target || !have_history) {
            reset_curve();
            continue;
        }
        const auto& goal = *correction.curve_target;
        const auto first_ns = r.frame->first_ns;
        const auto deadline = std::min(r.deadline, first_ns + int64_t(settings_.max_age_ms) * 1'000'000);
        if (use_trajectory) {
            const auto goal_changed_side = [&](const CurveFrame& frame) {
                return goal.x * frame.x + goal.y * frame.y <= 0;
            };
            if (goal.new_target || (curve_playback && goal_changed_side(curve_playback->frame)) ||
                (curve_plan && goal_changed_side(curve_plan->frame)))
                reset_curve();
            curve_next = CurveFrame{r.id, deadline, first_ns, goal.x, goal.y, CurveMode::directional};
            service_trajectory();
        } else {
            const auto rx = settings_.reference_x < 0 ? r.frame->header.width * .5 : settings_.reference_x;
            const auto ry = settings_.reference_y < 0 ? r.frame->header.height * .5 : settings_.reference_y;
            const auto distance = std::hypot(correction.aim_x - rx - buttons_.offset.x,
                                             correction.aim_y - ry - buttons_.offset.y);
            if (settings_.gain_x <= 0 || settings_.gain_y <= 0 ||
                distance > settings_.humanization.abcurves_range_px ||
                (!goal.inner && !abcurves_aligned(curve_history->trace, goal.x, goal.y, steering_angle))) {
                reset_curve();
                continue;
            }
            const auto mode = !goal.inner                   ? CurveMode::directional
                              : goal.x == 0 && goal.y == 0 ? CurveMode::hold
                                                          : CurveMode::inner;
            if (goal.new_target || bool(curve_inner) != goal.inner || (curve_inner && curve_inner->mode != mode))
                reset_curve();
            const CurveFrame frame{r.id, deadline, first_ns, goal.x, goal.y, mode};
            if (goal.inner)
                curve_inner = frame;
            if (mode != CurveMode::hold)
                curve_next = frame;
            service_curve();
        }
    }
}
void App::export_metrics(const std::string& path) const {
    auto s = stats();
    std::ofstream f(path);
    if (!f)
        throw std::runtime_error("Cannot write metrics");
    f << "stage,samples,p50_ms,p95_ms,p99_ms\n";
    for (auto pair : {std::pair{"reassembly", &s.reassembly},
                      {"inference_to_control", &s.control_handoff},
                      {"copies_preprocess", &s.upload},
                      {"inference", &s.inference},
                      {"postprocess", &s.postprocess},
                      {"command_submission", &s.submit},
                      {"receiver_to_submission", &s.receiver_total},
                      {"capture_age_upper_at_submission", &s.capture_age},
                      {"capture_to_detection_upper", &s.capture_to_detection}}) {
        const auto [p50, p95, p99] = pair.second->percentiles();
        f << pair.first << ',' << pair.second->count << ',' << p50 << ',' << p95 << ',' << p99 << '\n';
    }
    const double detection_seconds = double(s.last_detection_ns - s.first_detection_ns) / 1e9;
    const double detection_fps = detection_seconds > 0 ? double(s.detection_frames - 1) / detection_seconds : 0;
    f << "# detection_frames," << s.detection_frames << "\n# detection_seconds," << detection_seconds
      << "\n# detection_fps," << detection_fps << "\n# capture_width," << s.width
      << "\n# capture_height," << s.height << '\n';
    f << "# backend," << s.backend << "\n# frame_memory," << s.frame_memory << "\n# frames," << s.inferred
      << "\n# sent," << s.sent << "\n# synthetic_snapshots," << s.synthetic_snapshots
      << "\n# release_snapshots," << s.release_snapshots << "\n# hold_heartbeats," << s.hold_heartbeats
      << "\n# persistent_injected_mask," << unsigned(s.injection.persistent_mask)
      << "\n# pending_click_commands," << s.injection.pending_clicks
      << "\n# click_commands_submitted_locally," << s.injection.click_submitted
      << "\n# click_commands_accepted_by_pi," << s.injection.click_accepted
      << "\n# click_commands_completed_by_usb_writer," << s.injection.click_completed
      << "\n# click_commands_rejected_before_acceptance," << s.injection.click_rejected_before_acceptance
      << "\n# accepted_click_commands_cancelled_or_failed," << s.injection.click_accepted_failed
      << "\n# click_request_retries," << s.injection.click_retries << "\n# click_ack_timeouts,"
      << s.injection.click_timeouts << "\n# click_queue_full_backpressure_events,"
      << s.injection.click_queue_full << "\n# click_server_epoch_resets," << s.injection.click_epoch_resets
      << "\n# release_all_retries," << s.injection.release_retries
      << "\n# release_all_terminal_cancellations_superseded," << s.injection.release_superseded
      << "\n# last_release_reason," << s.injection.last_release_reason << "\n# last_release_all_state,"
      << s.injection.last_release_all_state << "\n# pi_applied_persistent_mask,"
      << unsigned(s.injection.pi_applied_persistent_mask) << "\n# pi_scheduled_click_mask,"
      << unsigned(s.injection.pi_scheduled_mask) << "\n# pi_accepted_click_total,"
      << s.injection.pi_accepted_click_total << "\n# pi_completed_click_total,"
      << s.injection.pi_completed_click_total << "\n# pi_active_sequences," << s.injection.pi_active_sequences
      << "\n# pi_queued_sequences," << s.injection.pi_queued_sequences << "\n# pi_output_queue_depth,"
      << s.injection.pi_output_queue_depth << "\n# pi_pending_synthetic_depth,"
      << s.injection.pi_pending_synthetic_depth << "\n# pi_physical_reports_received,"
      << s.injection.pi_physical_reports_received << "\n# pi_physical_reports_submitted,"
      << s.injection.pi_physical_reports_submitted << "\n# pi_superseded_synthetic_movement,"
      << s.injection.pi_superseded_synthetic << "\n# pi_usb_writer_failures,"
      << s.injection.pi_writer_failures << "\n# superseded," << s.replaced << "\n# stale," << s.stale
      << "\n# incomplete_expired," << s.network.expired << "\n# incomplete_evicted," << s.network.evicted
      << "\n# incomplete_skipped," << s.network.partial_skipped
      << "\n# invalid_packets," << s.network.invalid << "\n# oversized_datagrams," << s.network.oversized
      << "\n# duplicate_packets," << s.network.duplicates << "\n# pool_drops," << s.network.pool_drops
      << "\n# host_frame_pool_mib,28\n# gpu_free_at_start_mib," << s.gpu_free_mib << "\n# gpu_total_mib,"
      << s.gpu_total_mib << '\n';
    for (const auto& command : s.injection.commands)
        f << "# command," << command.id << ','
          << (command.operation == ClickOperation::release_all ? "ReleaseAll" : "Schedule") << ','
          << unsigned(command.button) << ',' << local_command_state_name(command.state) << ','
          << command.requested_clicks << ',' << command.accepted_clicks << ',' << command.completed_clicks
          << '\n';
}
} // namespace receiver
