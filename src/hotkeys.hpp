#pragma once
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// Include after remote_shortcuts.hpp. Bindings stay local; only action IDs cross the wire.
namespace shortcuts {
using remote_shortcuts::Action;
// Local only. Never sent to Sender or accepted by the remote action parser.
inline constexpr Action toggle_rcs = static_cast<Action>(255);
struct Chord {
    int mods, key;
    bool operator==(const Chord&) const = default;
};
struct Row { Action action; const char* name; Chord initial; };
// Modifier bits match Win32 MOD_ALT, MOD_CONTROL and MOD_SHIFT.
inline constexpr Row rows[] = {
    {Action::disarm, "Disarm", {3, 0x79}}, {Action::arm, "Arm", {3, 'A'}},
    {Action::show_preview, "Show preview", {3, 'V'}}, {Action::hide_preview, "Hide preview", {3, 'H'}},
    {Action::show_status, "Open status", {3, 'U'}}, {Action::capture, "Capture / replay", {3, 'C'}},
    {Action::previous_page, "Previous page", {3, 'Q'}}, {Action::next_page, "Next page", {3, 'E'}},
    {Action::next_model, "Next model", {3, 220}},
    {toggle_rcs, "Toggle RCS", {3, 0}}
};
inline constexpr size_t rcs_index = std::size(rows)-1;
inline constexpr size_t model_index = rcs_index-1;
static_assert(rows[model_index].action == Action::next_model && rows[rcs_index].action == toggle_rcs);
inline constexpr int masks[] = {3, 6, 5, 7};
inline constexpr const char* modifiers[] = {"Ctrl+Alt", "Ctrl+Shift", "Alt+Shift", "Ctrl+Alt+Shift"};
inline const std::vector<int> keys = [] {
    std::vector<int> result{0};
    for (int k = 'A'; k <= 'Z'; ++k) result.push_back(k);
    for (int k = '0'; k <= '9'; ++k) result.push_back(k);
    for (int k = 112; k <= 122; ++k) result.push_back(k);
    result.push_back(220);
    return result;
}();
inline std::string label(int key) {
    if (!key) return "Off";
    if (key == 220) return "\\";
    if (key >= 112) return "F" + std::to_string(key - 111);
    return std::string(1, char(key));
}
using Map = std::array<Chord, std::size(rows)>;
inline Map defaults() {
    Map map{};
    for (size_t i = 0; i < map.size(); ++i) map[i] = rows[i].initial;
    return map;
}
inline std::string describe(Chord chord) {
    if (!chord.key) return "Off";
    for (size_t i = 0; i < std::size(masks); ++i)
        if (chord.mods == masks[i]) return std::string(modifiers[i]) + "+" + label(chord.key);
    return "Invalid";
}
inline bool has_plain_key(Action action) {
    return action == Action::previous_page || action == Action::next_page || action == Action::next_model;
}
inline bool supported_mods(int mods) {
    return std::find(std::begin(masks), std::end(masks), mods) != std::end(masks);
}
inline std::string validate(const Map& map, bool plain_keys = true) {
    for (size_t i = 0; i < map.size(); ++i) {
        auto c = map[i];
        if (std::find(keys.begin(), keys.end(), c.key) == keys.end() ||
            !supported_mods(c.mods))
            return "Unsupported shortcut.";
        if (!c.key) continue;
        for (size_t j = 0; j < i; ++j) {
            if (map[j] == c)
                return describe(c) + " is assigned to both " + rows[j].name + " and " + rows[i].name + ".";
            if (plain_keys && map[j].key == c.key && has_plain_key(rows[i].action) && has_plain_key(rows[j].action))
                return label(c.key) + " is shared by " + rows[j].name + " and " + rows[i].name +
                       ". Pick a different key or turn off single-key shortcuts.";
        }
    }
    return {};
}
inline bool load(const std::filesystem::path& path, Map& map, bool& plain_keys) {
    std::ifstream in(path);
    std::string version;
    auto tmp = defaults();
    if (!(in >> version)) return false;
    bool plain = true;
    bool legacy = version != "hotkeys-v3";
    if (!legacy || version == "hotkeys-v2") {
        if (!(in >> plain)) return false;
    } else if (version != "hotkeys-v1") return false;
    for (size_t i = 0; i < tmp.size(); ++i) {
        if (legacy && i == rcs_index && (in >> std::ws).eof()) break;
        int id;
        if (!(in >> id >> tmp[i].mods >> tmp[i].key) || id != int(rows[i].action)) return false;
    }
    if ((in >> version) || !in.eof() || !validate(tmp, plain).empty()) return false;
    map = tmp;
    plain_keys = plain;
    return true;
}
inline bool save(const std::filesystem::path& path, const Map& map, bool plain_keys = true) {
    if (path.empty() || !validate(map, plain_keys).empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return false;
    auto temp = path;
    temp += ".tmp";
    std::ofstream out(temp, std::ios::trunc);
    out << "hotkeys-v3 " << plain_keys << '\n';
    for (size_t i = 0; i < map.size(); ++i)
        out << int(rows[i].action) << ' ' << map[i].mods << ' ' << map[i].key << '\n';
    out.close();
    if (!out) return false;
    std::filesystem::rename(temp, path, ec);
    return !ec;
}
} // namespace shortcuts
