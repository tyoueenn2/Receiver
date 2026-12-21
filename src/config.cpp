#include "receiver/control.hpp"
#include "receiver/preferences.hpp"
#include "receiver/network.hpp"
#include "receiver/stream_rate.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif
namespace receiver {
using nlohmann::json;
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(RcsPoint, x, y, delay_ms)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(RcsPattern, name, media, first, last, interval, origin_x,
                                                origin_y, shift_x, shift_y, scale, points)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(RcsSettings, pattern, enabled, click, smooth, loop, preview,
                                                button, return_ms, strength_x, strength_y, speed, background_key)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(CalibrationRecord, version, context, verified, method, label,
                                                xx, xy, yx, yy, error_px, return_error_px, tolerance_px,
                                                max_counts, frame_width, frame_height, display_width,
                                                display_height, display_left, display_top, layout, display,
                                                poll_us)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ReturnActionSettings, enabled, verified_target, button,
                                                settle_ms, press_ms, return_delay_ms)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(FlickSettings, mode, button, duration_ms, max_counts,
                                                cooldown_ms, settle_ms, press_ms, return_delay_ms,
                                                verified_target, step_px, require_button)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ColorSettings, mode, min_h, max_h, min_s, max_s, min_v, max_v,
                                                offset_x, offset_y, preview)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClassPreferenceSettings, class_id, class_name, mode,
                                                max_distance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(TriggerSettings, enabled, spray, button, delay_ms,
                                                interval_ms, press_ms, color_radius, color_tolerance)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(VisualSettings, boxes, fov, confidence, tracers,
                                                tracer_origin, thickness, corner_radius, opacity, font_size,
                                                box_color, fov_color)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(InterfaceSettings, always_on_top, model_switch,
                                                model_switch_key, accent, stream_guard)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(CollectionSettings, enabled, auto_label, interval_ms,
                                                directory, mode, replay_seconds)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(HumanizationSettings, enabled, path, curve, duration_ms,
                                                exponent, adaptive_distance, jitter, jitter_interval_ms,
                                                noise, noise_period_ms, ema_enabled, ema_alpha,
                                                abcurves_range_px, abcurves_inner_px, abcurves_angle_deg,
                                                minimum_jerk_ms, approach_strength, hold_strength, timed_strength)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(TrackingSettings, prediction, dynamic_fov, prediction_method,
                                                fov_button, lead_ms, lead_multiplier, velocity_smoothing_ms,
                                                max_lead, sticky_distance, held_radius, lead_source, latency_offset_ms, fov_click)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(DirectionSettings, enabled, mode, strength, slow_strength,
                                                slow_speed, window_ms, left_strength, right_strength)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
    Settings, version, bind_ip, sender_ip, pi_ip, model, metadata, frame_port, pi_port, input_size,
    confidence, nms_iou, fov_radius, reference_x, reference_y, classes, highest_confidence, persistence,
    preview, persistence_iou, aim_x, aim_y, offset_x, offset_y, gain_x, gain_y, smoothing_ms, deadzone,
    max_step, activation_button, max_age_ms, humanization, direction, tracking, mouse_backend, makcu_port,
    secondary_button, inference_backend, omni_python, omni_source, omni_device, omni_worker,
    selected_class_names, inference_fps, tensorrt_pipeline, auto_size, constant_tracking, cursor_check,
    trigger, visual, ui, collection, frame_source, capture_output, class_preference, color, calibration,
    return_action, flick, sender_fps, primary_click, alternate_click, rcs, sender_format)
