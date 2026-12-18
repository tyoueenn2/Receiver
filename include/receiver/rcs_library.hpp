#pragma once
#include "rcs.hpp"
#include <filesystem>
#include <map>

namespace receiver {
// GUI-owned. The tracking thread sees only the selected settings snapshot.
class RcsLibrary {
    std::filesystem::path root_;
    struct Entry {
        RcsPattern pattern;
        std::filesystem::path file;
    };
    std::map<std::string, Entry> entries_;
    std::string warning_;
    void add(RcsPattern pattern, const std::filesystem::path& file);
    void warn(const std::filesystem::path& file, const std::exception& error);

  public:
    explicit RcsLibrary(std::filesystem::path root = "user-settings") : root_(std::move(root)) {}
    void refresh();
    void restore(RcsPattern& selected) const;
    const auto& entries() const {
        return entries_;
    }
    bool contains(const std::string& name) const {
        return entries_.contains(name);
    }
    const std::string& warning() const {
        return warning_;
    }
    void save(const RcsPattern& pattern, const std::string& original, bool rename);
    void erase(const std::string& name);
};
} // namespace receiver
