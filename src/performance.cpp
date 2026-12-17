#include "receiver/performance.hpp"
#include "receiver/model.hpp"
#include <algorithm>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <stdexcept>
namespace receiver {
PredictionReport benchmark_prediction(std::span<const TimingSample> samples, const TrackingSettings& current) {
    // Replay known paths at the actual capture cadence. A single benchmark image
    // cannot provide ground truth for motion, so never score detections from it.
    PredictionReport report;
    std::vector<double> ages;
    for (const auto& sample : samples) {
        if (sample.capture_ns <= 0 || !std::isfinite(sample.age.pipeline_ms) ||
            sample.age.pipeline_ms <= 0)
            return {};
        ages.push_back(sample.age.pipeline_ms);
    }
    if (ages.size() < 16)
        return {};
    std::sort(ages.begin(), ages.end());
    report.frames = ages.size();
    report.median_ms = ages[ages.size() / 2];
    report.p95_ms = ages[size_t(std::ceil(.95 * (ages.size() - 1)))];

    auto score = [&](const TrackingSettings& t) {
        double error = 0;
        for (int path = 0; path < 3; ++path) {
            TargetPredictor predictor;
            auto position = [path](double seconds) {
                if (path == 0)
                    return 240 * seconds;
                if (path == 1)
                    return 45 * std::sin(8 * seconds);
                return 0.; // Still target with detection jitter.
            };
            for (size_t i = 0; i < samples.size(); ++i) {
                const auto& sample = samples[i];
                const double at = double(sample.capture_ns - samples.front().capture_ns) / 1e9;
                const float observed = float(position(at) + .6 * std::sin(2.3 * i));
                const auto estimate = t.prediction
                    ? predictor.update(observed, 0, sample.capture_ns, t, sample.age).first
                    : observed;
                const double horizon = std::max(0., sample.age.pipeline_ms + t.latency_offset_ms);
                error += std::abs(estimate - position(at + horizon / 1000));
            }
        }
        return error / (3 * samples.size());
    };
    auto candidate = current;
    candidate.prediction = false;
    report.baseline_px = report.predicted_px = score(candidate);
    candidate.prediction = true;

    for (int method : {0, 1, 2}) {
        candidate.prediction_method = method;
        for (float smoothing : {5.f, 15.f, 30.f, 60.f, 100.f}) {
            candidate.velocity_smoothing_ms = smoothing;
            for (float scale : {.5f, .75f, 1.f, 1.25f, 1.5f}) {
                candidate.lead_multiplier = scale;
                for (int source : {2, 1}) {
                    candidate.lead_source = source;
                    const double error = score(candidate);
                    if (error < report.predicted_px) {
                        report.predicted_px = error;
                        report.enabled = true;
                        report.source = source;
                        report.method = method;
                        report.multiplier = scale;
                        report.smoothing_ms = smoothing;
                    }
                }
            }
            if (method != 1)
                break;
        }
    }
    return report;
}

void benchmark_setup(BenchmarkReport& report, std::span<const TimingSample> samples, const Settings& s) {
    report.prediction = benchmark_prediction(samples, s.tracking);
    report.recommended_age_ms = 0;
    if (!report.prediction.frames || report.recommended_fps < 1)
        return;

    // Keep one frame of jitter margin over the measured tail. Never loosen
    // the user's expiry limit or tighten it across an unmeasured size change.
    if (report.recommended_size != s.input_size)
        return;
    std::vector<double> ages;
    for (const auto& sample : samples) {
        if (!std::isfinite(sample.upper_ms) || sample.upper_ms <= 0 || sample.upper_ms > s.max_age_ms)
            return;
        ages.push_back(sample.upper_ms);
    }
    std::sort(ages.begin(), ages.end());
    const double tail = ages[size_t(std::ceil(.99 * (ages.size() - 1)))];
    report.recommended_age_ms = std::min(s.max_age_ms, int(std::ceil(tail + 1000. / report.recommended_fps)));
}

void apply_recommendation(Settings& s, const BenchmarkReport& report, Recommendation which) {
    using R = Recommendation;
    auto apply = [which](R row) { return which == R::all || which == row; };
    if (apply(R::resolution) && report.recommended_size) {
        s.auto_size = false;
        s.input_size = report.recommended_size;
    }
    if (apply(R::fps) && report.recommended_size)
        s.inference_fps = report.recommended_fps;
    if (apply(R::frame_age) && report.recommended_age_ms)
        s.max_age_ms = std::min(s.max_age_ms, report.recommended_age_ms);
    const auto& p = report.prediction;
    if (!p.frames)
        return;
    if (apply(R::prediction)) {
        s.tracking.prediction = p.enabled;
        if (p.enabled)
            s.tracking.lead_source = p.source;
    }
    if (!p.enabled)
        return;
    if (apply(R::method))
        s.tracking.prediction_method = p.method;
    if (apply(R::multiplier))
        s.tracking.lead_multiplier = p.multiplier;
    if (p.method == 1 && apply(R::smoothing))
        s.tracking.velocity_smoothing_ms = p.smoothing_ms;
}

void recommend_performance(BenchmarkReport& report, PerformanceGoal goal, int max_age_ms) {
    const BenchmarkSample* fastest = nullptr;
    const BenchmarkSample* lowest_latency = nullptr;
    for (const auto& s : report.samples) {
        if (!s.frames || !s.error.empty() || !(s.fps > 0))
            continue;
        if (!fastest || s.fps > fastest->fps)
            fastest = &s;
        if (std::isfinite(s.p95_ms) && s.p95_ms >= 0 &&
            (!lowest_latency || s.p95_ms < lowest_latency->p95_ms))
            lowest_latency = &s;
    }
    if (!fastest)
        throw std::runtime_error("No model size completed a benchmark");
    if (goal == PerformanceGoal::fastest) {
        if (!lowest_latency)
            throw std::runtime_error("No benchmark produced a valid latency measurement");
        report.recommended_size = lowest_latency->size;
        report.recommended_fps = 0; // Process the freshest available frame without pacing delays.
        return;
    }
    auto chosen = fastest;
    for (const auto& s : report.samples) {
        if (!s.frames || !s.error.empty() || s.fps <= 0)
            continue;
        if (goal == PerformanceGoal::balanced && s.fps >= fastest->fps * .7 && s.p95_ms < max_age_ms * .5 &&
            s.size > chosen->size)
            chosen = &s;
        if (goal == PerformanceGoal::efficient && s.size < chosen->size)
            chosen = &s;
    }
    report.recommended_size = chosen->size;
    double cap = chosen->fps * .8;
    if (goal == PerformanceGoal::efficient)
        cap = std::min(cap, 60.);
    report.recommended_fps = std::clamp(int(std::floor(std::min(cap, 240.))), 1, 240);
}
BenchmarkReport benchmark_model(const Settings& original, const Frame& source, const BackendFactory& factory,
                                PerformanceGoal goal, const BackendProgress& progress,
                                const BackendCancel& cancelled, BenchmarkOptions options) {
    if (options.warmup_ms < 0 || options.sample_ms < 1)
        throw std::runtime_error("Invalid benchmark duration");
    // Benchmark backends use the same ordinary input memory as standalone verification.
    std::optional<Frame> heap_copy;
    if (source.cuda_pinned())
        heap_copy.emplace(source);
    const auto& frame = heap_copy ? *heap_copy : source;
    auto info = inspect_model(original);
    std::vector<int> sizes =
        info.fixed_size ? std::vector<int>{info.fixed_size} : std::vector<int>{160, 256, 320, 416, 512, 640};
    auto extension = std::filesystem::path(original.model).extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
    const bool keep_input_size = goal == PerformanceGoal::fastest;
    if (keep_input_size) {
        sizes = {original.input_size};
    } else if (extension == ".engine") {
        // Serialized engines expose their real optimization profiles only after deserialization.
        auto probe = factory(original, progress, cancelled);
        auto supported = probe->supported_sizes();
        if (!supported.empty())
            sizes = std::move(supported);
    }
    BenchmarkReport report;
    for (int size : sizes) {
        if (cancelled && cancelled())
            throw std::runtime_error("Benchmark cancelled");
        BenchmarkSample sample;
        sample.size = size;
        try {
            auto settings = original;
            if (!keep_input_size) {
                settings.input_size = size;
                settings.auto_size = false;
                settings.classes.clear();
                settings.selected_class_names.clear();
            }
            if (progress)
                progress("Preparing " + std::to_string(size) + " pixel model");
            auto backend = factory(settings, progress, cancelled);
            int effective = backend->input_size();
            if (effective && effective != size) {
                if (!keep_input_size)
                    throw std::runtime_error("Model uses a different fixed input size");
                sample.size = effective;
            }
            if (progress)
                progress("Warming " + std::to_string(sample.size) + " pixel model");
            auto warm_end = now_ns() + int64_t(options.warmup_ms) * 1'000'000;
            do {
                if (cancelled && cancelled())
                    throw std::runtime_error("Benchmark cancelled");
                backend->run(frame);
            } while (now_ns() < warm_end);
            if (progress)
                progress("Measuring " + std::to_string(sample.size) + " pixel model");
            std::vector<double> times;
            double total_ms = 0;
            auto start = now_ns(), end = start + int64_t(options.sample_ms) * 1'000'000;
            do {
                if (cancelled && cancelled())
                    throw std::runtime_error("Benchmark cancelled");
                auto begin = now_ns();
                auto output = backend->run(frame);
                decode_yolo(output.output, output.candidates, output.classes, frame.header.width,
                            frame.header.height, sample.size, settings);
                auto elapsed = double(now_ns() - begin) / 1e6;
                total_ms += elapsed;
                ++sample.frames;
                if (times.size() < 100000)
                    times.push_back(elapsed);
            } while (now_ns() < end);
            sample.fps = double(sample.frames) * 1e9 / double(now_ns() - start);
            sample.mean_ms = total_ms / double(sample.frames);
            std::sort(times.begin(), times.end());
            sample.p95_ms = times[size_t(std::ceil(.95 * (times.size() - 1)))];
        } catch (const std::exception& e) {
            if (cancelled && cancelled())
                throw;
            sample.error = e.what();
        }
        report.samples.push_back(std::move(sample));
    }
    recommend_performance(report, goal, original.max_age_ms);
    return report;
}
} // namespace receiver
