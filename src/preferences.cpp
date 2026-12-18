#include "receiver/preferences.hpp"
#include "receiver/network.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
namespace receiver {
namespace {
// Machine-specific values have one editable home, independent of model/profile snapshots.
template <typename Config, typename Visit> void setup_fields(Config& s, Visit visit) {
    visit("bind_ip", s.bind_ip);
    visit("sender_ip", s.sender_ip);
    visit("pi_ip", s.pi_ip);
    visit("frame_port", s.frame_port);
    visit("pi_port", s.pi_port);
    visit("makcu_port", s.makcu_port);
    visit("omni_python", s.omni_python);
    visit("omni_source", s.omni_source);
    visit("omni_device", s.omni_device);
    visit("omni_worker", s.omni_worker);
}
nlohmann::json setup_values(const Settings& settings) {
    auto result = nlohmann::json::object();
    setup_fields(settings, [&](const char* key, const auto& value) { result[key] = value; });
    return result;
}
nlohmann::json read_setup(const std::filesystem::path& path) {
    try {
        const auto value = read_json_file(path);
        if (!value.is_object())
            throw std::runtime_error("Expected a JSON object");
        auto result = setup_values(Settings{});
        for (const auto& item : value.items()) {
            if (!result.contains(item.key()))
                throw std::runtime_error("Unknown setup setting: " + item.key());
            result[item.key()] = item.value();
        }
        // Reuse the profile's type and range checks for these shared fields.
        settings_from_json(result);
        return result;
    } catch (const std::exception& e) {
        throw std::runtime_error("Cannot load " + path.string() + ": " + e.what());
    }
}
bool valid_preset_name(const std::string& name) {
    return !name.empty() && name.size() <= 64 && name.front() != ' ' && name.back() != ' ' &&
        std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127 || c == '#'; });
}
void write_presets(const std::filesystem::path& path, const std::vector<SessionPreset>& presets) {
    auto values = nlohmann::json::array();
    for (const auto& p : presets)
        values.push_back({{"name", p.name}, {"practice", p.practice}, {"settings", settings_json(p.settings)}});
    std::filesystem::create_directories(path.parent_path());
    write_json_atomic({{"version", 1}, {"presets", std::move(values)}}, path);
}
} // namespace
Settings Preferences::apply_setup(const Settings& settings) const {
    // Discovery calls this every UI frame. Avoid serializing the entire pattern here.
    auto result = settings;
    const auto& setup = session_setup_ ? *session_setup_ : setup_;
    setup_fields(result, [&](const char* key, auto& value) {
        if (auto it = setup.find(key); it != setup.end())
            it->get_to(value);
    });
    validate(result);
    return result;
}
void Preferences::use_session_setup(const Settings& settings) {
    validate(settings);
    session_setup_ = setup_values(settings);
}
std::optional<SessionPreset> Preferences::last_session() const {
    const auto path = root_ / "last-session.json";
    if (!std::filesystem::exists(path))
        return std::nullopt;
    const auto value = read_json_file(path);
    auto name = value.at("preset").get<std::string>();
    if (value.value("version", 0) != 1 || (!name.empty() && !valid_preset_name(name)))
        throw std::runtime_error("Invalid last session");
    auto settings = settings_from_json(value.at("settings"));
    settings.collection.enabled = false;
    return SessionPreset{std::move(name), std::move(settings), false};
}
void Preferences::save_last_session(const SessionPreset& session) const {
    auto settings = session.settings;
    if (!settings.model.empty())
        settings.model = std::filesystem::absolute(settings.model).lexically_normal().string();
    settings.collection.enabled = false;
    validate(settings);
    std::filesystem::create_directories(root_);
    write_json_atomic({{"version", 1}, {"preset", session.name}, {"settings", settings_json(settings)}},
                      root_ / "last-session.json");
}
std::vector<SessionPreset> Preferences::session_presets() const {
    const auto path = root_ / "session-presets.json";
    if (!std::filesystem::exists(path))
        return {};
    const auto json = read_json_file(path);
    const auto& values = json.at("presets");
    if (json.value("version", 0) != 1 || !values.is_array() || values.size() > 24)
        throw std::runtime_error("Invalid session preset list");
    std::vector<SessionPreset> result;
    for (const auto& value : values) {
        const auto name = value.at("name").get<std::string>();
        if (!valid_preset_name(name) ||
            std::any_of(result.begin(), result.end(), [&](const auto& p) { return p.name == name; }))
            throw std::runtime_error("Invalid or duplicate session preset name");
        auto settings = settings_from_json(value.at("settings"));
        settings.collection.enabled = false;
        result.push_back({name, std::move(settings), value.at("practice").get<bool>()});
    }
    return result;
}
void Preferences::save_session_preset(const SessionPreset& preset, bool replace) const {
    if (!valid_preset_name(preset.name))
        throw std::runtime_error("Enter a short preset name without leading spaces or # characters");
    auto saved = preset;
    auto& settings = saved.settings;
    if (!settings.model.empty())
        settings.model = std::filesystem::absolute(settings.model).lexically_normal().string();
    settings.collection.enabled = false;
    validate(settings);
    auto list = session_presets();
    const auto old = std::find_if(list.begin(), list.end(), [&](const auto& p) { return p.name == saved.name; });
    if (old != list.end()) {
        if (!replace)
            throw std::runtime_error("A preset with that name already exists");
        *old = std::move(saved);
    } else {
        if (list.size() >= 24)
            throw std::runtime_error("Remove a preset before saving another");
        list.push_back(std::move(saved));
    }
    write_presets(root_ / "session-presets.json", list);
}
void Preferences::remove_session_preset(const std::string& name) const {
    auto list = session_presets();
    if (std::erase_if(list, [&](const auto& p) { return p.name == name; }))
        write_presets(root_ / "session-presets.json", list);
}
Settings Preferences::load_profile(const std::string& path) const {
    auto value = read_json_file(path);
    value.update(session_setup_ ? *session_setup_ : setup_);
    return settings_from_json(value);
}
Settings Preferences::reload_setup(const Settings& settings) {
    auto next = *this;
    next.setup_ = read_setup(setup_path());
    auto result = next.apply_setup(settings);
    setup_ = std::move(next.setup_);
    return result;
}
Settings Preferences::connect_pi(const Settings& settings, const std::string& ip, uint16_t port) {
    address(ip, port);
    auto next = *this;
    // Read the latest file so connecting a Pi preserves edits made in a text editor.
    next.setup_ = read_setup(setup_path());
    next.setup_["pi_ip"] = ip;
    next.setup_["pi_port"] = port;
    auto connected = settings;
    connected.mouse_backend = 0;
    auto result = next.apply_setup(connected);
    write_json_atomic(next.setup_, setup_path());
    setup_ = std::move(next.setup_);
    return result;
}
Settings Preferences::connect_makcu(const Settings& settings, const std::string& port) {
    if (port.find_first_not_of(" \t\r\n") == std::string::npos)
        throw std::invalid_argument("Enter the MAKCU serial port.");
    auto next = *this;
    next.setup_ = read_setup(setup_path());
    next.setup_["makcu_port"] = port;
    auto connected = settings;
    if (connected.mouse_backend != 2) {
        connected.mouse_backend = 2;
        connected.activation_button = 2;
        connected.secondary_button = 0;
        connected.tracking.fov_button = 1;
        connected.direction.enabled = false;
    }
    auto result = next.apply_setup(connected);
    write_json_atomic(next.setup_, setup_path());
    setup_ = std::move(next.setup_);
    return result;
}
Settings Preferences::connect_sender(const Settings& settings, const std::string& ip) {
    address(ip, 0);
    auto next = *this;
    next.setup_ = read_setup(setup_path());
    next.setup_["sender_ip"] = ip;
    auto result = next.apply_setup(settings);
    write_json_atomic(next.setup_, setup_path());
    setup_ = std::move(next.setup_);
    return result;
}
std::string Preferences::key(const std::string& model) {
    if (model.empty())
        return {};
    std::error_code error;
    auto path = std::filesystem::weakly_canonical(model, error);
    if (error)
        path = std::filesystem::absolute(model).lexically_normal();
    if (auto bundle = bundle_for_model(path))
        path = bundle->directory / "bundle.json";
    auto value = path.generic_string();
#ifdef _WIN32
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
#endif
    return value;
}
void Preferences::add_directory(const std::filesystem::path& directory, bool model) {
    auto normalized = std::filesystem::absolute(directory).lexically_normal();
    auto& dirs = model ? model_dirs_ : profile_dirs_;
    if (dirs.size() < 64 && std::find(dirs.begin(), dirs.end(), normalized) == dirs.end())
        dirs.push_back(normalized);
}
void Preferences::load() {
    auto next = *this;
    next.session_setup_.reset();
    next.setup_ = nlohmann::json::object();
    auto path = root_ / "preferences.json";
    const bool has_preferences = std::filesystem::exists(path);
    const bool has_setup = std::filesystem::exists(setup_path());
    if (has_setup)
        next.setup_ = read_setup(setup_path());
    if (has_preferences) {
        const auto j = read_json_file(path);
        if (j.value("version", 0) != 1)
            throw std::runtime_error("Unsupported preference version");
        auto saved = j.at("settings");
        saved.update(next.setup_);
        auto settings = settings_from_json(saved);
        auto models = j.value("models", nlohmann::json::object());
        if (!models.is_object() || models.size() > 1000)
            throw std::runtime_error("Invalid saved model library");
        for (const auto& value : models.items()) {
            auto model = value.value();
            model.update(next.setup_);
            settings_from_json(model);
        }
        next.current = std::move(settings);
        next.models_ = std::move(models);
        next.profile = j.value("profile", "");
        for (const auto& [field, is_model] :
             {std::pair{"model_directories", true}, {"profile_directories", false}}) {
            if (!j.contains(field))
                continue;
            if (!j[field].is_array() || j[field].size() > 64)
                throw std::runtime_error("Invalid saved library directories");
            for (const auto& directory : j[field])
                next.add_directory(directory.get<std::string>(), is_model);
        }
    }
    if (!has_setup) {
        // The first run migrates the user's existing connections and Python installation.
        next.setup_ = setup_values(next.current);
        std::filesystem::create_directories(root_);
        write_json_atomic(next.setup_, setup_path());
    }
    next.current = next.apply_setup(next.current);
    *this = std::move(next);
}
void Preferences::save(const Settings& settings, const std::string& profile_path,
                       const std::vector<std::string>& names) {
    auto value = settings_json(settings);
    value.update(setup_);
    auto s = settings_from_json(value);
    reconcile_classes(s, names);
    validate(s);
    auto next = *this;
    next.current = s;
    next.profile = profile_path;
    if (!s.model.empty()) {
        auto identity = key(s.model);
        if (!next.models_.contains(identity) && next.models_.size() >= 1000)
            next.models_.erase(next.models_.begin());
        next.models_[identity] = settings_json(s);
        next.add_directory(std::filesystem::absolute(s.model).parent_path(), true);
    }
    if (!next.profile.empty())
        next.add_directory(std::filesystem::absolute(next.profile).parent_path(), false);
    std::filesystem::create_directories(root_);
    std::vector<std::string> model_dirs, profile_dirs;
    for (const auto& d : next.model_dirs_)
        model_dirs.push_back(d.string());
    for (const auto& d : next.profile_dirs_)
        profile_dirs.push_back(d.string());
    write_json_atomic({{"version", 1},
                       {"settings", settings_json(s)},
                       {"profile", next.profile},
                       {"models", next.models_},
                       {"model_directories", model_dirs},
                       {"profile_directories", profile_dirs}},
                      root_ / "preferences.json");
    *this = std::move(next);
}
Settings Preferences::select_model(const Settings& base, const std::string& path) const {
    auto identity = key(path);
    auto s = base;
    if (models_.contains(identity)) {
        auto saved = models_[identity];
        saved.update(setup_);
        s = settings_from_json(saved);
        // Connections and activation are application preferences, not properties of a model.
        s.frame_source = base.frame_source;
        s.capture_output = base.capture_output;
        s.bind_ip = base.bind_ip;
        s.sender_ip = base.sender_ip;
        s.pi_ip = base.pi_ip;
        s.frame_port = base.frame_port;
        s.pi_port = base.pi_port;
        s.mouse_backend = base.mouse_backend;
        s.makcu_port = base.makcu_port;
        s.activation_button = base.activation_button;
        s.secondary_button = base.secondary_button;
        s.flick = base.flick;
        s.preview = base.preview;
        s.ui = base.ui;
        s.visual = base.visual;
        s.collection = base.collection;
        s.cursor_check = base.cursor_check;
        s.constant_tracking = base.constant_tracking;
        s.color = base.color; // Color ranges and target source are application preferences.
        if (s.mouse_backend == 2) {
            s.direction.enabled = false;
            if (s.tracking.fov_button > 5)
                s.tracking.fov_button = base.tracking.fov_button;
        }
    } else {
        s.metadata.clear();
        s.classes.clear();
        s.selected_class_names.clear();
        s.class_preference = {};
        s.inference_backend = "auto";
        s.auto_size = true;
        s.input_size = 320;
        s.inference_fps = 0;
    }
    if (auto bundle = bundle_for_model(path)) {
        std::error_code error;
        if (!models_.contains(identity) || !std::filesystem::equivalent(s.model, path, error)) {
            s.metadata.clear();
            s.inference_backend = "auto";
            const auto size = bundle->find(path)->input_size;
            s.auto_size = size == 0;
            s.input_size = size ? size : bundle->onnx.input_size;
        }
    }
    s.model = path;
    // Header inspection takes place on the inference worker while running.
    return apply_setup(s);
}
std::future<std::vector<LibraryEntry>> Preferences::scan_library_async() const {
    // Directory changes on the UI thread must not race a scan or copy all profile JSON.
    Preferences snapshot;
    snapshot.model_dirs_ = model_dirs_;
    snapshot.profile_dirs_ = profile_dirs_;
    return std::async(std::launch::async, [dirs = std::move(snapshot)] { return dirs.library(); });
}
std::vector<LibraryEntry> Preferences::library() const {
    std::vector<LibraryEntry> result;
    const auto add_bundle = [&](const std::filesystem::path& directory) {
        try {
            if (auto bundle = read_model_bundle(directory)) {
                result.push_back({bundle->preferred().path, bundle->name, true, std::move(bundle)});
                return true;
            }
        } catch (const std::exception&) {
            // Other entries remain available if a bundle is incomplete.
        }
        return false;
    };
    for (const auto& [dirs, is_model] : {std::pair{&model_dirs_, true}, {&profile_dirs_, false}}) {
        for (const auto& directory : *dirs) {
            if (is_model && add_bundle(directory))
                continue;
            if (is_model) {
                std::error_code bundles_error;
                std::filesystem::directory_iterator bundles(directory / "bundles", bundles_error), end;
                while (!bundles_error && bundles != end && result.size() < 5000) {
                    const auto entry = *bundles;
                    bundles.increment(bundles_error);
                    std::error_code type_error;
                    if (entry.is_directory(type_error) && entry.path().filename().string().rfind(".import-", 0) != 0)
                        add_bundle(entry.path());
                }
            }
            std::error_code error;
            std::filesystem::directory_iterator it(
                directory, std::filesystem::directory_options::skip_permission_denied, error),
                end;
            while (!error && it != end && result.size() < 5000) {
                auto entry = *it;
                it.increment(error);
                std::error_code file_error;
                if (!entry.is_regular_file(file_error))
                    continue;
                auto ext = entry.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(),
                               [](unsigned char c) { return char(std::tolower(c)); });
                if (is_model ? ext != ".onnx" && ext != ".engine" && ext != ".pt" : ext != ".json")
                    continue;
                auto file = std::filesystem::absolute(entry.path()).lexically_normal();
                result.push_back({file, file.filename().string(), is_model, {}});
            }
        }
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.path < b.path; });
    result.erase(std::unique(result.begin(), result.end(),
                             [](const auto& a, const auto& b) { return a.path == b.path; }),
                 result.end());
    return result;
}
} // namespace receiver