json pattern_json(const RcsPattern& p) {
    validate_pattern(p);
    return json(p);
}
RcsPattern read_pattern(const json& data) {
    auto p = data.get<RcsPattern>();
    validate_pattern(p);
    if (p.points.empty())
        throw std::runtime_error("Pattern contains no points");
    return p;
}
void validate(const Settings& s) {
    validate_calibration(s.calibration);
    const auto& r = s.rcs;
    validate_pattern(r.pattern);
    if (r.button < 1 || r.button > (s.mouse_backend ? 5 : 8) ||
        r.return_ms < 0 || r.return_ms > 5000 || !(r.speed >= .1f && r.speed <= 5) ||
        !(std::abs(r.strength_x) <= 5 && std::abs(r.strength_y) <= 5))
        throw std::runtime_error("Invalid RCS settings");
    const auto& ra = s.return_action;
    if (ra.button < 1 || ra.button > 8 || ra.settle_ms < 0 || ra.settle_ms > 1000 || ra.press_ms < 1 ||
        ra.press_ms > 1000 || ra.return_delay_ms < 0 || ra.return_delay_ms > 1000)
        throw std::runtime_error("Move and return timing is invalid");
    const auto& flick = s.flick;
    if (flick.mode < AimMode::tracking || flick.mode > AimMode::silent || flick.button < 1 ||
        flick.button > 8 || (flick.mode == AimMode::silent && flick.button == 1) || flick.duration_ms < 0 ||
        flick.duration_ms > int(move_protocol::max_flick_us / 1000) || flick.max_counts < 1 ||
        flick.max_counts > 32767 || flick.cooldown_ms < 0 || flick.cooldown_ms > 5000 ||
        flick.settle_ms < 0 || flick.settle_ms > 1000 || flick.press_ms < 1 || flick.press_ms > 1000 ||
        flick.return_delay_ms < 0 || flick.return_delay_ms > 1000 || flick.step_px < 0 ||
        flick.step_px > FlickSettings::max_step_px)
        throw std::runtime_error("Invalid flick activation, timing, or count limit");
    if (flick.mode != AimMode::tracking && s.mouse_backend != 0)
        throw std::runtime_error("Flick Aim and Silent Aim require Pi UDP output");
    if (s.frame_source != "udp" && s.frame_source != "local")
        throw std::runtime_error("Frame source must be udp or local");
    if (s.capture_output < 0 || s.capture_output > 1024)
        throw std::runtime_error("Capture display index must be 0..1024");
    auto range = [](float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
    const auto& color = s.color;
    if (color.mode < 0 || color.mode > 2 || !range(color.min_h, 0, 360) || !range(color.max_h, 0, 360) ||
        !range(color.min_s, 0, 100) || !range(color.max_s, color.min_s, 100) || !range(color.min_v, 0, 100) ||
        !range(color.max_v, color.min_v, 100) || !range(color.offset_x, -1024, 1024) ||
        !range(color.offset_y, -1024, 1024))
        throw std::runtime_error("HSV needs hue 0..360, ordered saturation/value 0..100, and valid offsets");
    const auto& preference = s.class_preference;
    if (preference.class_id < -1 || preference.class_id > 9999 || preference.class_name.size() > 1024 ||
        preference.mode < 0 || preference.mode > 1 || !range(preference.max_distance, 0, 1024))
        throw std::runtime_error("Class preference needs a valid class, type, and 0..1024 pixel distance");
    const auto& v = s.visual;
    const auto& a = s.trigger;
    if (a.button < 1 || a.button > 8 || a.delay_ms < 0 || a.delay_ms > 5000 || a.interval_ms < 10 ||
        a.interval_ms > 5000 || a.press_ms < 1 || a.press_ms > 1000)
        throw std::runtime_error("Auto trigger timing or button is invalid");
    if (a.color_radius < 1 || a.color_radius > 1024 || a.color_tolerance < 0 ||
        a.color_tolerance > a.color_radius)
        throw std::runtime_error("Color trigger needs a 1..1024 pixel radius and tolerance from 0 to radius");
    if (v.tracer_origin < 0 || v.tracer_origin > 2 || !range(v.thickness, 1, 6) ||
        !range(v.corner_radius, 0, 30) || !range(v.opacity, .1f, 1) || !range(v.font_size, 10, 32))
        throw std::runtime_error("Preview appearance is invalid");
    for (const auto& color : {v.box_color, v.fov_color, s.ui.accent})
        for (float c : color)
            if (!range(c, 0, 1))
                throw std::runtime_error("Colors must contain values from 0 to 1");
    if (s.ui.model_switch_key < 8 || s.ui.model_switch_key > 254 || s.ui.model_switch_key == 46 ||
        s.ui.model_switch_key == 81 || s.ui.model_switch_key == 69)
        throw std::runtime_error("Model switch key must not conflict with Delete or Q/E navigation");
    if (s.collection.interval_ms < 100 || s.collection.interval_ms > 60000 ||
        s.collection.directory.empty() || s.collection.directory.size() > 1024)
        throw std::runtime_error("Collection needs an output directory and a 100..60000 ms interval");
    if (s.collection.mode < CollectionMode::interval || s.collection.mode > CollectionMode::manual ||
        s.collection.replay_seconds < 1 || s.collection.replay_seconds > 12)
        throw std::runtime_error("Choose a valid capture mode and a replay length from 1 to 12 seconds");
    if (s.inference_fps < 0 || s.inference_fps > 1000 || s.selected_class_names.size() > 10000)
        throw std::runtime_error("Inference FPS must be 0..1000");
    if (s.version != 1)
        throw std::runtime_error("Unsupported profile version");
    if (s.inference_backend != "auto" && s.inference_backend != "tensorrt" &&
        s.inference_backend != "yolo_omni")
        throw std::runtime_error("Detection backend must be auto, tensorrt, or yolo_omni");
    if (s.omni_python.empty() || s.omni_worker.empty() ||
        (s.omni_device != "cpu" && s.omni_device != "cuda:0"))
        throw std::runtime_error("YOLO-Omni needs a Python executable, worker, and cpu or cuda:0 device");
    if (s.frame_port < 1 || s.frame_port > 65535 || s.pi_port < 1 || s.pi_port > 65535)
        throw std::runtime_error("Ports must be 1..65535");
    if (s.input_size < 32 || s.input_size > 1024 || s.input_size % 32)
        throw std::runtime_error("Model input must be 32..1024 in multiples of 32");
    if (s.sender_format < 0 || s.sender_format > 4)
        throw std::runtime_error("Sender format must be 0..4");
    if (s.sender_fps < 0 || s.sender_fps > stream_rate::max_fps)
        throw std::runtime_error("Sender FPS cap must be 0..1000");
    if (!range(s.confidence, 0, 1) || !range(s.nms_iou, 0, 1) || !range(s.persistence_iou, .01f, 1) ||
        !range(s.fov_radius, 0, 2048) || !range(s.reference_x, -1, 1024) || !range(s.reference_y, -1, 1024) ||
        !range(s.aim_x, 0, 1) || !range(s.aim_y, 0, 1) || !range(s.offset_x, -1024, 1024) ||
        !range(s.offset_y, -1024, 1024) || !range(s.gain_x, 0, 10) || !range(s.gain_y, 0, 10) ||
        !range(s.smoothing_ms, 0, 1000) || !range(s.deadzone, 0, 1024) || s.max_step < 1 ||
        s.max_step > 32767 || s.activation_button < 1 || s.activation_button > 8 || s.max_age_ms < 1 ||
        s.max_age_ms > 250)
        throw std::runtime_error("Profile contains invalid control settings");
    for (int c : s.classes)
        if (c < 0 || c > 9999)
            throw std::runtime_error("Invalid class ID");
    const auto& h = s.humanization;
    const auto& d = s.direction;
    const auto& t = s.tracking;
    if (s.mouse_backend < 0 || s.mouse_backend > 2 || s.secondary_button < 0 || s.secondary_button > 8 ||
        t.prediction_method < 0 || t.prediction_method > 2 || t.fov_button < 1 || t.fov_button > 8 ||
        t.lead_source < 0 || t.lead_source > 2 || !range(t.latency_offset_ms, -100, 100) ||
        !range(t.lead_ms, 0, 300) || !range(t.lead_multiplier, 0, 5) ||
        !range(t.velocity_smoothing_ms, 1, 200) || !range(t.max_lead, 0, 500) ||
        !range(t.sticky_distance, 0, 500) || !range(t.held_radius, 1, 2048) || !range(h.ema_alpha, .01f, 1))
        throw std::runtime_error("Tracking or mouse-backend settings are outside their allowed range");
    if (s.makcu_port.size() > 256 ||
        s.makcu_port.find_first_of(std::string("\0\r\n", 3)) != std::string::npos)
        throw std::runtime_error("Invalid MAKCU serial port name");
    if (s.mouse_backend == 2) {
        if (s.makcu_port.empty())
            throw std::runtime_error("Choose the MAKCU serial port (for example COM3 or /dev/ttyACM0)");
        if (s.activation_button > 5 || s.secondary_button > 5 || s.tracking.fov_button > 5)
            throw std::runtime_error("MAKCU supports physical mouse buttons 1..5");
        if (s.direction.enabled && !h.uses_timed())
            throw std::runtime_error(
                "MAKCU does not report physical motion totals; turn direction assistance off");
    }
    if (h.path < 0 || h.path > HumanizationSettings::timed_path || !range(h.timed_strength, 0, 100) || !range(h.curve, 0, 1) ||
        !range(h.approach_strength, 0, mouse_guidance::max_approach) ||
        !range(h.hold_strength, 0, mouse_guidance::max_hold) ||
        !range(h.duration_ms, 10, 1000) ||
        !range(h.minimum_jerk_ms, HumanizationSettings::minimum_jerk_min_ms,
               HumanizationSettings::minimum_jerk_max_ms) ||
        !range(h.exponent, 1, 5) || !range(h.adaptive_distance, 1, 1024) || !range(h.jitter, 0, 20) ||
        !range(h.jitter_interval_ms, 8, 250) || !range(h.noise, 0, 20) || !range(h.noise_period_ms, 10, 1000) ||
        !range(h.abcurves_range_px, 1, 512) ||
        !range(h.abcurves_inner_px, 0, h.abcurves_range_px - 1) || !range(h.abcurves_angle_deg, .5f, 90))
        throw std::runtime_error("Humanization settings are outside their allowed range");
    if (d.mode < 0 || d.mode > 2 || !range(d.strength, 0, 1) || !range(d.slow_strength, 0, 2) ||
        !range(d.slow_speed, 1, 2000) || !range(d.window_ms, 5, 100) || !range(d.left_strength, 0, 2) ||
        !range(d.right_strength, 0, 2))
        throw std::runtime_error("Direction assistance settings are outside their allowed range");
}
json settings_json(const Settings& s) {
    return json(s);
}
Settings settings_from_json(const json& j) {
    auto s = j.get<Settings>();
    // Existing profiles explicitly chose a size before automatic sizing existed.
    if (!j.contains("auto_size") && j.contains("input_size"))
        s.auto_size = false;
    if (const auto h = j.find("humanization"); h != j.end() && !h->contains("abcurves_inner_px"))
        s.humanization.abcurves_inner_px = std::min(s.humanization.abcurves_inner_px,
                                                   std::max(0.f, s.humanization.abcurves_range_px - 1));
    validate(s);
    return s;
}
json read_json_file(const std::filesystem::path& path) {
    constexpr size_t max_size = 8 * 1024 * 1024;
#ifdef _WIN32
    // Unlike the CRT's ifstream, this permits replacement while a reader owns the
    // old file. Each handle still reads one complete version of an atomic save.
    struct File {
        HANDLE handle;
        ~File() {
            if (handle != INVALID_HANDLE_VALUE)
                CloseHandle(handle);
        }
    } file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (file.handle == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot open settings file: " + path.string());
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.handle, &size) || size.QuadPart < 0 || uint64_t(size.QuadPart) > max_size)
        throw std::runtime_error("Invalid or oversized settings file");
    std::string content(size_t(size.QuadPart), '\0');
    size_t offset = 0;
    while (offset < content.size()) {
        DWORD bytes = 0;
        if (!ReadFile(file.handle, content.data() + offset, DWORD(content.size() - offset), &bytes,
                      nullptr) ||
            !bytes)
            throw std::runtime_error("Failed reading settings file");
        offset += bytes;
    }
#else
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
        throw std::runtime_error("Cannot open settings file: " + path.string());
    auto size = f.tellg();
    if (size < 0 || uint64_t(size) > max_size)
        throw std::runtime_error("Invalid or oversized settings file");
    std::string content(size_t(size), '\0');
    f.seekg(0);
    if (!f.read(content.data(), std::streamsize(content.size())))
        throw std::runtime_error("Failed reading settings file");
#endif
    return json::parse(content);
}
Settings load_settings(const std::string& path) {
    return settings_from_json(read_json_file(path));
}
void write_json_atomic(const json& value, const std::filesystem::path& path) {
    auto temp = path;
    temp += "." + std::to_string(random_id()) + ".tmp";
    try {
        {
            std::ofstream f(temp);
            if (!f)
                throw std::runtime_error("Cannot write profile");
            f << value.dump(2) << '\n';
            f.flush();
            if (!f)
                throw std::runtime_error("Failed writing profile");
        }
#ifdef _WIN32
        // MoveFileEx rejects an open destination even when readers share DELETE.
        // POSIX replacement leaves those handles on the old, complete version and
        // immediately makes the new version available to subsequent readers.
        const auto destination = std::filesystem::absolute(path).native();
        const auto info_size = sizeof(FILE_RENAME_INFO) + destination.size() * sizeof(wchar_t);
        auto storage = std::make_unique<std::byte[]>(info_size);
        auto* info = reinterpret_cast<FILE_RENAME_INFO*>(storage.get());
        info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
        info->FileNameLength = DWORD(destination.size() * sizeof(wchar_t));
        std::memcpy(info->FileName, destination.data(), info->FileNameLength);
        bool posix = true;
        DWORD error = ERROR_SUCCESS;
        for (int attempt = 0; attempt < 40; ++attempt) {
            if (posix) {
                HANDLE handle =
                    CreateFileW(temp.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (handle == INVALID_HANDLE_VALUE) {
                    error = GetLastError();
                } else {
                    const bool replaced =
                        SetFileInformationByHandle(handle, FileRenameInfoEx, info, DWORD(info_size)) != FALSE;
                    error = replaced ? ERROR_SUCCESS : GetLastError();
                    CloseHandle(handle);
                }
                // Older Windows/file systems may not support the extended rename.
                if (error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_SUPPORTED ||
                    error == ERROR_INVALID_FUNCTION)
                    posix = false;
            }
            if (!posix) {
                const bool replaced =
                    MoveFileExW(temp.c_str(), path.c_str(),
                                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
                error = replaced ? ERROR_SUCCESS : GetLastError();
            }
            if (error == ERROR_SUCCESS)
                return;
            if (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        throw std::runtime_error("Cannot replace settings file (Windows error " + std::to_string(error) +
                                 ")");
#else
        std::filesystem::rename(temp, path);
#endif
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove(temp, ignored);
        throw;
    }
}
void save_settings(const Settings& s, const std::string& path) {
    validate(s);
    write_json_atomic(settings_json(s), path);
}
} // namespace receiver
