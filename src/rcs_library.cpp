#include "receiver/rcs_library.hpp"
#include "receiver/preferences.hpp"
#include <algorithm>
#include <cctype>
namespace receiver {
namespace fs = std::filesystem;
void RcsLibrary::add(RcsPattern p, const fs::path& file) {
    if (p.name.find_first_not_of(" \t\r\n") == std::string::npos)
        throw std::runtime_error("Missing pattern name");
    auto name = p.name;
    if (!entries_.try_emplace(name, Entry{std::move(p), file}).second)
        throw std::runtime_error("Duplicate pattern name: " + name);
}
void RcsLibrary::warn(const fs::path& file, const std::exception& e) {
    if (warning_.empty())
        warning_ = "Skipped " + file.filename().string() + ": " + e.what();
}
void RcsLibrary::refresh() {
    entries_.clear();
    warning_.clear();
    const auto dir = root_ / "rcs";
    std::vector<fs::path> paths;
    try {
        fs::create_directories(dir);
        for (const auto& f : fs::directory_iterator(dir)) {
            auto ext = f.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return char(std::tolower(c)); });
            std::error_code ec;
            if (ext == ".json" && fs::is_regular_file(f.symlink_status(ec)))
                paths.push_back(f.path());
        }
    } catch (const std::exception& e) {
        warn(dir, e);
    }
    // Deterministic priority for duplicate display names. A broken file never hides the rest.
    std::sort(paths.begin(), paths.end());
    for (auto& path : paths) {
        try {
            add(read_pattern(read_json_file(path)), path);
        } catch (const std::exception& e) {
            warn(path, e);
        }
    }
    const auto legacy = root_ / "rcs.json";
    try {
        if (!fs::exists(legacy))
            return;
        auto old = read_json_file(legacy);
        if (!old.is_object())
            throw std::runtime_error("Invalid library");
        for (auto& item : old.items()) {
            try {
                auto p = read_pattern(item.value());
                if (p.name != item.key())
                    throw std::runtime_error("Name mismatch");
                add(std::move(p), legacy);
            } catch (const std::exception& e) {
                warn(legacy, e);
            }
        }
    } catch (const std::exception& e) {
        warn(legacy, e);
    }
}
void RcsLibrary::restore(RcsPattern& selected) const {
    auto it = entries_.find(selected.name);
    if (it != entries_.end())
        selected = it->second.pattern;
}
void RcsLibrary::save(const RcsPattern& p, const std::string& original, bool rename) {
    if (p.name.find_first_not_of(" \t\r\n") == std::string::npos || p.points.empty())
        throw std::runtime_error("Name the pattern and add a point first.");
    auto data = pattern_json(p);
    if (original != p.name && contains(p.name))
        throw std::runtime_error("Name already in use.");
    fs::path file;
    if ((original == p.name || rename) && contains(original))
        file = entries_.at(original).file;
    if (file.empty()) {
        // A display name is never interpreted as a user-supplied path.
        std::string stem = "pattern-";
        for (unsigned char ch : p.name)
            stem += std::isalnum(ch) || ch == '-' || ch == '_' ? char(ch) : '_';
        const auto dir = root_ / "rcs";
        fs::create_directories(dir);
        file = dir / (stem + ".json");
        for (int n = 2; fs::exists(file); ++n)
            file = dir / (stem + "-" + std::to_string(n) + ".json");
    }
    if (file == root_ / "rcs.json") {
        auto old = read_json_file(file);
        old.erase(original);
        old[p.name] = data;
        write_json_atomic(old, file);
    } else
        write_json_atomic(data, file);
    if (rename)
        entries_.erase(original);
    entries_[p.name] = {p, file};
}
void RcsLibrary::erase(const std::string& name) {
    const auto& file = entries_.at(name).file;
    if (file == root_ / "rcs.json") {
        auto old = read_json_file(file);
        old.erase(name);
        write_json_atomic(old, file);
    } else
        fs::remove(file);
    entries_.erase(name);
}
} // namespace receiver
