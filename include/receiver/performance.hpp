#pragma once
#include "backend.hpp"
#include <optional>
namespace receiver {
enum class PerformanceGoal { fastest, balanced, efficient };
struct BenchmarkSample {
    int size = 0;
    uint64_t frames = 0;
    double fps = 0, mean_ms = 0, p95_ms = 0;
    std::string error;
};
struct TimingSample {
    int64_t capture_ns;
    PredictionTiming age;
    double upper_ms = 0;
};
struct PredictionReport {
    size_t frames = 0;
    double median_ms = 0, p95_ms = 0, baseline_px = 0, predicted_px = 0;
    bool enabled = false;
    int method = 0, source = 2;
    float multiplier = 1, smoothing_ms = 40;
};
struct BenchmarkReport {
    std::vector<BenchmarkSample> samples;
    int recommended_size = 0, recommended_fps = 0;
    PredictionReport prediction;
    int recommended_age_ms = 0;
};
struct StreamSample {
    int cap = 0;
    double video_fps = 0, detection_fps = 0;
    std::optional<double> p95_ms;
    uint64_t incomplete = 0, completed = 0;
    int format = 0;
    double loss() const {
        return completed + incomplete ? double(incomplete) / double(completed + incomplete) : 1.;
    }
};
struct StreamReport {
    bool running = false;
    std::vector<StreamSample> samples;
    std::optional<int> recommended_cap;
    int recommended_format = 0;
    std::string message;
};
enum class Recommendation { resolution, fps, frame_age, prediction, method, multiplier, smoothing, all };
void benchmark_setup(BenchmarkReport&, std::span<const TimingSample>, const Settings&);
void apply_recommendation(Settings&, const BenchmarkReport&, Recommendation);
PredictionReport benchmark_prediction(std::span<const TimingSample>, const TrackingSettings&);
struct BenchmarkOptions {
    int warmup_ms = 500, sample_ms = 1500;
};
BenchmarkReport benchmark_model(const Settings&, const Frame&, const BackendFactory&, PerformanceGoal,
                                const BackendProgress& = {}, const BackendCancel& = {},
                                BenchmarkOptions = {});
void recommend_performance(BenchmarkReport&, PerformanceGoal, int max_age_ms);
} // namespace receiver
