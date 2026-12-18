#pragma once
#include <string>
#include <vector>
#include <cstdint>
namespace receiver {
struct RcsMedia {
    std::string path;
    int width = 0, height = 0;
    std::vector<double> timestamps;
};
struct RcsClip {
    RcsMedia source;
    int first = 0, last = 0, width = 0, height = 0;
    std::vector<uint8_t> rgb;
    size_t frame_bytes() const {
        return size_t(width) * height * 3;
    }
    double time(int frame) const {
        return source.timestamps.at(frame) - source.timestamps.at(first);
    }
    int frame_at(double ms) const;
};
RcsMedia inspect_media(const std::string& path);
RcsClip decode_clip(RcsMedia media, int first, int last);
} // namespace receiver
