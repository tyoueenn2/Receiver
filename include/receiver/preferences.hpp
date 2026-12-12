#pragma once
#include "model.hpp"
#include "model_bundle.hpp"
#include <filesystem>
#include <future>
#include <optional>
namespace receiver {
nlohmann::json settings_json(const Settings& settings);
Settings settings_from_json(const nlohmann::json& value);
nlohmann::json read_json_file(const std::filesystem::path& path);
void write_json_atomic(const nlohmann::json& value, const std::filesystem::path& path);
struct LibraryEntry {
    std::filesystem::path path;
    std::string name;
    bool model = false;
    std::optional<ModelBundle> bundle;
};
struct SessionPreset {
    std::string name;
    Settings settings;
    bool practice = false;
};
class Preferences {
    std::filesystem::path root_;
    nlohmann::json models_ = nlohmann::json::object();
    nlohmann::json setup_ = nlohmann::json::object();
    std::optional<nlohmann::json> session_setup_;
    std::vector<std::filesystem::path> model_dirs_{"models"}, profile_dirs_{"profiles"};
    static std::string key(const std::string& model);

  public:
    Settings current;
    std::string profile;
    explicit Preferences(std::filesystem::path root = "user-settings") : root_(std::move(root)) {}
    void load();
    std::filesystem::path setup_path() const {
        return root_ / "setup.json";
    }
    Settings apply_setup(const Settings& settings) const;
    void use_session_setup(const Settings& settings);
    void clear_session_setup() { session_setup_.reset(); }
    std::vector<SessionPreset> session_presets() const;
    std::optional<SessionPreset> last_session() const;
    void save_last_session(const SessionPreset& session) const;
    void save_session_preset(const SessionPreset& preset, bool replace = false) const;
    void remove_session_preset(const std::string& name) const;
    Settings reload_setup(const Settings& settings);
    Settings connect_pi(const Settings& settings, const std::string& ip, uint16_t port);
    Settings connect_makcu(const Settings& settings, const std::string& port);
    Settings connect_sender(const Settings& settings, const std::string& ip);
    Settings load_profile(const std::string& path) const;
    void save(const Settings& settings, const std::string& profile_path,
              const std::vector<std::string>& names = {});
    Settings select_model(const Settings& base, const std::string& path) const;
    void add_directory(const std::filesystem::path& directory, bool model);
    std::vector<LibraryEntry> library() const;
    std::future<std::vector<LibraryEntry>> scan_library_async() const;
};
} // namespace receiver
