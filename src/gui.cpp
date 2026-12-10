#include "receiver/test_hub.hpp"
#include "receiver/app.hpp"
#include "receiver/color.hpp"
#include "receiver/capture.hpp"
#include "receiver/preferences.hpp"
#include "receiver/assist.hpp"
#include "receiver/discovery.hpp"
#include "receiver/video_preview.hpp"
#include "preview_window.hpp"
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <optional>
#include <future>
#include <imgui.h>
#include <sstream>
#include <string_view>
#include <type_traits>
#include <filesystem>
#include <nlohmann/json.hpp>
#ifdef _WIN32
#include "gui_win32.hpp"
#else
#include "gui_sdl.hpp"
#endif
#include "gui_file_dialog.hpp"
#include "remote_shortcuts_ui.hpp"
namespace {
ImFont* title_font = nullptr;
ImFont* label_font = nullptr;
ImFont* detail_font = nullptr;
ImVec4 accent{.19f, .59f, 1.f, 1.f};
constexpr ImVec4 muted{.53f, .59f, .68f, 1.f};
#ifdef _WIN32
constexpr bool windows_desktop = true;
#else
constexpr bool windows_desktop = false;
#endif

enum class SetupStep { video, model, output, shortcuts };

struct PreviewSource {
    bool local;
    int number;
    std::string bind_ip, sender_ip;
    bool operator==(const PreviewSource&) const = default;
};

PreviewSource preview_source(const receiver::Settings& cfg) {
    if (cfg.frame_source == "local")
        return {true, cfg.capture_output, {}, {}};
    return {false, cfg.frame_port, cfg.bind_ip, cfg.sender_ip};
}

enum class Page {
    connections,
    targeting,
    activation,
    profiles,
    movement,
    diagnostics,
    models,
    preferences,
    auto_click,
    preview,
    capture,
    silent_aim
};
struct PageInfo {
    Page page;
    const char* slug;
    const char* label;
    const char* group;
    const char* description;
    const char* keywords;
};
constexpr PageInfo settings_pages[] = {
    {Page::connections, "connections", "Setup", "Session",
     "Preview incoming video or configure a full session.",
     "connections setup file json reload python runtime practice demo network ip address ports raspberry pi "
     "mouse output backend video input local windows capture udp display desktop makcu serial com usb "
     "discover find connect auto connector preview only sender ipv4 guided ready check session presets"},
    {Page::models, "models", "Model", "Session",
     "Load a detection model and choose its speed and input size.",
     "onnx pt engine runtime gpu fps performance benchmark image resolution inference"},
    {Page::preview, "preview", "Preview", "Session",
     "Inspect the received image and customize its detection overlays.",
     "show display visual boxes fov circle confidence labels tracers color opacity border font lines detected "
     "targets search area label text size separate window popout detached"},
    {Page::targeting, "targeting", "Targets", "Controls",
     "Choose what to follow, where to aim, and how to track moving targets.",
     "targeting hsv color hybrid detection confidence class preference preferred head player proximity distance type "
     "fov search radius target lock keep current target match distance reacquire sticky persistence prediction "
     "kalman lead offset crosshair"},
    {Page::activation, "activation", "When it runs", "Controls",
     "Choose when mouse control runs and when it should pause.",
     "activation aim mode aim assist tracking flick aim keybind primary secondary button constant tracking continuous cursor frame age "
     "stop safety maximum"},
    {Page::movement, "movement", "Movement", "Controls",
     "Adjust sensitivity, smoothing, and the path of each mouse correction.",
     "mouse control motion humanization abcurves minimum jerk planning horizon ema gain speed deadzone curve "
     "bezier jitter noise directional direction "
     "aim assist strength maximum correction limits response units counts calibrate calibration"},
    {Page::auto_click, "auto-click", "Triggerbot", "Controls",
     "Click automatically when a selected target stays under the crosshair.",
     "mouse control auto-click auto click trigger spray fire repeat interval delay press duration button hold timing first"},
    {Page::silent_aim, "silent-aim", "Silent Aim", "Controls",
     "Move to a target, click once, and return to the starting position.",
     "mouse control move, click, and return move,click,move snap single shot legacy calibration raspberry pi timing"},
    {Page::profiles, "profiles", "Profiles", "Tools",
     "Save a setup, restore a profile, or import an Aimmy configuration.",
     "saved settings load open file json cfg import export configuration"},
    {Page::capture, "data-capture", "Save images", "Tools",
     "Save received images and optional training labels to a local folder.",
     "data capture dataset collection frames yolo auto label interval directory recording output"},
    {Page::preferences, "app", "App settings", "Tools",
     "Customize this window and its keyboard shortcuts.",
     "preferences theme accent always top stream guard capture exclusion model switch hotkey"},
    {Page::diagnostics, "diagnostics", "Diagnostics", "Tools",
     "Run setup checks and inspect live connection and performance details.",
     "test hub troubleshooting timings latency metrics error reports logs telemetry"},
};

bool is_mouse_page(Page page) {
    return page == Page::activation || page == Page::movement || page == Page::auto_click ||
           page == Page::silent_aim;
}

bool input_string(const char* label, std::string& value) {
    std::array<char, 1024> b{};
    std::snprintf(b.data(), b.size(), "%s", value.c_str());
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    ImGui::SetNextItemWidth(-1);
    const bool edited = ImGui::InputText("##value", b.data(), b.size());
    ImGui::PopID();
    if (edited) {
        value = b.data();
        return true;
    }
    return false;
}
void hint(const char* text) {
    ImGui::PushFont(detail_font);
    ImGui::PushStyleColor(ImGuiCol_Text, muted);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}
void section(const char* title, const char* description = nullptr) {
    ImGui::Spacing();
    ImGui::PushFont(label_font);
    ImGui::PushStyleColor(ImGuiCol_Text, accent);
    ImGui::SeparatorText(title);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    if (description)
        hint(description);
}
ImVec4 video_status_color(receiver::VideoState state) {
    using receiver::VideoState;
    switch (state) {
    case VideoState::live:    return ImVec4(.40f, .89f, .70f, 1.f);
    case VideoState::waiting:
    case VideoState::stale:   return ImVec4(1.f, .78f, .42f, 1.f);
    case VideoState::error:   return ImVec4(1.f, .59f, .54f, 1.f);
    default:                 return muted;
    }
}

void video_badge(receiver::VideoState state) {
    const ImVec4 color = video_status_color(state);
    ImGui::PushFont(label_font);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    const auto p = ImGui::GetCursorScreenPos();
    const float radius = 3.5f;
    ImGui::GetWindowDrawList()->AddCircleFilled(
        ImVec2(p.x + radius, p.y + ImGui::GetTextLineHeight() * .5f), radius,
        ImGui::GetColorU32(color));
    ImGui::Dummy(ImVec2(radius * 2, ImGui::GetTextLineHeight()));
    ImGui::SameLine(0, 7);
    ImGui::TextUnformatted(receiver::video_state_label(state));
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void field_label(const char* label, const char* value = nullptr) {
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x -
                        (value ? ImGui::CalcTextSize(value).x : 0);
    ImGui::PushTextWrapPos(value ? right - 10 : 0);
    ImGui::TextUnformatted(label);
    ImGui::PopTextWrapPos();
    if (value) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(right);
        ImGui::TextColored(accent, "%s", value);
    }
    ImGui::SetNextItemWidth(-1);
}
bool slider_float(const char* label, float* value, float low, float high, const char* format = "%.3f") {
    ImGui::PushID(label);
    char formatted[64];
    std::snprintf(formatted, sizeof(formatted), format, *value);
    field_label(label, formatted);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
    const bool edited = ImGui::SliderFloat("##value", value, low, high, "");
    ImGui::PopStyleVar();
    ImGui::PopID();
    return edited;
}
bool slider_int(const char* label, int* value, int low, int high, const char* format = "%d") {
    ImGui::PushID(label);
    char formatted[64];
    std::snprintf(formatted, sizeof(formatted), format, *value);
    field_label(label, formatted);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
    const bool edited = ImGui::SliderInt("##value", value, low, high, "");
    ImGui::PopStyleVar();
    ImGui::PopID();
    return edited;
}
bool begin_combo(const char* label, const char* value) {
    const std::string id = std::string("##") + label;
    field_label(label);
    return ImGui::BeginCombo(id.c_str(), value);
}
template <typename Items, typename... Args>
bool combo(const char* label, int* value, Items items, Args... args) {
    const bool hidden = label[0] == '#' && label[1] == '#';
    if (!hidden)
        field_label(label);
    else
        ImGui::SetNextItemWidth(-1);
    const std::string id = hidden ? label : std::string("##") + label;
    return ImGui::Combo(id.c_str(), value, items, args...);
}
template <typename Value, typename... Args> bool number_input(const char* label, Value* value, Args... args) {
    field_label(label);
    const std::string id = std::string("##") + label;
    if constexpr (std::is_same_v<Value, int>)
        return ImGui::InputInt(id.c_str(), value, args...);
    else
        return ImGui::InputFloat(id.c_str(), value, args...);
}
bool platform_combo(const char* label, int* value, const char* const* items, int count, int windows_only) {
    bool changed = false;
    if (begin_combo(label, items[*value])) {
        for (int i = 0; i < count; ++i) {
            ImGui::BeginDisabled(!windows_desktop && i == windows_only);
            if (ImGui::Selectable(items[i], *value == i)) {
                *value = i;
                changed = true;
            }
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    return changed;
}
bool setting_columns(const char* id) {
    const int columns = ImGui::GetContentRegionAvail().x >= 580 ? 2 : 1;
    const bool opened = ImGui::BeginTable(id, columns, ImGuiTableFlags_SizingStretchSame);
    if (opened)
        ImGui::TableNextColumn();
    return opened;
}
bool percent_slider(const char* label, float& value) {
    float percent = value * 100;
    if (!slider_float(label, &percent, 0, 100, "%.0f%%"))
        return false;
    value = percent / 100;
    return true;
}
const char* mouse_buttons[] = {"Left mouse button",
                               "Right mouse button",
                               "Middle mouse button",
                               "Side button 1",
                               "Side button 2",
                               "Button 6",
                               "Button 7",
                               "Button 8"};
} // namespace
int run_gui(const std::string& options) {
    bool smoke = options.find("--smoke-test") != std::string::npos;
    bool demo = options.find("--demo") != std::string::npos;
    const bool passive_smoke = smoke && options.find("--test-passive-preview") != std::string::npos;
    const bool guided_smoke = smoke && options.find("--test-guided-setup") != std::string::npos;
    const bool preset_smoke = smoke && options.find("--test-session-preset") != std::string::npos;
    bool passive_selected = passive_smoke || guided_smoke || preset_smoke || (!smoke && !demo);
    bool preset_smoke_clicked = false;
    SetupStep setup_step = guided_smoke ? SetupStep::shortcuts : SetupStep::video;
    std::optional<PreviewSource> running_preview_source, checked_preview_source;
    bool setup_delete_seen = false;
    const bool compact = smoke && options.find("--compact") != std::string::npos;
    GuiBackend gui;
    gui.open(compact, smoke, passive_smoke || guided_smoke);
    const auto window = gui.window;
    FileDialog file_dialog;
    IMGUI_CHECKVERSION();
    auto* main_gui = ImGui::CreateContext();
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    auto* fonts = ImGui::GetIO().Fonts;
#ifdef _WIN32
    fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 16);
    title_font = fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\bahnschrift.ttf", 28);
    label_font = fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeuib.ttf", 15);
    detail_font = fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 14);
#else
    auto linux_font = [&](const char* path, float size) {
        if (std::filesystem::is_regular_file(path))
            return fonts->AddFontFromFileTTF(path, size);
        ImFontConfig config;
        config.SizePixels = size;
        return fonts->AddFontDefault(&config);
    };
    constexpr auto regular_font = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    constexpr auto bold_font = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf";
    linux_font(regular_font, 16);
    title_font = linux_font(bold_font, 28);
    label_font = linux_font(bold_font, 15);
    detail_font = linux_font(regular_font, 14);
#endif
    ImGui::StyleColorsDark();
    auto& style = ImGui::GetStyle();
    style.WindowRounding = 0;
    style.WindowBorderSize = 0;
    style.FrameRounding = 2;
    style.ChildRounding = 3;
    style.PopupRounding = 3;
    style.ScrollbarRounding = 3;
    style.GrabRounding = 8;
    style.GrabMinSize = 12;
    style.ScrollbarSize = 6;
    style.ItemSpacing = ImVec2(12, 7);
    style.ItemInnerSpacing = ImVec2(8, 5);
    style.WindowPadding = ImVec2(24, 20);
    style.FramePadding = ImVec2(10, 4);
    style.CellPadding = ImVec2(12, 5);
    style.SeparatorTextPadding = ImVec2(0, 5);
    style.SeparatorTextBorderSize = 1;
    style.Colors[ImGuiCol_Text] = ImVec4(.88f, .90f, .94f, 1);
    style.Colors[ImGuiCol_TextDisabled] = muted;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(.035f, .05f, .075f, 1);
    style.Colors[ImGuiCol_ChildBg] = ImVec4(.055f, .067f, .09f, 1);
    style.Colors[ImGuiCol_PopupBg] = ImVec4(.07f, .09f, .13f, 1);
    style.Colors[ImGuiCol_Border] = ImVec4(.13f, .18f, .25f, 1);
    style.Colors[ImGuiCol_Separator] = ImVec4(.13f, .18f, .25f, 1);
    style.Colors[ImGuiCol_FrameBg] = ImVec4(.09f, .13f, .19f, 1);
    style.Colors[ImGuiCol_FrameBgHovered] = ImVec4(.12f, .21f, .32f, 1);
    style.Colors[ImGuiCol_FrameBgActive] = ImVec4(.14f, .27f, .41f, 1);
    style.Colors[ImGuiCol_Button] = ImVec4(.10f, .18f, .28f, 1);
    style.Colors[ImGuiCol_ButtonHovered] = ImVec4(.15f, .30f, .46f, 1);
    style.Colors[ImGuiCol_ButtonActive] = ImVec4(.16f, .39f, .65f, 1);
    style.Colors[ImGuiCol_CheckMark] = accent;
    style.Colors[ImGuiCol_SliderGrab] = accent;
    style.Colors[ImGuiCol_SliderGrabActive] = ImVec4(.42f, .73f, 1.f, 1);
    style.Colors[ImGuiCol_Header] = ImVec4(.09f, .15f, .23f, 1);
    style.Colors[ImGuiCol_HeaderHovered] = ImVec4(.12f, .24f, .37f, 1);
    style.Colors[ImGuiCol_HeaderActive] = ImVec4(.14f, .30f, .47f, 1);
    style.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(.23f, .30f, .39f, 1);
    style.Colors[ImGuiCol_NavCursor] = accent;
    gui.initialize_imgui();
    receiver::App app;
    receiver::VideoPreview video_preview;
    receiver::gui::RemoteShortcuts remote;
    receiver::TestHub test_hub;
    receiver::TestOptions test_options;
    test_options.python = receiver::TestHub::find_python();
    std::vector<bool> test_selection(13, false);
    for (int i = 0; i < 8; ++i)
        test_selection[i] = true;
    int selected_test = 0;
    receiver::Settings settings;
    std::vector<receiver::CaptureOutput> capture_displays;
    bool capture_displays_loaded = false;
    bool simulate = false, done = false;
#ifndef RECEIVER_HAS_TENSORRT
    simulate = true;
#endif
    std::vector<std::string> names;
    std::string notice;

    Page page = Page::connections;
    Page mouse_page = Page::activation;
    std::array<char, 128> settings_search{};
    auto go_to = [&](Page destination) {
        page = destination;
        settings_search.fill(0);
    };
    if (smoke) {
        const auto find = options.find("--find=");
        if (find != std::string::npos) {
            auto value = options.substr(find + 7, options.find(' ', find) - (find + 7));
            std::replace(value.begin(), value.end(), '+', ' ');
            std::snprintf(settings_search.data(), settings_search.size(), "%s", value.c_str());
        }
    }
    if (const auto start = options.find("--page="); start != std::string::npos) {
        const auto value = options.substr(start + 7, options.find(' ', start) - (start + 7));
        for (const auto& item : settings_pages)
            if (value == item.slug)
                page = item.page;
        const std::pair<const char*, Page> aliases[] = {
            {"setup", Page::connections}, {"detect", Page::targeting}, {"mouse", Page::activation},
            {"human", Page::movement},    {"saved", Page::profiles},   {"settings", Page::preferences},
            {"hub", Page::diagnostics},   {"targets", Page::targeting}, {"mouse-control", Page::activation},
            {"save-images", Page::capture}, {"app-settings", Page::preferences}, {"triggerbot", Page::auto_click}};
        for (const auto& [name, destination] : aliases)
            if (value == name)
                page = destination;
    }
    if (smoke) {
        auto port = [&](const std::string& key, int current) {
            auto pos = options.find(key);
            return pos == std::string::npos ? current : std::stoi(options.substr(pos + key.size()));
        };
        settings.frame_port = port("--test-frame-port=", settings.frame_port);
        settings.pi_port = port("--test-pi-port=", settings.pi_port);
    }
    std::string profile, error, class_text;
    std::vector<std::string> import_notes;
    bool capture_model_key = false;
    std::array<bool, 256> previous_keys{};
    int last_topmost = -1;
    int last_stream_guard = -1;
    receiver::Preferences preferences;
    struct PresetSession {
        std::string name, profile;
        receiver::Settings before;
        bool practice, guided;
    };
    std::optional<PresetSession> preset_session;
    std::vector<receiver::SessionPreset> presets;
    std::string preset_name;
    bool setup_ready = smoke || demo;
    bool preferences_dirty = false;
    int64_t preferences_changed = 0, library_updated = 0;
    uint64_t model_revision = 0;
    std::string model_draft, model_filter, profile_filter;
    int performance_goal = 1;
    std::vector<receiver::LibraryEntry> library;
    if ((!smoke && !demo) || preset_smoke) {
        try {
            preferences.load();
            setup_ready = true;
            settings = preferences.current;
            profile = preferences.profile;
            if (!settings.model.empty())
                simulate = false;
        } catch (const std::exception& e) {
            error = e.what();
        }
    }
    if ((!smoke && !demo) || preset_smoke) {
        try {
            presets = preferences.session_presets();
        } catch (const std::exception& e) {
            notice = std::string("Session presets could not be loaded: ") + e.what();
        }
    }
    std::unique_ptr<receiver::DiscoveryBeacon> discovery_beacon;
    if (!smoke && !demo && setup_ready) {
        try {
            discovery_beacon = std::make_unique<receiver::DiscoveryBeacon>(settings);
        } catch (const std::exception& e) {
            notice = std::string("Sender discovery unavailable: ") + e.what();
        }
    }
    std::future<std::vector<lan_discovery::Endpoint>> pi_search;
    std::vector<lan_discovery::Endpoint> found_pis;
    model_draft = settings.model;
    std::string sender_draft = settings.sender_ip;
    int guided_mouse_backend = settings.mouse_backend;
    std::string pi_draft = settings.pi_ip;
    std::string makcu_draft = settings.makcu_port;
    std::string sender_feedback;
    bool sender_feedback_error = false;
    auto mark_preferences = [&] {
        preferences_dirty = true;
        preferences_changed = receiver::now_ns();
    };
    auto session_settings = [&](const receiver::Settings& base) {
        auto cfg = preferences.apply_setup(base);
        if (simulate)
            cfg.sender_ip = cfg.pi_ip = "127.0.0.1";
        return cfg;
    };
    auto start_passive = [&] {
        running_preview_source.reset();
        checked_preview_source.reset();
        try {
            auto cfg = preferences.apply_setup(settings);
            if (cfg.frame_source == "local")
                video_preview.start_local(cfg.capture_output);
            else
                video_preview.start_udp(cfg.bind_ip, cfg.frame_port, cfg.sender_ip);
            running_preview_source = preview_source(cfg);
            error.clear();
        } catch (const std::exception& e) {
            error = e.what();
        }
    };
    auto connect_pi = [&](const lan_discovery::Endpoint& endpoint) {
        try {
            settings = preferences.connect_pi(settings, endpoint.ip, endpoint.port);
            simulate = false;
            setup_ready = true;
            guided_mouse_backend = settings.mouse_backend;
            pi_draft = settings.pi_ip;
            mark_preferences();
            found_pis.clear();
            notice = "Pi selected: " + endpoint.ip + ":" + std::to_string(endpoint.port) +
                     ". Saved to setup.json. Start the session to connect.";
            error.clear();
        } catch (const std::exception& e) {
            error = e.what();
        }
    };
    auto open_model = [&](const std::string& path) {
        try {
            if (!preset_session && !settings.model.empty())
                preferences.save(app.status().running ? app.settings() : settings, profile, names);
            auto selected = preferences.select_model(settings, path);
            if (selected.color.mode != 1)
                receiver::select_backend(selected);
            if (app.status().running)
                app.configure(session_settings(selected), true);
            settings = selected;
            model_draft = settings.model;
            preferences.add_directory(std::filesystem::absolute(path).parent_path(), true);
            library_updated = 0;
            names.clear();
            class_text.clear();
            mark_preferences();
            error.clear();
            return true;
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    };
    auto open_profile = [&](const std::string& path) {
        try {
            auto loaded = preferences.load_profile(path);
            if (app.status().running)
                app.arm(false);
            if (app.status().running)
                app.configure(session_settings(loaded));
            settings = loaded;
            profile = path;
            model_draft = settings.model;
            class_text.clear();
            names.clear();
            preferences.add_directory(std::filesystem::absolute(path).parent_path(), false);
            library_updated = 0;
            mark_preferences();
            notice = "Settings loaded. Mouse control is off.";
            error.clear();
        } catch (const std::exception& e) {
            error = e.what();
        }
    };
    auto matches = [](std::string value, std::string query) {
        for (auto& c : value)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        for (auto& c : query)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        return value.find(query) != std::string::npos;
    };
    auto matches_settings = [&](std::string text, const std::string& query) {
        std::istringstream words(query);
        std::string word;
        while (words >> word)
            if (!matches(text, word))
                return false;
        return true;
    };
    std::future<void> operation;
    auto start_session = [&](bool use_simulation) {
        const auto cfg = session_settings(settings);
        names = use_simulation ? std::vector<std::string>{"Example object"} : std::vector<std::string>{};
        model_revision = 0;
        operation = std::async(std::launch::async,
                               [&, cfg, use_simulation] { app.start(cfg, use_simulation); });
    };
    Texture texture;
    Texture inline_texture;
    receiver::gui::PreviewWindow separate_preview;
    bool pending_preview_close = false;
    const auto refresh_setup_drafts = [&] {
        model_draft = settings.model;
        sender_draft = settings.sender_ip;
        pi_draft = settings.pi_ip;
        makcu_draft = settings.makcu_port;
        guided_mouse_backend = settings.mouse_backend;
        class_text.clear();
        names.clear();
    };
    const auto restore_before_preset = [&] {
        if (!preset_session)
            return;
        preferences.clear_session_setup();
        settings = std::move(preset_session->before);
        profile = std::move(preset_session->profile);
        simulate = preset_session->practice;
        passive_selected = preset_session->guided;
        preset_session.reset();
        setup_step = SetupStep::video;
        refresh_setup_drafts();
    };
    const auto launch_preset = [&](const receiver::SessionPreset& preset) {
        try {
            auto cfg = preset.settings;
            if (!windows_desktop && (cfg.frame_source == "local" || cfg.mouse_backend == 1))
                throw std::runtime_error("This preset needs Windows desktop capture or Windows mouse output");
            if (!preset.practice && cfg.color.mode != 1) {
                if (cfg.model.empty() || !std::filesystem::is_regular_file(cfg.model))
                    throw std::runtime_error("The preset's model is missing. Choose a model and update the preset");
                receiver::select_backend(cfg);
            }
            receiver::validate(cfg);
            cfg.collection.enabled = false;
            video_preview.stop();
            inline_texture.clear();
            running_preview_source.reset();
            checked_preview_source.reset();
            preset_session.emplace(PresetSession{preset.name, profile, settings, simulate, passive_selected});
            preferences.use_session_setup(cfg);
            settings = std::move(cfg);
            profile.clear();
            simulate = preset.practice;
            passive_selected = false;
            refresh_setup_drafts();
            go_to(Page::connections);
            // App::start creates a fresh, disarmed session; never carry the preceding armed state.
            start_session(simulate);
            notice.clear();
            error.clear();
        } catch (const std::exception& e) {
            restore_before_preset();
            error = e.what();
        }
    };
    std::array<float, 180> latency{};
    size_t graph = 0;
    constexpr std::array timing_labels{"Build picture", "Wake movement worker", "Prepare image",
                                       "Run model", "Filter results", "Send command",
                                       "Capture to detection upper bound", "Receive to send"};
    std::array<std::array<double, 3>, timing_labels.size()> timings{};
    std::array<uint64_t, timing_labels.size()> timing_counts{};
    int64_t next_timing_refresh = 0;
    auto smoke_started = receiver::now_ns();
    int smoke_exit = 0;
    ImVec2 last_display_size(compact ? 1060.f : 1280.f, compact ? 740.f : 900.f);
    bool saw_waiting = false, saw_live = false, saw_stale = false, drew_passive_frame = false;
    bool saw_sender_mismatch = false;
    if (preset_smoke) {
        if (presets.size() != 1 || !presets.front().practice || presets.front().settings.mouse_backend != 0)
            throw std::runtime_error("Preset smoke test requires one simulated Pi preset");
    } else if (passive_smoke) {
        start_passive();
    } else if (!guided_smoke && (smoke || demo)) {
        simulate = true;
        names = {"Example object"};
        settings.preview = true;
        if (smoke && options.find("--test-preference=global") != std::string::npos)
            settings.class_preference = {0, "Example object", 0, 32};
        if (smoke && options.find("--test-preference=near") != std::string::npos)
            settings.class_preference = {0, "Example object", 1, 32};
        if (smoke && options.find("--test-color=only") != std::string::npos)
            settings.color.mode = 1;
        if (smoke && options.find("--test-color=hybrid") != std::string::npos)
            settings.color.mode = 2;
        app.start(settings, true);
    }
    auto busy = [&]() {
        return operation.valid() && operation.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
    };
    while (!done) {
        auto ui_start = receiver::now_ns();
        if (!gui.poll(separate_preview))
            done = true;
        if (done)
            break;
        if (operation.valid() && !busy()) {
            try {
                operation.get();
                error.clear();
            } catch (const std::exception& e) {
                error = e.what();
            }
            if (preset_session && !app.status().running)
                restore_before_preset();
        }
        auto stats = app.status();
        auto video = video_preview.snapshot();
        auto video_state = video.state();
        if (passive_selected && video_state == receiver::VideoState::live)
            checked_preview_source = running_preview_source;
        else if (video_state == receiver::VideoState::error)
            checked_preview_source.reset();
        if (passive_smoke) {
            saw_waiting |= video_state == receiver::VideoState::waiting;
            saw_live |= video_state == receiver::VideoState::live;
            saw_stale |= video_state == receiver::VideoState::stale;
            saw_sender_mismatch |= video.recent_sender_mismatch();
        }
        if (pi_search.valid() && pi_search.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                found_pis = pi_search.get();
                if (found_pis.size() == 1) {
                    const auto endpoint = found_pis.front();
                    connect_pi(endpoint);
                } else if (found_pis.empty())
                    notice = "No Pi found. Check the proxy is running on the same LAN, its UDP port, "
                             "firewall, and USB_PROXY_PEER setting.";
                else
                    notice = "Several Pi proxies found. Choose one in Setup.";
            } catch (const std::exception& e) {
                error = e.what();
            }
        }
        const auto calibration_status = app.calibration_status();
        static uint64_t calibration_revision = 0;
        if (calibration_status.revision != calibration_revision) {
            calibration_revision = calibration_status.revision;
            settings.calibration = app.settings().calibration;
            mark_preferences();
        }
        if (stats.running && stats.model_revision != model_revision && !stats.model_loading) {
            model_revision = stats.model_revision;
            settings = app.settings();
            model_draft = settings.model;
            names = stats.model_classes;
            class_text.clear();
            for (int id : settings.classes) {
                if (!class_text.empty())
                    class_text += ",";
                class_text += std::to_string(id);
            }
            mark_preferences();
        }
        if (receiver::now_ns() - library_updated > 1'000'000'000) {
            library = preferences.library();
            library_updated = receiver::now_ns();
        }
        if (!simulate && !stats.model_classes.empty())
            names = stats.model_classes;
        auto previous_settings = settings;
        accent = ImVec4(settings.ui.accent[0], settings.ui.accent[1], settings.ui.accent[2], 1);
        style.Colors[ImGuiCol_CheckMark] = style.Colors[ImGuiCol_SliderGrab] =
            style.Colors[ImGuiCol_NavCursor] = accent;
        if (!smoke && last_topmost != int(settings.ui.always_on_top)) {
            gui.set_topmost(settings.ui.always_on_top);
            last_topmost = int(settings.ui.always_on_top);
        }
        if (!smoke && last_stream_guard != int(settings.ui.stream_guard)) {
            if (!gui.set_capture_exclusion(settings.ui.stream_guard))
                error = "Windows could not apply capture exclusion to this window.";
            last_stream_guard = int(settings.ui.stream_guard);
        }
        gui.new_frame();
        auto& io = ImGui::GetIO();
        if (io.DisplaySize.x > 0 && io.DisplaySize.y > 0)
            last_display_size = io.DisplaySize;
        else
            io.DisplaySize = last_display_size; // A minimized main window must not disturb the preview.
        if (guided_smoke) {
            // Inject a real ImGui key event into the hidden GUI; no global keyboard state is touched.
            ImGui::SetMouseCursor(ImGuiMouseCursor_None);
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            io.AddKeyEvent(ImGuiKey_Delete, receiver::now_ns() - smoke_started > 500'000'000);
        }
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Receiver", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings);
        bool changed = false;
        if (separate_preview.close_requested()) {
            separate_preview.close();
            pending_preview_close = true;
        }
        if (pending_preview_close) {
            settings.preview = false;
            changed = !stats.model_loading && !stats.benchmarking;
        }
        if (smoke && options.find("--test-preview-reopen") != std::string::npos &&
            separate_preview.openings() == 1 && !separate_preview.handle() &&
            receiver::now_ns() - smoke_started > 1'800'000'000) {
            settings.preview = true;
            changed = true;
        }
        const auto current_ns = receiver::now_ns();
        const bool receiving = stats.running && stats.video_complete_ns &&
                               current_ns - stats.video_complete_ns < 500'000'000;
        using remote_shortcuts::Action;
        using remote_shortcuts::Outcome;
        const bool session_busy = stats.model_loading || stats.benchmarking || busy();
        const bool output_operation = calibration_status.running || calibration_status.operation_active;
        const bool can_arm = !passive_selected && stats.running && !session_busy && !output_operation &&
            !test_hub.running() && setup_ready && !pi_search.valid() && !stats.calibration_only &&
            receiving && stats.pi_ready && (settings.frame_source == "local" || stats.synchronized);
        auto handle_action = [&](Action action, int64_t remote_deadline = 0) -> Outcome {
            switch (action) {
            case Action::ping:
                return Outcome::applied;
            case Action::arm:
                if (stats.armed) return Outcome::applied;
                if (!can_arm) return Outcome::blocked;
                return app.arm(true, remote_deadline) ? Outcome::applied : Outcome::blocked;
            case Action::disarm:
                app.arm(false);
                return Outcome::applied;
            case Action::show_preview:
                if (passive_selected || (!settings.preview && (session_busy || output_operation)))
                    return Outcome::blocked;
                if (!separate_preview.handle())
                    gui.open_preview(separate_preview, smoke);
                gui.show_preview(separate_preview);
                if (!settings.preview) {
                    settings.preview = true;
                    changed = true;
                    pending_preview_close = false;
                }
                return separate_preview.handle() ? Outcome::applied : Outcome::blocked;
            case Action::hide_preview:
                if (passive_selected) return Outcome::blocked;
                separate_preview.close();
                settings.preview = false;
                changed = true;
                return Outcome::applied;
            case Action::show_status:
                go_to(Page::diagnostics);
                return Outcome::applied;
            case Action::next_model:
                if (passive_selected || !settings.ui.model_switch || session_busy) return Outcome::blocked;
                {
                    std::vector<std::string> models;
                    for (const auto& entry : library)
                        if (entry.model) models.push_back(entry.path.string());
                    if (models.empty()) {
                        notice = "Add a model in Model before using the switch key.";
                        return Outcome::blocked;
                    }
                    const auto current = std::find(models.begin(), models.end(), settings.model);
                    const size_t next =
                        current == models.end() ? 0 : (size_t(current - models.begin()) + 1) % models.size();
                    app.arm(false);
                    return open_model(models[next]) ? Outcome::applied : Outcome::blocked;
                }
            case Action::previous_page:
            case Action::next_page:
                {
                    std::vector<Page> matches;
                    for (const auto& item : settings_pages)
                        if (matches_settings(std::string(item.label) + " " + item.description + " " + item.keywords,
                                             settings_search.data()))
                            matches.push_back(item.page);
                    if (matches.size() < 2) return Outcome::blocked;
                    const auto current = std::find(matches.begin(), matches.end(), page);
                    const size_t step = action == Action::next_page ? 1 : matches.size() - 1;
                    page = current == matches.end() ? matches.front() :
                           matches[(size_t(current - matches.begin()) + step) % matches.size()];
                    return Outcome::applied;
                }
            case Action::test:
                return Outcome::applied;
            case Action::goodbye:
                app.end_shortcut_arm();
                return Outcome::applied;
            }
            return Outcome::blocked;
        };
        auto invoke_action = [&](Action action, int64_t remote_deadline = 0) {
            try {
                const auto result = handle_action(action, remote_deadline);
                stats.armed = app.status().armed;
                return result;
            } catch (const std::exception& e) {
                error = e.what();
                return Outcome::blocked;
            }
        };
        auto shortcut_state = [&] {
            uint8_t flags = app.status().armed ? remote_shortcuts::armed : 0;
            if (!passive_selected && separate_preview.handle()) flags |= remote_shortcuts::preview_shown;
            const auto key = uint8_t(settings.ui.model_switch_key);
            if (settings.ui.model_switch && remote_shortcuts::usable_model_key(key))
                return remote_shortcuts::StateSnapshot{uint8_t(flags | remote_shortcuts::model_key_enabled), key};
            return remote_shortcuts::StateSnapshot{flags, 0};
        };
        if (!smoke && !demo)
            remote.poll([&](Action action, remote_shortcuts::Time expiry) {
                const auto deadline = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    expiry.time_since_epoch()).count();
                if (action != Action::arm && action != Action::disarm && action != Action::goodbye)
                    app.renew_shortcut_arm(deadline);
                return invoke_action(action, deadline);
            }, shortcut_state, [&] { app.end_shortcut_arm(); });
        stats.armed = app.status().armed;
        std::array<bool, 256> pressed{};
        for (int key = 8; key < 255; ++key) {
            const bool down = gui.key_down(key);
            pressed[key] = down && !previous_keys[key];
            previous_keys[key] = down;
        }
        if (!smoke && stats.running && gui.focused() && pressed[0x2E])
            invoke_action(Action::disarm);
        const bool ctrl_alt = gui.key_down(0x11) &&
            (windows_desktop ? gui.key_down(0xA4) && !gui.key_down(0xA5) : gui.key_down(0x12));
        if (!smoke && !capture_model_key && ctrl_alt && (windows_desktop || gui.focused())) {
            for (const auto binding : remote_shortcuts::fixed_bindings)
                if (pressed[binding.key]) {
                    invoke_action(binding.action);
                    break;
                }
            const auto model_key = uint8_t(settings.ui.model_switch_key);
            if (settings.ui.model_switch && remote_shortcuts::usable_model_key(model_key) && pressed[model_key])
                invoke_action(Action::next_model);
        } else if (!smoke && gui.focused() && !ImGui::GetIO().WantTextInput) {
            if (capture_model_key) {
                for (int key = 8; key < 255; ++key)
                    if (pressed[key] && key != 0x10 && key != 0x11 && key != 0x12 &&
                        (key < 0xA0 || key > 0xA5) && key != 0x1B && key != 0x2E &&
                        key != 'Q' && key != 'E') {
                        settings.ui.model_switch_key = key;
                        capture_model_key = false;
                        changed = true;
                        break;
                    }
                if (pressed[0x1B]) capture_model_key = false;
            } else if (pressed['Q'] || pressed['E']) {
                invoke_action(pressed['E'] ? Action::next_page : Action::previous_page);
            } else if (pressed[settings.ui.model_switch_key]) {
                invoke_action(Action::next_model);
            }
        }
        // The header is a plain-language summary. Diagnostic details stay on their own page.
        const bool armed = !passive_selected && stats.running && stats.armed;
        const bool testing_output = !passive_selected && output_operation;
        const char* arm_label = testing_output ? "Mouse test running" : armed ? "Armed" : "Disarmed";
        const char* video_method = settings.frame_source == "local" ? "Local desktop" : "Sender (LAN)";
        const char* mouse_method = passive_selected             ? "Off"
                                 : settings.mouse_backend == 1 ? "Windows mouse"
                                 : settings.mouse_backend == 2 ? "MAKCU"
                                 : simulate                    ? "Simulated mouse" : "Raspberry Pi";
        const char* aim_method = passive_selected ? "Off"
                               : settings.flick.mode == receiver::AimMode::flick  ? "Flick"
                               : settings.flick.mode == receiver::AimMode::silent ? "Silent" : "Tracking";
        const std::string session_summary = std::string("Video: ") + video_method +
            "  |  Mouse: " + mouse_method + "  |  Aim: " + aim_method;
        const float header_left = ImGui::GetCursorPosX();
        const float header_right = header_left + ImGui::GetContentRegionAvail().x;
        const float summary_x = header_right - ImGui::CalcTextSize(arm_label).x -
                                14 - ImGui::CalcTextSize(session_summary.c_str()).x;
        ImGui::PushFont(title_font);
        ImGui::TextUnformatted("Receiver");
        ImGui::PopFont();
        if (!passive_selected) {
            ImGui::SameLine(0, 16);
            hint(simulate ? "Practice mode" : "Live mode");
        }
        const bool summary_top_right = ImGui::GetWindowPos().x + summary_x >= ImGui::GetItemRectMax().x + 16;
        if (summary_top_right)
            ImGui::SameLine();
        ImGui::SetCursorPosX(std::max(header_left, summary_x));
        ImGui::TextColored(armed || testing_output ? ImVec4(1.f, .78f, .42f, 1.f)
                                                    : ImGui::GetStyleColorVec4(ImGuiCol_Text),
                           "%s", arm_label);
        if (summary_x >= header_left) {
            ImGui::SameLine(0, 14);
            ImGui::TextUnformatted(session_summary.c_str());
        } else {
            ImGui::TextWrapped("%s", session_summary.c_str());
        }
        const float summary_right_gap = ImGui::GetWindowPos().x + header_right - ImGui::GetItemRectMax().x;

        const char* next_step =
            passive_selected ? "Open Setup to see the incoming video."
            : !stats.error.empty() ? "Stop the session and check the error below."
            : stats.benchmarking  ? "Running the model benchmark..."
            : stats.model_loading ? "Loading model..."
            : busy()              ? "Updating session..."
            : calibration_status.running ? "Calibrating mouse movement..."
            : calibration_status.operation_active ? "Running a movement and return action..."
            : !stats.running && simulate ? "Start practice to use example detections."
            : !stats.running && settings.color.mode == 1
                ? "Choose your devices in Setup and your color in Targets, then start."
            : !stats.running && settings.model.empty()
                ? "Choose your devices in Setup and load a model before starting."
            : !stats.running ? "Start the session to receive video. Mouse control starts disabled."
            : !receiving && settings.frame_source == "local"
                ? "Waiting for video from the selected display."
            : !receiving          ? "Waiting for video. Start FrameSender or another compatible sender."
            : !stats.synchronized ? "Video is arriving. Waiting for the sender's timing check."
            : !stats.pi_ready && settings.mouse_backend == 1 ? "Waiting for the local Windows mouse reader."
            : !stats.pi_ready && settings.mouse_backend == 2
                ? "Waiting for MAKCU. Check its USB connection and serial port."
            : !stats.pi_ready ? "Waiting for the Raspberry Pi. Check its address and proxy software."
            : settings.flick.mode != receiver::AimMode::tracking && !stats.status.empty()
                ? stats.status.c_str()
            : settings.direction.enabled && !stats.motion_available && settings.mouse_backend == 1
                ? "Waiting for local physical mouse readings."
            : settings.direction.enabled && !stats.motion_available
                ? "Waiting for physical mouse movement data. Install the Pi motion update or turn "
                  "direction-based help off."
            : !stats.armed && simulate && settings.mouse_backend != 0
                ? "Practice is ready. Enabling mouse control moves the real mouse."
            : !stats.armed ? "Show preview to check the video, then enable mouse control."
            : !stats.active ? "Check the activation settings in When it runs."
            : stats.reacquiring_target ? "Looking for the current target. Assistance is paused."
                                       : "Mouse control is active.";
        ImGui::BeginDisabled(busy() || test_hub.running() || !setup_ready || pi_search.valid());
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.13f, .46f, .80f, 1));
        if (passive_selected) {
            ImGui::BeginDisabled(!video.running &&
                (settings.frame_source == "local" ? !windows_desktop : sender_draft != settings.sender_ip));
            if (ImGui::Button(video.running ? "Stop preview###video-toggle" : "Start preview###video-toggle",
                              ImVec2(150, 34))) {
                if (video.running) {
                    video_preview.stop();
                    inline_texture.clear();
                } else {
                    inline_texture.clear();
                    start_passive();
                }
                video = video_preview.snapshot();
                video_state = video.state();
                setup_step = SetupStep::video;
                go_to(Page::connections);
            }
            ImGui::EndDisabled();
            ImGui::SameLine(0, 16);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Preview only");
            ImGui::SameLine(0, 10);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("/  Mouse output off");
        } else if (!stats.running) {
            if (ImGui::Button(simulate ? "Start practice" : "Start session", ImVec2(150, 34))) {
                start_session(simulate);
            }
        } else {
            if (ImGui::Button("Stop session", ImVec2(150, 34))) {
                app.arm(false);
                operation = std::async(std::launch::async, [&] { app.stop(); });
            }
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
        if (!passive_selected) {
            ImGui::SameLine();
            ImGui::BeginDisabled(!settings.preview && (session_busy || output_operation));
            if (ImGui::Button("Show preview", ImVec2(0, 34)))
                invoke_action(Action::show_preview);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (stats.armed || output_operation) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.22f, .11f, .15f, 1));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(.40f, .15f, .20f, 1));
                if (ImGui::Button(output_operation ? "Stop mouse output [Delete]" : "Disable mouse control [Delete]",
                                  ImVec2(0, 34)))
                    invoke_action(Action::disarm);
                ImGui::PopStyleColor(2);
            } else {
                ImGui::BeginDisabled(!can_arm);
                if (ImGui::Button("Enable mouse control", ImVec2(0, 34)))
                    invoke_action(Action::arm);
                ImGui::EndDisabled();
            }
        }
        if (!passive_selected) {
            ImGui::TextWrapped("%s", next_step);
        } else if (passive_selected && page != Page::connections) {
            ImGui::Text("Video  %s", receiver::video_state_label(video_state));
        }
        if ((!passive_selected && !stats.error.empty()) || !error.empty()) {
            ImGui::TextColored(ImVec4(1, .65f, .5f, 1), "Unable to finish that step");
            ImGui::TextWrapped("%s", error.empty() ? stats.error.c_str() : error.c_str());
        }
        if (!passive_selected && !stats.model_error.empty())
            ImGui::TextColored(ImVec4(1, .65f, .5f, 1), "%s", stats.model_error.c_str());
        if (!passive_selected && !stats.model_message.empty())
            hint(stats.model_message.c_str());
        if (!notice.empty())
            ImGui::TextWrapped("%s", notice.c_str());
        ImGui::Spacing();

        const float body_height = std::max(100.f, ImGui::GetContentRegionAvail().y);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 14));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 4));
        ImGui::BeginChild("Settings navigation", ImVec2(190, body_height), ImGuiChildFlags_Borders);
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##find-settings", "Search settings", settings_search.data(),
                                 settings_search.size());
        std::vector<const PageInfo*> visible_pages;
        for (const auto& item : settings_pages)
            if (matches_settings(std::string(item.label) + " " + item.description + " " + item.keywords,
                                 settings_search.data()))
                visible_pages.push_back(&item);
        if (settings_search[0] && !visible_pages.empty() &&
            std::none_of(visible_pages.begin(), visible_pages.end(),
                         [&](const auto* item) { return item->page == page; }))
            page = visible_pages.front()->page;
        if (is_mouse_page(page))
            mouse_page = page;
        const bool searching = settings_search[0] != '\0';
        std::string_view last_group;
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, .5f));
        for (const auto* item : visible_pages) {
            const bool mouse_menu = !searching && is_mouse_page(item->page);
            if (mouse_menu && item->page != Page::activation)
                continue;
            if (!searching && last_group != item->group) {
                ImGui::Spacing();
                ImGui::PushFont(detail_font);
                ImGui::TextDisabled("%s", item->group);
                ImGui::PopFont();
                last_group = item->group;
            }
            const bool selected = mouse_menu ? is_mouse_page(page) : item->page == page;
            ImGui::PushStyleColor(ImGuiCol_Button,
                                  selected ? ImVec4(.08f, .16f, .25f, 1) : ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, selected ? style.Colors[ImGuiCol_Text] : muted);
            if (ImGui::Button(mouse_menu ? "Mouse control" : item->label, ImVec2(-1, 27)))
                page = mouse_menu ? mouse_page : item->page;
            if (selected) {
                const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                ImGui::GetWindowDrawList()->AddLine(a, ImVec2(a.x, b.y),
                                                    ImGui::ColorConvertFloat4ToU32(accent), 2);
            }
            ImGui::PopStyleColor(2);
        }
        ImGui::PopStyleVar();
        if (visible_pages.empty())
            hint("No matching pages.");
        if (searching && ImGui::Button("Clear search"))
            settings_search.fill(0);
        const float navigation_overflow = ImGui::GetScrollMaxY();
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::SameLine();
        ImGui::BeginChild("Settings panel", ImVec2(0, body_height), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        for (const auto& item : settings_pages)
            if (item.page == page) {
                ImGui::PushFont(title_font);
                ImGui::TextUnformatted(is_mouse_page(page) ? "Mouse control" : item.label);
                ImGui::PopFont();
                break;
            }
        if (is_mouse_page(page)) {
            bool first = true;
            for (const auto& item : settings_pages) {
                if (!is_mouse_page(item.page))
                    continue;
                if (!first)
                    ImGui::SameLine();
                first = false;
                const bool selected = item.page == page;
                if (selected)
                    ImGui::PushStyleColor(ImGuiCol_Button, style.Colors[ImGuiCol_HeaderActive]);
                if (ImGui::Button(item.label))
                    go_to(item.page);
                if (selected)
                    ImGui::PopStyleColor();
            }
        }
        ImGui::Separator();
        const Page rendered_page = page;
        const bool guided_in_this_frame = passive_selected;
        bool passive_wide_layout = false;
        const char* guided_blocker = "";
        bool guided_video_checked = false;
        const std::string controls_id = "Settings content##" + std::to_string(static_cast<int>(page));
        ImGui::BeginChild(controls_id.c_str(), ImVec2(0, 0));
        ImGui::PushItemWidth(-1);
        const auto choose_display = [&] {
            if (ImGui::Button("Refresh displays") || !capture_displays_loaded) {
                capture_displays_loaded = true;
                try {
                    capture_displays = receiver::capture_outputs();
                } catch (const std::exception& e) {
                    error = e.what();
                }
            }
            std::string selected = "Display " + std::to_string(settings.capture_output);
            for (const auto& display : capture_displays)
                if (display.index == settings.capture_output)
                    selected += " (" + display.name + ")";
            if (begin_combo("Display", selected.c_str())) {
                for (const auto& display : capture_displays) {
                    auto label = std::to_string(display.index) + ": " + display.name + "  " +
                                 std::to_string(display.width) + " x " + std::to_string(display.height);
                    if (ImGui::Selectable(label.c_str(), display.index == settings.capture_output)) {
                        settings.capture_output = display.index;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        };
        const auto choose_output = [&](bool practice, int& selected, bool in_guide) {
            const char* outputs[] = {practice ? "Simulated Raspberry Pi" : "Raspberry Pi",
                                     "Local Windows mouse", "MAKCU (USB serial)"};
            if (platform_combo("Device", &selected, outputs, 3, 1)) {
                // Keep an unsaved MAKCU selection in the guide until its port is entered.
                if (!in_guide || selected != 2 || !settings.makcu_port.empty()) {
                    settings.mouse_backend = selected;
                    settings.activation_button = 2;
                    settings.secondary_button = 0;
                    settings.tracking.fov_button = 1;
                    if (selected == 2)
                        settings.direction.enabled = false;
                    changed = true;
                }
            }
            if (in_guide && selected != 0)
                return;
            if (selected == 2) {
                ImGui::Text("MAKCU serial port: %s", settings.makcu_port.c_str());
                hint(windows_desktop
                         ? "Set the MAKCU control port in setup.json, such as COM3."
                         : "Set the MAKCU control port in setup.json, such as /dev/ttyACM0. "
                           "Your user needs serial-port access.");
                hint("Close other MAKCU apps. Enabling mouse control moves the connected mouse, even in practice.");
            } else if (selected == 1) {
                hint("Enabling mouse control moves this computer's mouse, even in practice.");
            }
            ImGui::BeginDisabled(pi_search.valid() || smoke || demo || !setup_ready);
            if (ImGui::Button(pi_search.valid() ? "Searching for Pi..." : "Find Raspberry Pi")) {
                found_pis.clear();
                const auto port = uint16_t(preferences.apply_setup(previous_settings).pi_port);
                pi_search = std::async(std::launch::async, [port] { return receiver::discover_pi(port); });
                notice = "Searching the local network for Pi proxies...";
                error.clear();
            }
            ImGui::EndDisabled();
            for (size_t i = 0; i < found_pis.size(); ++i) {
                const auto endpoint = found_pis[i];
                const auto label = "Use Pi " + endpoint.ip + ":" + std::to_string(endpoint.port) +
                                   (endpoint.ready ? "" : " (USB not ready)");
                if (ImGui::Button(label.c_str())) {
                    connect_pi(endpoint);
                    break;
                }
            }
        };
        const auto reload_setup = [&] {
            if (ImGui::Button("Reload setup file")) {
                try {
                    settings = preferences.reload_setup(settings);
                    setup_ready = true;
                    if (passive_selected) {
                        sender_draft = settings.sender_ip;
                        pi_draft = settings.pi_ip;
                        makcu_draft = settings.makcu_port;
                        guided_mouse_backend = settings.mouse_backend;
                        checked_preview_source.reset();
                    }
                    mark_preferences();
                    notice = "Setup reloaded. Mouse control is disabled.";
                    error.clear();
                } catch (const std::exception& e) {
                    error = e.what();
                }
            }
        };
        if (rendered_page == Page::connections && !demo && (!smoke || preset_smoke)) {
            if (!presets.empty() || preset_session)
                section("Session presets");
            if (preset_session) {
                ImGui::TextWrapped("Current preset: %s", preset_session->name.c_str());
                hint("Stop the session to return to your previous setup.");
            } else if (!stats.running && !presets.empty()) {
                hint("Start with these saved settings. Mouse control stays off.");
                ImGui::BeginDisabled(!setup_ready || busy() || pi_search.valid() || test_hub.running());
                const float height = float(std::min<size_t>(presets.size(), 3)) * ImGui::GetFrameHeightWithSpacing();
                if (ImGui::BeginChild("Saved session choices", ImVec2(0, height))) {
                    for (size_t i = 0; i < presets.size(); ++i) {
                        const auto& preset = presets[i];
                        ImGui::PushID(int(i));
                        const auto label = "Start " + preset.name;
                        const bool clicked = ImGui::Button(label.c_str());
                        if (clicked || (preset_smoke && !preset_smoke_clicked)) {
                            preset_smoke_clicked = preset_smoke;
                            launch_preset(preset);
                            if (preset_session)
                                changed = false;
                        }
                        ImGui::PopID();
                        if (preset_session)
                            break;
                    }
                }
                ImGui::EndChild();
                ImGui::EndDisabled();
            }
            ImGui::BeginDisabled(!setup_ready || busy() || pi_search.valid() || test_hub.running());
            if (ImGui::TreeNode("Save or manage session presets")) {
                input_string("Preset name", preset_name);
                const bool exists = std::any_of(presets.begin(), presets.end(), [&](const auto& p) {
                    return p.name == preset_name;
                });
                const bool can_save = !preset_name.empty() &&
                    ((!guided_in_this_frame && simulate) || settings.color.mode == 1 || !settings.model.empty());
                ImGui::BeginDisabled(!can_save);
                if (ImGui::Button(exists ? "Update preset from current settings" : "Save current settings as preset")) {
                    try {
                        const auto cfg = preferences.apply_setup(settings);
                        preferences.save_session_preset({preset_name, cfg, !guided_in_this_frame && simulate}, exists);
                        presets = preferences.session_presets();
                        notice = "Session preset saved.";
                        error.clear();
                    } catch (const std::exception& e) {
                        error = e.what();
                    }
                }
                ImGui::EndDisabled();
                if (exists && ImGui::Button("Remove named preset"))
                    ImGui::OpenPopup("Remove session preset?");
                if (ImGui::BeginPopupModal("Remove session preset?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                    ImGui::Text("Remove \"%s\" from this computer?", preset_name.c_str());
                    if (ImGui::Button("Remove preset")) {
                        try {
                            preferences.remove_session_preset(preset_name);
                            presets = preferences.session_presets();
                            notice = "Session preset removed.";
                            error.clear();
                        } catch (const std::exception& e) {
                            error = e.what();
                        }
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Cancel"))
                        ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                }
                ImGui::TreePop();
            }
            ImGui::EndDisabled();
        }
        if (rendered_page == Page::connections && guided_in_this_frame && !preset_session) {
            const auto configured = preferences.apply_setup(settings);
            const bool local_video = configured.frame_source == "local";
            guided_video_checked = checked_preview_source == preview_source(configured);
            const bool wide = passive_wide_layout = ImGui::GetContentRegionAvail().x >= 820.f;
            using receiver::VideoState;
            const bool mismatch = video.recent_sender_mismatch() && video_state == VideoState::waiting;
            const bool setup_busy = stats.running || busy() || test_hub.running() || pi_search.valid() || smoke || demo;
            const auto stop_preview = [&] {
                video_preview.stop();
                inline_texture.clear();
            };

            constexpr const char* steps[] = {"1. Video", "2. Model", "3. Mouse output", "4. Shortcuts"};
            for (int i = 0; i < 4; ++i) {
                if (i)
                    ImGui::SameLine();
                const bool selected = i == int(setup_step);
                if (selected)
                    ImGui::PushStyleColor(ImGuiCol_Button, style.Colors[ImGuiCol_HeaderActive]);
                if (ImGui::Button(steps[i]))
                    setup_step = SetupStep(i);
                if (selected)
                    ImGui::PopStyleColor();
            }
            ImGui::Spacing();
            ImGui::BeginDisabled(setup_busy);
            if (ImGui::Button("Advanced settings")) {
                stop_preview();
                passive_selected = false;
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            hint("Setup never enables mouse control.");

            const bool model_ready_for_start = configured.color.mode == 1 || !configured.model.empty();
            SetupStep blocker_step = SetupStep::video;
            if (!setup_ready)
                guided_blocker = "Reload the setup file or correct the error above.";
            else if (local_video && !windows_desktop)
                guided_blocker = "Local capture is Windows-only. Choose Network video.";
            else if (!local_video && sender_draft != configured.sender_ip)
                guided_blocker = "Save the Sender address to continue.";
            else if (!guided_video_checked) {
                if (mismatch)
                    guided_blocker = "The Sender address doesn't match. Stop preview and correct it.";
                else if (video_state == VideoState::error)
                    guided_blocker = "Preview could not start. Open Video to see the error.";
                else if (video.running)
                    guided_blocker = local_video ? "Waiting for a complete desktop image."
                                                : "Waiting for a complete frame. Check that FrameSender is sending.";
                else
                    guided_blocker = "Start preview to check the video source.";
            } else if (!model_ready_for_start) {
                guided_blocker = "Choose a model file before going live.";
                blocker_step = SetupStep::model;
            } else if (guided_mouse_backend == 1 && !windows_desktop) {
                guided_blocker = "Local Windows mouse is not available here. Choose Pi or MAKCU.";
                blocker_step = SetupStep::output;
            } else if (guided_mouse_backend == 2 && (configured.mouse_backend != 2 ||
                       configured.makcu_port.empty() || makcu_draft != configured.makcu_port)) {
                guided_blocker = "Enter and save the MAKCU serial port.";
                blocker_step = SetupStep::output;
            } else if (guided_mouse_backend == 0 && pi_draft != configured.pi_ip) {
                guided_blocker = "Save the Raspberry Pi address.";
                blocker_step = SetupStep::output;
            }
            if (*guided_blocker) {
                ImGui::TextWrapped("Next: %s", guided_blocker);
                if (blocker_step != setup_step && ImGui::Button("Go to the next setup step"))
                    setup_step = blocker_step;
            } else {
                ImGui::TextWrapped("Setup choices are ready. Start with mouse control off to check the model and device.");
            }
            if (!setup_ready) {
                ImGui::TextWrapped("%s", preferences.setup_path().string().c_str());
                ImGui::BeginDisabled(setup_busy || video.running);
                reload_setup();
                ImGui::EndDisabled();
            }
            ImGui::Separator();

            if (setup_step == SetupStep::model) {
                section("Detection model");
                if (configured.color.mode == 1)
                    hint("Color-only detection is selected in Targets. A model is optional in this mode.");
                if (!configured.model.empty())
                    ImGui::TextWrapped("Selected: %s", configured.model.c_str());
#ifdef RECEIVER_HAS_TENSORRT
                hint("Use a .pt, .onnx, or .engine file for your runtime.");
#else
                hint("Choose a .pt file. ONNX and .engine need a TensorRT build.");
#endif
                ImGui::BeginDisabled(setup_busy || !setup_ready);
                const auto select_guided_model = [&](const std::string& path) {
                    std::error_code file_error;
                    if (std::filesystem::is_regular_file(path, file_error))
                        open_model(path);
                    else
                        error = "Choose an existing model file.";
                };
                input_string("Model file", model_draft);
                if (ImGui::Button("Select model"))
                    select_guided_model(model_draft);
                ImGui::SameLine();
                if (ImGui::Button("Browse...") || file_dialog.ready("guided-model"))
                    if (const auto path = file_dialog.choose(window, false, 1, "guided-model"))
                        select_guided_model(*path);
                ImGui::EndDisabled();
                if (ImGui::Button("Model settings"))
                    go_to(Page::models);
                ImGui::SameLine();
                if (ImGui::Button("Continue to mouse output"))
                    setup_step = SetupStep::output;
            } else if (setup_step == SetupStep::output) {
                section("Choose mouse output", "No mouse output is sent during this setup.");
                ImGui::BeginDisabled(setup_busy || !setup_ready);
                choose_output(false, guided_mouse_backend, true);
                if (guided_mouse_backend == 0) {
                    input_string("Pi IPv4 address", pi_draft);
                    ImGui::BeginDisabled(pi_draft == configured.pi_ip);
                    if (ImGui::Button("Save Pi address"))
                        connect_pi({pi_draft, uint16_t(configured.pi_port), false});
                    ImGui::EndDisabled();
                } else if (guided_mouse_backend == 2) {
                    input_string("MAKCU serial port", makcu_draft);
                    ImGui::BeginDisabled(makcu_draft == configured.makcu_port);
                    if (ImGui::Button("Save serial port")) {
                        try {
                            settings = preferences.connect_makcu(settings, makcu_draft);
                            mark_preferences();
                            notice = "MAKCU serial port saved.";
                            error.clear();
                        } catch (const std::exception& e) {
                            error = e.what();
                        }
                    }
                    ImGui::EndDisabled();
                }
                ImGui::EndDisabled();
                hint("Receiver checks the device connection after the session starts.");
                if (ImGui::Button("Continue to shortcuts"))
                    setup_step = SetupStep::shortcuts;
            } else if (setup_step == SetupStep::shortcuts) {
                section("Check your shortcuts");
                ImGui::TextWrapped("%s", windows_desktop
                    ? "Delete stops mouse control in a running Windows session, even outside Receiver."
                    : "Delete stops mouse control while Receiver has focus.");
                hint("Press Delete here to check the key without starting mouse control.");
                if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
                    setup_delete_seen = true;
                if (setup_delete_seen)
                    ImGui::TextUnformatted("Delete received. Mouse control is still off.");
                if (ImGui::Button("Configure shortcuts"))
                    go_to(Page::preferences);
                if (!local_video && !smoke && !demo) {
                    section("Shortcuts from the Sender PC");
                    remote.render(configured.bind_ip, [&] { app.end_shortcut_arm(); });
                }
                ImGui::BeginDisabled(setup_busy || *guided_blocker);
                if (ImGui::Button("Start live session (mouse off)")) {
                    stop_preview();
                    simulate = false;
                    settings.preview = true;
                    start_session(false);
                    passive_selected = false;
                }
                ImGui::EndDisabled();
            }
            const auto render_preview = [&] {
                ImGui::PushFont(label_font);
                ImGui::TextUnformatted("Incoming video");
                ImGui::PopFont();
                ImGui::SameLine(0, 16);
                video_badge(video_state);
                ImGui::Spacing();

                // Keep the same viewport while waiting, playing and showing the last image.
                const float height = wide ? 310.f :
                    std::clamp(ImGui::GetIO().DisplaySize.y - 580.f, 125.f, 180.f);
                const ImVec2 size{std::max(24.f, ImGui::GetContentRegionAvail().x), height};
                const ImVec2 a = ImGui::GetCursorScreenPos();
                const ImVec2 b{a.x + size.x, a.y + size.y};
                auto* draw = ImGui::GetWindowDrawList();
                draw->AddRectFilled(a, b, IM_COL32(6, 11, 19, 255), 8.f);
                if (video.frame)
                    inline_texture.update(*video.frame);
                else if (inline_texture.id())
                    inline_texture.clear();

                if (video.frame && inline_texture.id()) {
                    const float scale = std::min({2.f, (size.x - 16) / inline_texture.w,
                                                  (size.y - 16) / inline_texture.h});
                    const ImVec2 image_size{inline_texture.w * scale, inline_texture.h * scale};
                    const ImVec2 pos{a.x + (size.x - image_size.x) * .5f,
                                     a.y + (size.y - image_size.y) * .5f};
                    draw->AddImage(inline_texture.id(), pos, ImVec2(pos.x + image_size.x, pos.y + image_size.y));
                    drew_passive_frame = true;
                } else {
                    const char* placeholder = video_state == VideoState::error ? "Preview unavailable"
                                              : mismatch ? "Sender address mismatch"
                                              : video_state == VideoState::waiting ? "Waiting for video"
                                                                                   : "Preview is off";
                    const ImVec2 center{a.x + size.x * .5f, a.y + size.y * .5f - 12.f};
                    const auto icon = IM_COL32(105, 147, 184, 255);
                    draw->AddCircleFilled(center, 21.f, IM_COL32(16, 29, 45, 255));
                    draw->AddRect(ImVec2(center.x - 10.f, center.y - 7.f),
                                  ImVec2(center.x + 10.f, center.y + 5.f), icon, 2.f,
                                  ImDrawFlags_None, 1.5f);
                    draw->AddLine(ImVec2(center.x - 4.f, center.y + 8.f),
                                  ImVec2(center.x + 4.f, center.y + 8.f), icon, 1.5f);
                    ImGui::PushFont(label_font);
                    const auto label_size = ImGui::CalcTextSize(placeholder);
                    draw->AddText(ImVec2(center.x - label_size.x * .5f, center.y + 29.f),
                                  ImGui::GetColorU32(ImGuiCol_Text), placeholder);
                    ImGui::PopFont();
                }
                draw->AddRect(a, b, ImGui::GetColorU32(ImGuiCol_Border), 8.f);
                ImGui::Dummy(size);
                if (video.frame)
                    hint((std::to_string(video.frame->header.width) + " x " +
                          std::to_string(video.frame->header.height) + "  /  " +
                          std::to_string(video.completed) +
                          (video.completed == 1 ? " complete frame" : " complete frames")).c_str());
                if (mismatch)
                    ImGui::TextWrapped("A Sender announced itself from a different IP. Stop preview, correct "
                                       "the Sender IPv4 address, then start again.");
                else if (video_state == VideoState::waiting)
                    hint(local_video ? "Change something on the selected display to get a fresh image."
                                     : "Start FrameSender and wait for the first complete frame.");
                else if (video_state == VideoState::stale)
                    hint("Showing the last frame. If the sending screen is still, change it to check for fresh video.");
                else if (!video.error.empty())
                    ImGui::TextWrapped("Video error: %s", video.error.c_str());
                else if (video_state == VideoState::off)
                    hint(local_video ? "Choose your display, then select Start preview."
                                     : "Set the Sender IPv4 address, then select Start preview.");
            };
            const auto render_setup = [&] {
                ImGui::PushFont(label_font);
                ImGui::TextUnformatted("Video source");
                ImGui::PopFont();
                ImGui::BeginDisabled(video.running || setup_busy || !setup_ready);
                int source = local_video ? 1 : 0;
                const char* sources[] = {"Network video (UDP)", "Local desktop capture (Windows)"};
                if (platform_combo("Source", &source, sources, 2, 1)) {
                    settings.frame_source = source ? "local" : "udp";
                    changed = true;
                }
                if (local_video) {
                    choose_display();
                    ImGui::EndDisabled();
                    hint(video.running ? "Stop preview to change the display." : "Preview shows the center of this display.");
                    return;
                }
                hint("Enter the IPv4 address of the computer running FrameSender.");
                if (input_string("Sender IPv4 address", sender_draft))
                    sender_feedback.clear();
                ImGui::BeginDisabled(sender_draft == configured.sender_ip);
                if (ImGui::Button("Save address")) {
                    try {
                        settings = preferences.connect_sender(settings, sender_draft);
                        sender_draft = settings.sender_ip;
                        mark_preferences();
                        error.clear();
                        sender_feedback = "Sender address saved.";
                        sender_feedback_error = false;
                    } catch (const std::exception& e) {
                        sender_feedback = e.what();
                        sender_feedback_error = true;
                    }
                }
                ImGui::EndDisabled();
                ImGui::EndDisabled();
                if (video.running)
                    hint("Stop preview to change this address.");
                else if (!sender_feedback.empty()) {
                    ImGui::PushStyleColor(ImGuiCol_Text, video_status_color(
                        sender_feedback_error ? VideoState::error : VideoState::live));
                    ImGui::TextWrapped("%s", sender_feedback.c_str());
                    ImGui::PopStyleColor();
                } else if (sender_draft != configured.sender_ip)
                    hint("Save to use this address next time.");
                ImGui::Spacing();
                if (ImGui::TreeNode("Connection details")) {
                    ImGui::TextWrapped("Allowed Sender: %s", configured.sender_ip.c_str());
                    ImGui::TextWrapped("Listen: %s:%d", configured.bind_ip.c_str(), configured.frame_port);
                    hint("The automatic preview crop is 320 x 320. Manual crop stays under Sender's control.");
                    ImGui::TreePop();
                }
            };

            if (setup_step == SetupStep::video && wide) {
                if (ImGui::BeginTable("Video workspace", 2, ImGuiTableFlags_SizingStretchProp |
                                                               ImGuiTableFlags_BordersInnerV)) {
                    ImGui::TableSetupColumn("Preview", ImGuiTableColumnFlags_WidthStretch, 2.f);
                    ImGui::TableSetupColumn("Setup", ImGuiTableColumnFlags_WidthStretch, 1.f);
                    ImGui::TableNextColumn();
                    render_preview();
                    ImGui::TableNextColumn();
                    render_setup();
                    ImGui::EndTable();
                }
            } else if (setup_step == SetupStep::video) {
                render_setup();
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                render_preview();
            }
            if (setup_step == SetupStep::video && ImGui::Button("Continue to model"))
                setup_step = SetupStep::model;
        } else if (rendered_page == Page::connections && !guided_in_this_frame) {
            section("Session type", "Advanced device session");
            ImGui::BeginDisabled(stats.running || video.running || busy() || test_hub.running() ||
                                 pi_search.valid() || smoke || demo);
            if (ImGui::Button("Open guided setup")) {
                passive_selected = true;
                const auto configured = preferences.apply_setup(settings);
                sender_draft = configured.sender_ip;
                pi_draft = configured.pi_ip;
                makcu_draft = configured.makcu_port;
                setup_step = SetupStep::video;
                checked_preview_source.reset();
                guided_mouse_backend = configured.mouse_backend;
                setup_delete_seen = false;
                sender_feedback.clear();
            }
            ImGui::EndDisabled();
            if (stats.running)
                hint("Stop the session to switch.");
        }

        if (rendered_page == Page::connections && !guided_in_this_frame) {
            section("Session mode");
            ImGui::BeginDisabled(stats.running || busy() || pi_search.valid());
            if (ImGui::RadioButton("Practice", simulate)) {
                simulate = true;
                mark_preferences();
            }
            ImGui::SameLine();
            if (ImGui::RadioButton("Live", !simulate)) {
                simulate = false;
                mark_preferences();
            }
            if (simulate)
                hint("Practice uses example detections. Choose the simulated Raspberry Pi to keep mouse output simulated.");
            else
                hint("Live uses your video and detects targets with a model or color range.");

            const bool columns = setting_columns("Device setup");
            section("Video input");
            int source = settings.frame_source == "local" ? 1 : 0;
            const char* sources[] = {"Network video (UDP)", "Local desktop capture (Windows)"};
            if (platform_combo("Source", &source, sources, 2, 1)) {
                settings.frame_source = source ? "local" : "udp";
                changed = true;
            }
            if (settings.frame_source == "local") {
                choose_display();
                hint("Captures a centered square at the model's input size. Keep Receiver outside that area.");
            } else {
                hint("Use FrameSender or a compatible sender on the computer supplying video.");
            }
            if (columns)
                ImGui::TableNextColumn();
            section("Mouse output");
            int backend = settings.mouse_backend;
            choose_output(simulate, backend, false);
            if (columns)
                ImGui::EndTable();
            ImGui::EndDisabled();
            if (stats.running || busy())
                hint("Stop the session to change devices or switch modes.");
            else if (simulate && settings.frame_source == "udp")
                hint(windows_desktop ? "Use Start Demo.cmd to launch the sample video and simulated Pi."
                                     : "Use python3 tools/ui_demo.py to launch the sample video and simulated Pi.");

            ImGui::Spacing();
            if (ImGui::Button("Choose model"))
                go_to(Page::models);
            ImGui::SameLine();
            if (ImGui::Button("Choose targets"))
                go_to(Page::targeting);

            ImGui::Spacing();
            if (!setup_ready)
                ImGui::SetNextItemOpen(true, ImGuiCond_Always);
            if (ImGui::CollapsingHeader("Network and runtime settings")) {
                ImGui::TextWrapped("%s", preferences.setup_path().string().c_str());
                // Show the configured endpoints even when practice uses loopback addresses.
                const auto configured = preferences.apply_setup(previous_settings);
                if (settings.frame_source == "udp")
                    ImGui::TextWrapped("Video: %s -> %s:%d", configured.sender_ip.c_str(),
                                       configured.bind_ip.c_str(), configured.frame_port);
                if (settings.mouse_backend == 0)
                    ImGui::TextWrapped("Pi: %s:%d", configured.pi_ip.c_str(), configured.pi_port);
                ImGui::BeginDisabled(stats.running || busy() || smoke || demo || pi_search.valid());
                reload_setup();
                ImGui::EndDisabled();
                hint("Edit this file to change network addresses, ports, or Python settings. Reload it while stopped.");
                if (discovery_beacon && !discovery_beacon->error().empty())
                    hint(discovery_beacon->error().c_str());
            }
        }

        if (rendered_page == Page::models) {

            const bool columns = setting_columns("Model groups");
            const bool model_ready = stats.running && !stats.model_loading && stats.model_revision &&
                                     !stats.calibration_only && !simulate && settings.color.mode != 1;
            section("Choose a model");
            if (model_ready) {
                ImGui::TextWrapped("Current runtime  %s", stats.backend.c_str());
                ImGui::Text("Active input size  %d x %d", settings.input_size, settings.input_size);
            } else if (stats.running && settings.color.mode == 1) {
                ImGui::TextUnformatted("Current runtime  HSV color targeting");
            } else if (stats.running && simulate) {
                ImGui::TextUnformatted("Current runtime  Practice detections");
            } else if (!stats.running) {
                hint("Start a live session to see the active model and runtime.");
            }
#ifdef RECEIVER_HAS_TENSORRT
            hint(".pt uses PyTorch. .onnx and .engine use TensorRT.");
#else
            hint(".pt uses PyTorch. .onnx and .engine require a TensorRT build of Receiver.");
#endif
            if (stats.running && simulate)
                hint("Stop practice to choose a model for a live session.");
            ImGui::BeginDisabled(busy() || stats.model_loading || stats.benchmarking ||
                                 (stats.running && simulate));
            input_string("Model file", model_draft);
            if (ImGui::Button("Load selected model"))
                open_model(model_draft);
            ImGui::SameLine();
            if (ImGui::Button("Browse...") || file_dialog.ready("model"))
                if (auto path = file_dialog.choose(window, false, 1, "model"))
                    open_model(*path);
            hint("Models and profiles in your chosen folders refresh automatically. Settings are "
                 "remembered separately for each model.");
            input_string("Search models", model_filter);
            ImGui::BeginChild("Model library", ImVec2(0, 115), ImGuiChildFlags_Borders);
            bool found_model = false;
            for (const auto& item : library)
                if (item.model && matches(item.name, model_filter)) {
                    found_model = true;
                    ImGui::PushID(item.path.string().c_str());
                    if (ImGui::Selectable(item.name.c_str(), item.path.string() == settings.model))
                        open_model(item.path.string());
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", item.path.string().c_str());
                    ImGui::PopID();
                }
            if (!found_model)
                hint("No matching models. Use Browse to add a model file.");
            ImGui::EndChild();
            section("Inference settings",
                    "Fixed-size models always use their required size. Dynamic models can "
                    "use a saved size or a performance recommendation.");
            changed |= ImGui::Checkbox("Use model-recommended input size", &settings.auto_size);
            if (!settings.auto_size)
                changed |= number_input("Input resolution", &settings.input_size, 32, 160);
            if (!stats.running && settings.auto_size)
                hint("The model's preferred size will be read when you start.");
            changed |= number_input("Inference FPS limit (0 = unlimited)", &settings.inference_fps, 10);
            if (ImGui::CollapsingHeader("Advanced model runtime")) {
                const char* backends[]{"Auto", "TensorRT (.onnx / .engine)", "YOLO-Omni / PyTorch (.pt)"};
                int backend = settings.inference_backend == "tensorrt"    ? 1
                              : settings.inference_backend == "yolo_omni" ? 2
                                                                          : 0;
                if (combo("Detection backend", &backend, backends, 3)) {
                    settings.inference_backend = backend == 1   ? "tensorrt"
                                                 : backend == 2 ? "yolo_omni"
                                                                : "auto";
                    changed = true;
                }
                if (settings.frame_source == "udp" && settings.inference_backend != "yolo_omni") {
                    changed |= ImGui::Checkbox("Overlap TensorRT frames", &settings.tensorrt_pipeline);
                    hint("Allows two UDP frames in flight. Compare throughput and capture age on your GPU.");
                }
                hint("Python paths and the PyTorch device are configured in user-settings/setup.json. "
                     "Reload it from Setup after editing.");
                input_string("Model metadata file", settings.metadata);
                if (ImGui::IsItemDeactivatedAfterEdit())
                    changed = true;
                hint("Object names and supported image sizes are read from the model. An optional "
                     "companion file can supply missing metadata.");
            }
            ImGui::EndDisabled();
            if (columns)
                ImGui::TableNextColumn();
            section("Performance benchmark",
                    "Repeats inference on one received picture to compare processing speed. Mouse control stays off.");
            const char* benchmark_wait =
                stats.benchmarking        ? "Measuring model performance..."
                : simulate                ? "Switch to a live model session to measure inference."
                : settings.color.mode == 1 ? "Choose Model targets to measure inference."
                : !stats.running          ? "Start the session and wait for a picture."
                : output_operation || busy() ? "Wait for the current session operation to finish."
                : stats.calibration_only  ? "Start a live model session after calibration."
                : stats.model_loading     ? "Wait for the model to finish loading."
                : !stats.video_complete_ns ? "Waiting for a picture from your video source."
                                           : nullptr;
            ImGui::BeginDisabled(benchmark_wait != nullptr);
            combo("Optimization goal", &performance_goal, "Lowest latency\0Balanced\0Lower GPU load\0");
            if (ImGui::Button("Measure model performance")) {
                try {
                    app.benchmark(receiver::PerformanceGoal(performance_goal));
                    error.clear();
                } catch (const std::exception& e) {
                    error = e.what();
                }
            }
            ImGui::EndDisabled();
            if (benchmark_wait)
                ImGui::TextWrapped("%s", benchmark_wait);
            else if (!settings.preview)
                hint("Show preview to keep a picture available for measurement.");
            if (stats.benchmarking && ImGui::Button("Cancel measurement"))
                app.cancel_benchmark();
            if (!stats.benchmark.samples.empty() &&
                ImGui::BeginTable("Model performance", 4, ImGuiTableFlags_Borders)) {
                for (auto label : {"Size", "FPS", "Average ms", "95% ms"})
                    ImGui::TableSetupColumn(label);
                ImGui::TableHeadersRow();
                for (const auto& sample : stats.benchmark.samples) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::Text("%d", sample.size);
                    ImGui::TableNextColumn();
                    if (!sample.error.empty()) {
                        ImGui::TextUnformatted("Unavailable");
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("%s", sample.error.c_str());
                    } else
                        ImGui::Text("%.1f", sample.fps);
                    ImGui::TableNextColumn();
                    ImGui::Text("%.2f", sample.mean_ms);
                    ImGui::TableNextColumn();
                    ImGui::Text("%.2f", sample.p95_ms);
                }
                ImGui::EndTable();
            }
            if (stats.benchmark.recommended_size) {
                if (stats.benchmark.recommended_fps)
                    ImGui::Text("Suggested %d pixels at %d FPS", stats.benchmark.recommended_size,
                                stats.benchmark.recommended_fps);
                else
                    ImGui::Text("Suggested %d pixels with no FPS cap", stats.benchmark.recommended_size);
                ImGui::BeginDisabled(stats.model_loading || stats.benchmarking || busy());
                if (ImGui::Button("Apply recommendation")) {
                    settings.inference_fps = stats.benchmark.recommended_fps;
                    if (stats.benchmark.recommended_fps) {
                        settings.input_size = stats.benchmark.recommended_size;
                        settings.auto_size = false;
                    }
                    changed = true;
                }
                ImGui::EndDisabled();
            }
            if (columns)
                ImGui::EndTable();
        }

        const auto set_aim_mode = [&](receiver::AimMode mode) {
            settings.flick.mode = mode;
            if (mode == receiver::AimMode::silent && settings.flick.button == 1)
                settings.flick.button = 4;
            changed = true;
        };
        const auto discrete_aim_settings = [&](bool silent) {
            auto& flick = settings.flick;
            ImGui::BeginDisabled(calibration_status.running || calibration_status.operation_active);
            const int first_button = silent ? 2 : 1;
            int button = flick.button - first_button;
            if (combo("Activation button", &button, mouse_buttons + (first_button - 1),
                      9 - first_button)) {
                flick.button = button + first_button;
                changed = true;
            }
            changed |= slider_int("Movement duration", &flick.duration_ms, 0, 200, "%d ms");
            if (number_input("Flick step size (px)", &flick.step_px, 1, 10)) {
                flick.step_px = std::clamp(flick.step_px, 0, receiver::FlickSettings::max_step_px);
                changed = true;
            }
            hint("0 uses automatic spacing.");
            changed |= slider_int("Maximum displacement", &flick.max_counts, 1, 32767, "%d counts");
            changed |= slider_int("Cooldown", &flick.cooldown_ms, 0, 5000, "%d ms");
            if (silent) {
                changed |= slider_int("Settle before click", &flick.settle_ms, 0, 1000, "%d ms");
                changed |= slider_int("Left-button hold", &flick.press_ms, 1, 1000, "%d ms");
                changed |= slider_int("Delay before return", &flick.return_delay_ms, 0, 1000, "%d ms");
                changed |= ImGui::Checkbox("Verify desktop position before clicking", &flick.verified_target);
            }
            ImGui::EndDisabled();
            if (calibration_status.operation_active && !calibration_status.running &&
                ImGui::Button(silent ? "Cancel Silent Aim" : "Cancel flick"))
                app.cancel_flick();
            if (!stats.flick_status.empty())
                ImGui::TextWrapped("Last action: %s", stats.flick_status.c_str());
            if (!calibration_status.error.empty())
                hint(calibration_status.error.c_str());
            if (stats.running && !calibration_status.flick_supported)
                hint("Waiting for a proxy with timed flick support.");
            else if (stats.running && flick.step_px && !calibration_status.flick_steps_supported)
                hint("Waiting for a proxy with pixel step support.");
        };

        if (rendered_page == Page::activation) {

            const bool columns = setting_columns("Activation groups");
            int aim_mode = static_cast<int>(settings.flick.mode);
            ImGui::BeginDisabled(settings.mouse_backend != 0 || calibration_status.running ||
                                 calibration_status.operation_active);
            if (combo("Aim mode", &aim_mode, "Aim assist\0Flick Aim\0Silent Aim\0")) {
                set_aim_mode(static_cast<receiver::AimMode>(aim_mode));
                if (settings.flick.mode == receiver::AimMode::silent)
                    go_to(Page::silent_aim);
            }
            ImGui::EndDisabled();
            const bool flick_mode = settings.flick.mode != receiver::AimMode::tracking;
            if (settings.mouse_backend != 0)
                hint("Flick Aim and Silent Aim require Pi UDP output.");
            if (settings.flick.mode == receiver::AimMode::silent) {
                hint("Silent Aim uses a separate activation button.");
                if (ImGui::Button("Configure Silent Aim"))
                    go_to(Page::silent_aim);
            } else if (flick_mode) {
                hint("Tap the activation button to aim at the selected target and stop there.");
                discrete_aim_settings(false);
                if (!settings.calibration.verified && ImGui::Button("Open calibration settings"))
                    go_to(Page::movement);
            } else {
                section("Aim assist", "Moves toward the selected target.");
                int mode = settings.constant_tracking ? 1 : 0;
                if (combo("Run mouse control", &mode,
                          "While holding a button\0Continuously while enabled\0")) {
                    settings.constant_tracking = mode == 1;
                    changed = true;
                }
                hint("Changing this mode disables mouse control. Use the button above to enable it again.");
                section("Activation buttons", "Use either button on the mouse selected in Setup.");
                ImGui::BeginDisabled(settings.constant_tracking);
                int button = settings.activation_button - 1;
                if (combo("Primary button", &button, mouse_buttons, settings.mouse_backend != 0 ? 5 : 8)) {
                    settings.activation_button = button + 1;
                    changed = true;
                }
                const char* secondary[] = {
                    "None",          "Left mouse button", "Right mouse button", "Middle mouse button",
                    "Side button 1", "Side button 2",     "Button 6",           "Button 7",
                    "Button 8"};
                changed |= combo("Alternate button", &settings.secondary_button, secondary,
                                 settings.mouse_backend != 0 ? 6 : 9);
                ImGui::EndDisabled();
                if (settings.constant_tracking)
                    hint("Activation buttons are unused in continuous mode.");
                if (simulate && settings.mouse_backend == 0)
                    hint("The simulated Pi reports the right button as held. Your real buttons do not control "
                         "it.");
            }
            if (columns)
                ImGui::TableNextColumn();
            section("Pause conditions", nullptr);
            ImGui::BeginDisabled(flick_mode || !windows_desktop || settings.mouse_backend != 1);
            changed |= ImGui::Checkbox("Pause while the Windows cursor is visible", &settings.cursor_check);
            ImGui::EndDisabled();
            hint("Cursor visibility is available only with Windows mouse output. The other computer's cursor "
                 "cannot be inspected.");
            changed |= slider_int("Maximum frame age", &settings.max_age_ms, 1, 250, "%d ms");
            hint("Older images cannot produce movement or automatic clicks. Fresh video and mouse telemetry "
                 "are always required.");
            section("Stop mouse control", "Press Delete or use Disable mouse control above.");
            if (ImGui::Button("Change mouse output"))
                go_to(Page::connections);
            if (columns)
                ImGui::EndTable();
        }

        if (rendered_page == Page::targeting) {

            const bool columns = setting_columns("Targeting groups");
            auto& t = settings.tracking;
            section("What to detect");
            auto& c = settings.color;
            changed |= combo("Target source", &c.mode, "Model\0HSV color only\0Model + HSV color\0");
            if (c.mode) {
                hint(c.mode == 1
                         ? "Targets the highest matching pixel in the search area. No model is needed."
                         : "Selects the model target normally, then aims at its highest matching color. "
                           "If none matches, uses the normal box aim point.");
                section("Color targeting", "Set the HSV color range to detect. The default range matches red.");
                changed |= slider_float("Minimum hue", &c.min_h, 0, 360, "%.0f deg");
                changed |= slider_float("Maximum hue", &c.max_h, 0, 360, "%.0f deg");
                hint("Minimum hue above maximum hue wraps through red (for example 330 to 30).");
                if (slider_float("Minimum saturation", &c.min_s, 0, 100, "%.0f%%")) {
                    c.max_s = std::max(c.max_s, c.min_s);
                    changed = true;
                }
                changed |= slider_float("Maximum saturation", &c.max_s, c.min_s, 100, "%.0f%%");
                if (slider_float("Minimum value", &c.min_v, 0, 100, "%.0f%%")) {
                    c.max_v = std::max(c.max_v, c.min_v);
                    changed = true;
                }
                changed |= slider_float("Maximum value", &c.max_v, c.min_v, 100, "%.0f%%");
                changed |= slider_float("Color horizontal offset", &c.offset_x, -1024, 1024, "%.1f px");
                changed |= slider_float("Color vertical offset", &c.offset_y, -1024, 1024, "%.1f px");
                hint("Positive offsets move right/down. Color offsets stay inside the image or selected box. "
                     "On the highest row, ties favor the pixel nearest the crosshair horizontally.");
                changed |= ImGui::Checkbox("Show color aim in preview", &c.preview);
                if (c.mode == 1) {
                    int units = settings.input_size / 32;
                    if (slider_int("Capture size", &units, 1, 32, "%d x 32 px")) {
                        settings.input_size = units * 32;
                        changed = true;
                    }
                    hint("FrameSender follows this size automatically. Manual senders keep their own "
                         "resolution. Model class and confidence filters are unused.");
                }
            }
            ImGui::BeginDisabled(c.mode == 1);
            section("Detection filters", "Choose which model detections can become targets.");
            changed |= percent_slider("Minimum confidence", settings.confidence);
            hint("Higher values reject uncertain detections.");
            std::string selected_class = settings.classes.empty() ? "All classes" : "Custom selection";
            if (settings.classes.size() == 1 && size_t(settings.classes[0]) < names.size())
                selected_class = names[settings.classes[0]];
            if (begin_combo("Target class", selected_class.c_str())) {
                if (ImGui::Selectable("All classes", settings.classes.empty())) {
                    settings.classes.clear();
                    settings.selected_class_names.clear();
                    class_text.clear();
                    changed = true;
                }
                for (size_t i = 0; i < names.size(); ++i) {
                    ImGui::PushID(int(i));
                    if (ImGui::Selectable(names[i].c_str(), settings.classes == std::vector<int>{int(i)})) {
                        settings.classes = {int(i)};
                        settings.selected_class_names = {names[i]};
                        class_text = std::to_string(i);
                        changed = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            if (names.empty())
                hint("Object names appear automatically after the model loads. "
                     "Advanced detection filters also accept class IDs.");

            int selection = settings.highest_confidence ? 1 : 0;
            if (combo("Target priority", &selection, "Closest to crosshair\0Highest confidence\0")) {
                settings.highest_confidence = selection == 1;
                changed = true;
            }
            section("Class preference", "Prefer a class while keeping the normal target class as fallback.");
            auto& preference = settings.class_preference;
            std::string preferred_label = preference.class_id < 0 ? "Off"
                                          : size_t(preference.class_id) < names.size()
                                              ? names[size_t(preference.class_id)]
                                              : "Class " + std::to_string(preference.class_id);
            if (begin_combo("Preferred class", preferred_label.c_str())) {
                if (ImGui::Selectable("Off", preference.class_id < 0)) {
                    preference.class_id = -1;
                    preference.class_name.clear();
                    changed = true;
                }
                for (size_t i = 0; i < names.size(); ++i) {
                    ImGui::PushID(int(i));
                    if (ImGui::Selectable(names[i].c_str(), preference.class_id == int(i))) {
                        preference.class_id = int(i);
                        preference.class_name = names[i];
                        changed = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            if (names.empty()) {
                if (number_input("Preferred class ID", &preference.class_id)) {
                    preference.class_name.clear();
                    changed = true;
                }
                hint("-1 turns preference off. Class names appear after the model loads.");
            }
            if (preference.class_id >= 0) {
                changed |= combo("Preference type", &preference.mode,
                                 "Whenever available\0Near the normal target\0");
                if (preference.mode == 1) {
                    changed |= slider_float("Maximum association distance", &preference.max_distance, 0, 512,
                                            "%.0f px");
                    hint("Choose player as Target class and head as Preferred class. A head's center "
                         "must be inside the selected player's box or within this distance of its edge. "
                         "A head near another player does not change which player is selected.");
                } else
                    hint("An eligible preferred detection takes priority anywhere in the search area. "
                         "Otherwise the normal target class and priority apply.");
                hint("Preference can add a class outside the normal class filter. Confidence and search "
                     "radius still apply. Near mode needs a normal target of a different class.");
            }
            ImGui::EndDisabled();
            section("Aim area (FOV)", "Sets how far from the crosshair Receiver looks for targets.");
            changed |= slider_float("Search radius", &settings.fov_radius, 0, 1024, "%.0f px");
            if (ImGui::CollapsingHeader("Change radius while holding a button")) {
                changed |= ImGui::Checkbox("Use a second search radius", &t.dynamic_fov);
                ImGui::BeginDisabled(!t.dynamic_fov);
                int button = t.fov_button - 1;
                if (combo("Radius-change button", &button, mouse_buttons,
                          settings.mouse_backend != 0 ? 5 : 8)) {
                    t.fov_button = button + 1;
                    changed = true;
                }
                changed |= slider_float("Radius while held", &t.held_radius, 1, 1024, "%.0f px");
                ImGui::EndDisabled();
                hint("Releasing this button restores the normal radius. This button does not activate "
                     "assistance.");
            }
            if (ImGui::CollapsingHeader("Advanced detection filters")) {
                changed |= slider_float("Duplicate-box threshold", &settings.nms_iou, 0, 1, "%.2f IoU");
                hint("Combines overlapping detections of the same class. The default is 0.45.");
                if (input_string("Class IDs (comma-separated)", class_text)) {

                    try {
                        std::vector<int> ids;
                        std::stringstream text(class_text);
                        std::string part;
                        while (std::getline(text, part, ',')) {
                            size_t used = 0;
                            int id = std::stoi(part, &used);
                            if (part.find_first_not_of(" \t", used) != std::string::npos || id < 0 ||
                                id > 9999)
                                throw std::runtime_error("Invalid object ID");
                            ids.push_back(id);
                        }
                        settings.classes = std::move(ids);
                        settings.selected_class_names.clear();
                        changed = true;
                    } catch (...) {
                        error = "Use object numbers separated by commas, or leave the field empty for "
                                "all types.";
                    }
                }
            }
            if (columns)
                ImGui::TableNextColumn();
            section("Target tracking");
            ImGui::BeginDisabled(c.mode == 1);
            changed |= ImGui::Checkbox("Keep current target", &settings.persistence);
            static const auto hold_hint = "Follows the same object as it moves and waits up to " +
                                          std::to_string(receiver::TrackingSettings::target_reacquire_ms) +
                                          " ms for a fresh match before switching.";
            hint(hold_hint.c_str());
            if (settings.persistence) {
                changed |= slider_float("Match distance", &t.sticky_distance, 0, 500, "%.0f px");
                hint("Distance from the expected target position. 0 uses box overlap.");
                if (ImGui::CollapsingHeader("Advanced target matching"))
                    changed |= slider_float("Required box overlap", &settings.persistence_iou, .01f, 1, "%.2f IoU");
            }
            ImGui::EndDisabled();
            section("Aim point inside the box",
                    "Percentages position the point within each selected detection.");
            if (ImGui::Button("Box center")) {
                settings.aim_x = settings.aim_y = .5f;
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Upper center")) {
                settings.aim_x = .5f;
                settings.aim_y = .25f;
                changed = true;
            }
            changed |= percent_slider("Horizontal position", settings.aim_x);
            changed |= percent_slider("Vertical position", settings.aim_y);
            if (ImGui::CollapsingHeader("Fine-tune with pixel offsets")) {
                changed |= slider_float("Horizontal offset", &settings.offset_x, -1024, 1024, "%.0f px");
                changed |= slider_float("Vertical offset", &settings.offset_y, -1024, 1024, "%.0f px");
                hint("Offsets are added after the box position. Positive values move right or down.");
            }
            if (ImGui::CollapsingHeader("Custom crosshair location")) {
                bool center = settings.reference_x < 0 && settings.reference_y < 0;
                if (ImGui::Checkbox("Use the image center", &center)) {
                    settings.reference_x = center ? -1 : stats.width > 0 ? stats.width * .5f : 160;
                    settings.reference_y = center ? -1 : stats.height > 0 ? stats.height * .5f : 160;
                    changed = true;
                }
                if (!center) {
                    changed |= number_input("Crosshair X", &settings.reference_x);
                    changed |= number_input("Crosshair Y", &settings.reference_y);
                    hint("Coordinates use the received image. -1 follows the center on that axis.");
                }
            }
            section("Movement prediction", "Aim ahead of a moving target using its recent positions.");
            changed |= ImGui::Checkbox("Predict target movement", &t.prediction);
            if (t.prediction) {
                changed |= combo("Prediction method", &t.prediction_method,
                                 "Kalman filter\0Smoothed velocity\0Recent velocity average\0");
                changed |= slider_float("Look-ahead time", &t.lead_ms, 0, 300, "%.0f ms");
                changed |= slider_float("Maximum lead distance", &t.max_lead, 0, 500, "%.0f px");
                if (ImGui::CollapsingHeader("Advanced prediction tuning")) {
                    changed |= slider_float("Lead multiplier", &t.lead_multiplier, 0, 5, "%.2fx");
                    if (t.prediction_method == 1)
                        changed |=
                            slider_float("Velocity smoothing", &t.velocity_smoothing_ms, 1, 200, "%.0f ms");
                }
            }
            hint("Prediction only applies to visible detections. Too much lead can overshoot.");
            if (columns)
                ImGui::EndTable();
        }

        if (rendered_page == Page::movement) {

            auto& h = settings.humanization;
            auto& d = settings.direction;
            const bool columns = setting_columns("Movement groups");
            section("Sensitivity", "How strongly the mouse corrects the distance to the aim point.");
            changed |= slider_float("Horizontal sensitivity", &settings.gain_x, 0, 2, "%.2f");
            changed |= slider_float("Vertical sensitivity", &settings.gain_y, 0, 2, "%.2f");
            section("Smoothing", "Reduce sudden changes between corrections.");
            ImGui::BeginDisabled(h.uses_minimum_jerk());
            int smoothing = h.ema_enabled ? 2 : settings.smoothing_ms > 0 ? 1 : 0;
            if (combo("Smoothing method", &smoothing,
                      "None\0Time-based\0Exponential moving average (EMA)\0")) {
                h.ema_enabled = smoothing == 2;
                if (smoothing == 0)
                    settings.smoothing_ms = 0;
                if (smoothing == 1 && settings.smoothing_ms == 0)
                    settings.smoothing_ms = 20;
                changed = true;
            }
            if (smoothing == 1)
                changed |= slider_float("Smoothing time", &settings.smoothing_ms, 1, 100, "%.0f ms");
            if (smoothing == 2)
                changed |= slider_float("EMA response", &h.ema_alpha, .01f, 1, "%.2f");
            ImGui::EndDisabled();
            if (h.uses_minimum_jerk())
                hint("Minimum jerk sets its response using the planning horizon in Movement path.");
            else
                hint("Longer smoothing times or lower EMA response make movement smoother and slower to react.");
            section("Correction limits", "Limit individual movements and ignore tiny remaining errors.");
            changed |= slider_int("Maximum correction per update", &settings.max_step, 1, 127, "%d counts");
            changed |= slider_float("Dead zone around aim point", &settings.deadzone, 0, 20, "%.1f px");
            hint("Counts are mouse movement units. Pixels refer to the received image.");
            if (ImGui::Button("Reset movement settings")) {
                h = {};
                d = {};
                settings.gain_x = settings.gain_y = .2f;
                settings.smoothing_ms = 0;
                settings.deadzone = 1;
                settings.max_step = 32;
                changed = true;
            }
            hint("Resets sensitivity, smoothing, limits, path, and direction settings.");
            section(
                "Calibration",
                "Measure how mouse counts move pixels. Calibration makes small movements without clicking.");
            ImGui::TextUnformatted(calibration_status.message.c_str());
            if (stats.calibration_only)
                hint("This is a calibration session. Stop the session and start a regular session to enable "
                     "tracking.");
            if (settings.calibration.verified)
                ImGui::Text("Landing error %.2f px; return error %.2f px; range +/- %d counts",
                            settings.calibration.error_px, settings.calibration.return_error_px,
                            settings.calibration.max_counts);
            if (!calibration_status.error.empty())
                hint(calibration_status.error.c_str());
            static int calibration_context = 0, calibration_method = 0;
            ImGui::BeginDisabled(passive_selected || settings.mouse_backend != 0 || stats.model_loading || stats.benchmarking ||
                                 calibration_status.operation_active);
            if (ImGui::Button("Calibrate...")) {
                calibration_context = settings.calibration.context;
                ImGui::OpenPopup("Calibrate mouse");
            }
            ImGui::EndDisabled();
            if (calibration_status.running) {
                ImGui::ProgressBar(calibration_status.total
                                       ? float(calibration_status.completed) / calibration_status.total
                                       : 0);
                if (ImGui::Button("Cancel calibration"))
                    app.cancel_calibration();
            }
            if (ImGui::BeginPopupModal("Calibrate mouse", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::TextWrapped("Leave the mouse still during measurement. For a rotating view, use a "
                                   "stationary textured scene.");
                ImGui::BeginDisabled(passive_selected || calibration_status.running);
                combo("Calibration context", &calibration_context,
                      "Desktop cursor\0Fixed crosshair / rotating view\0");
                ImGui::RadioButton("Automatic", &calibration_method, 0);
                ImGui::SameLine();
                ImGui::RadioButton("Manual", &calibration_method, 1);
                if (calibration_method == 0) {
                    ImGui::TextWrapped(calibration_context == 0
                                           ? "Automatic desktop calibration requires cursor feedback from an "
                                             "updated FrameSender on the target computer."
                                           : "Automatic view calibration measures background movement and "
                                             "rejects inconsistent or low-texture scenes.");
                    if (ImGui::Button("Start automatic calibration")) {
                        try {
                            app.start_calibration(settings, calibration_context);
                            error.clear();
                        } catch (const std::exception& e) {
                            error = e.what();
                        }
                    }
                } else {
                    auto& record = settings.calibration;
                    bool manual_changed =
                        ImGui::InputDouble("Horizontal pixels per count", &record.xx, .01, .1, "%.4f");
                    manual_changed |=
                        ImGui::InputDouble("Vertical pixels per count", &record.yy, .01, .1, "%.4f");
                    manual_changed |=
                        ImGui::InputDouble("Horizontal response to Y", &record.xy, .01, .1, "%.4f");
                    manual_changed |=
                        ImGui::InputDouble("Vertical response to X", &record.yx, .01, .1, "%.4f");
                    manual_changed |= ImGui::InputInt("Measured range in counts", &record.max_counts);
                    manual_changed |=
                        ImGui::InputDouble("Allowed error in pixels", &record.tolerance_px, .1, 1, "%.1f");
                    if (manual_changed) {
                        record.context = calibration_context;
                        record.verified = false;
                        record.method = "manual";
                        changed = true;
                    }
                    ImGui::TextWrapped(
                        "Enter signed measured response values, then verify them with movement-only probes.");
                }
                if (ImGui::Button("Verify calibration")) {
                    try {
                        app.start_calibration(settings, calibration_context, true);
                        error.clear();
                    } catch (const std::exception& e) {
                        error = e.what();
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Clear calibration")) {
                    settings.calibration = {};
                    changed = true;
                    app.clear_calibration();
                }
                ImGui::EndDisabled();
                ImGui::TextWrapped("%s", calibration_status.message.c_str());
                if (!calibration_status.error.empty())
                    ImGui::TextWrapped("%s", calibration_status.error.c_str());
                if (calibration_status.running && ImGui::Button("Cancel"))
                    app.cancel_calibration();
                if (ImGui::Button("Close"))
                    ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            if (columns)
                ImGui::TableNextColumn();
            section("Movement path", "Shape each correction as it approaches the target.");
            changed |= ImGui::Checkbox("Customize movement path", &h.enabled);
            ImGui::BeginDisabled(!h.enabled);
            changed |= combo("Path style", &h.path,
                             "Straight\0Curved (Bezier)\0Gradual acceleration\0Slower near the "
                             "target\0Smooth random variation\0ABCurves\0ABCurves (additive)\0Minimum jerk\0");
            if (h.path == 1)
                changed |= percent_slider("Curve strength", h.curve);
            if (h.path == 1 || h.path == 2)
                changed |= slider_float("Ramp-up duration", &h.duration_ms, 10, 1000, "%.0f ms");
            if (h.path == 2)
                changed |= slider_float("Acceleration exponent", &h.exponent, 1, 5);
            if (h.path == 3)
                changed |= slider_float("Slow-down distance", &h.adaptive_distance, 1, 500, "%.0f px");
            if (h.path == 4) {
                changed |= slider_float("Smooth variation strength", &h.noise, 0, 20, "%.1f counts");
                changed |= slider_float("Smooth variation interval", &h.noise_period_ms, 10, 1000, "%.0f ms");
            }
            if (h.path == receiver::HumanizationSettings::abcurves_path) {
                if (slider_float("ABCurves outer radius", &h.abcurves_range_px, 1, 512, "%.0f px")) {
                    h.abcurves_inner_px = std::min(h.abcurves_inner_px, h.abcurves_range_px - 1);
                    changed = true;
                }
                ImGui::BeginDisabled(h.abcurves_range_px <= 1);
                changed |= slider_float("ABCurves inner radius", &h.abcurves_inner_px, 0,
                                        h.abcurves_range_px - 1, "%.0f px");
                ImGui::EndDisabled();
                changed |= slider_float("ABCurves steering angle", &h.abcurves_angle_deg, .5f, 90, "%.1f deg");
                hint("The angle applies between the two radii. Inside the inner radius, any "
                     "movement is redirected toward the target. Set it to 0 px to disable.");
                hint("Install ABCurves 2 and use a Pi proxy with two-radius steering support.");
                if (!stats.movement_status.empty())
                    ImGui::TextWrapped("%s", stats.movement_status.c_str());
            } else if (h.path == receiver::HumanizationSettings::abcurves_trajectory_path) {
                hint("Uses recent physical input to predict a 320 ms path and adds corrections "
                     "while activation is held, including when the mouse is still.");
                hint("Install ABCurves 2 and use a Pi proxy with live physical report history.");
                if (!stats.movement_status.empty())
                    ImGui::TextWrapped("%s", stats.movement_status.c_str());
            } else if (h.path == receiver::HumanizationSettings::minimum_jerk_path) {
                changed |= slider_float("Planning horizon", &h.minimum_jerk_ms,
                                        receiver::HumanizationSettings::minimum_jerk_min_ms,
                                        receiver::HumanizationSettings::minimum_jerk_max_ms, "%.0f ms");
                hint("Replans from the current movement on each fresh frame. Shorter horizons respond faster.");
            } else if (ImGui::CollapsingHeader("Random jitter")) {
                changed |= slider_float("Jitter amount", &h.jitter, 0, 20, "%.1f counts");
                changed |= slider_float("Jitter interval", &h.jitter_interval_ms, 8, 250, "%.0f ms");
                hint("0 removes jitter. Extra variation can reduce accuracy.");
            }
            ImGui::EndDisabled();
            section("Direction-based aim assist",
                    "Change correction strength based on your physical mouse movement.");
            const bool additive = h.uses_abcurves_trajectory();
            ImGui::BeginDisabled(settings.mouse_backend == 2 || additive);
            changed |= ImGui::Checkbox("Adapt to my mouse direction", &d.enabled);
            ImGui::EndDisabled();
            if (additive)
                hint("ABCurves (additive) uses physical input in its own forecast.");
            else if (settings.mouse_backend == 2)
                hint("MAKCU reports buttons but no physical motion totals. Directional assistance is "
                     "unavailable; sensitivity, smoothing, prediction and dynamic search area still work.");
            if (d.enabled && !additive) {
                changed |= combo("Assistance behavior", &d.mode,
                                 "Stronger when moving away\0Stronger when moving toward\0Different strength "
                                 "for left and right\0");
                changed |= percent_slider("Direction effect", d.strength);
                if (d.mode == 2) {
                    float left = d.left_strength * 100, right = d.right_strength * 100;
                    if (slider_float("Left-side strength", &left, 0, 200, "%.0f%%")) {
                        d.left_strength = left / 100;
                        changed = true;
                    }
                    if (slider_float("Right-side strength", &right, 0, 200, "%.0f%%")) {
                        d.right_strength = right / 100;
                        changed = true;
                    }
                }
                float slow = d.slow_strength * 100;
                if (slider_float("Strength at rest", &slow, 0, 200, "%.0f%%")) {
                    d.slow_strength = slow / 100;
                    changed = true;
                }
                changed |= slider_float("Low-speed threshold", &d.slow_speed, 1, 500, "%.0f counts/s");
                if (ImGui::CollapsingHeader("Advanced direction filtering"))
                    changed |= slider_float("Direction smoothing", &d.window_ms, 5, 100, "%.0f ms");
                if (!stats.motion_available)
                    hint("Waiting for physical mouse readings. Pi output requires motion telemetry.");
                else
                    ImGui::Text("Physical mouse speed: %.0f counts/s", stats.mouse_speed);
            }
            if (columns)
                ImGui::EndTable();
        }

        if (rendered_page == Page::auto_click) {

            const bool columns = setting_columns("Auto click groups");
            section("Automatic clicks", settings.color.mode == 1
                                           ? "Clicks when the selected color appears around the crosshair."
                                           : "Clicks when the crosshair stays on the selected target.");
            const bool tracking = settings.flick.mode == receiver::AimMode::tracking;
            if (!tracking)
                hint("Automatic clicking is available in Tracking mode.");
            ImGui::BeginDisabled(settings.mouse_backend != 0 || !tracking);
            changed |= ImGui::Checkbox("Enable triggerbot", &settings.trigger.enabled);
            ImGui::BeginDisabled(!settings.trigger.enabled);
            int repeat = settings.trigger.spray ? 1 : 0;
            if (combo("Click behavior", &repeat,
                      settings.color.mode == 1
                          ? "Once per continuous color match\0Repeat while colors surround crosshair\0"
                          : "Once per target\0Repeat while target stays centered\0")) {
                settings.trigger.spray = repeat == 1;
                changed = true;
            }
            int button = settings.trigger.button - 1;
            if (combo("Mouse button to click", &button, mouse_buttons, 8)) {
                settings.trigger.button = button + 1;
                changed = true;
            }
            if (settings.color.mode == 1) {
                section("Color match", "Requires matching pixels left, right and above the crosshair.");
                if (slider_int("Color scan distance", &settings.trigger.color_radius, 1, 1024, "%d px")) {
                    settings.trigger.color_tolerance =
                        std::min(settings.trigger.color_tolerance, settings.trigger.color_radius);
                    changed = true;
                }
                changed |= slider_int("Color scan tolerance", &settings.trigger.color_tolerance, 0,
                                      settings.trigger.color_radius, "%d px");
                hint("Distance limits each scan. Tolerance widens the horizontal and vertical strips. "
                     "Aim offsets do not move these scans. A match under the crosshair is not required.");
            }
            if (columns)
                ImGui::TableNextColumn();
            section("Click timing", "All times are measured in milliseconds.");
            changed |= slider_int("Wait before first click", &settings.trigger.delay_ms, 0, 1000, "%d ms");
            if (settings.trigger.spray)
                changed |=
                    slider_int("Time between clicks", &settings.trigger.interval_ms, 10, 1000, "%d ms");
            changed |= slider_int("Button hold duration", &settings.trigger.press_ms, 1, 1000, "%d ms");
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            section("Requirements and status",
                    "Assistance must be armed and active. Changing click settings disarms it.");
            if (settings.mouse_backend != 0)
                hint("Automatic clicks require Raspberry Pi output. Windows mouse output supports movement "
                     "only.");
            else
                hint("Requires current Pi telemetry with scheduled-click support. A physical hold on the "
                     "click button prevents another automatic click.");
            ImGui::TextWrapped("Status: %s", !settings.trigger.enabled      ? "Off"
                                             : stats.trigger_status.empty() ? "Waiting for activation"
                                                                            : stats.trigger_status.c_str());
            ImGui::Text("Clicks submitted: %llu", static_cast<unsigned long long>(stats.auto_triggered));
            if (ImGui::Button("Configure activation"))
                go_to(Page::activation);
            ImGui::SameLine();
            if (ImGui::Button("Configure target selection"))
                go_to(Page::targeting);
            if (columns)
                ImGui::EndTable();
        }

        if (rendered_page == Page::silent_aim) {
            const bool columns = setting_columns("Silent Aim groups");
            section("Silent Aim",
                    "Tap the activation button to aim at the selected target, left-click once, and return.");
            bool enabled = settings.flick.mode == receiver::AimMode::silent;
            ImGui::BeginDisabled(settings.mouse_backend != 0 || calibration_status.running ||
                                 calibration_status.operation_active);
            if (ImGui::Checkbox("Enable Silent Aim", &enabled))
                set_aim_mode(enabled ? receiver::AimMode::silent : receiver::AimMode::tracking);
            ImGui::EndDisabled();
            if (enabled)
                discrete_aim_settings(true);

            if (columns)
                ImGui::TableNextColumn();
            section("Setup and status",
                    "Requires Raspberry Pi output, a proxy with timed flick support, and a verified calibration.");
            if (passive_selected) {
                hint("Switch to an advanced session in Setup to use mouse control.");
                if (ImGui::Button("Open Setup"))
                    go_to(Page::connections);
            } else if (settings.mouse_backend != 0) {
                if (ImGui::Button("Choose mouse output"))
                    go_to(Page::connections);
            } else {
                if (stats.running)
                    ImGui::TextWrapped("Calibration: %s", calibration_status.message.c_str());
                if (ImGui::Button("Open calibration settings"))
                    go_to(Page::movement);
            }
            if (ImGui::CollapsingHeader("Legacy aim and return")) {
                ImGui::PushID("Legacy aim and return");
                hint("The original single-shot action is available in Aim assist mode.");
                ImGui::BeginDisabled(settings.mouse_backend != 0 ||
                                     settings.flick.mode != receiver::AimMode::tracking ||
                                     calibration_status.running || calibration_status.operation_active);
                changed |= ImGui::Checkbox("Enable legacy aim and return", &settings.return_action.enabled);
                int click_button = settings.return_action.button - 1;
                if (combo("Mouse button to click", &click_button, mouse_buttons, 8)) {
                    settings.return_action.button = click_button + 1;
                    changed = true;
                }
                changed |= slider_int("Settle before click", &settings.return_action.settle_ms, 0, 1000, "%d ms");
                changed |=
                    slider_int("Action press duration", &settings.return_action.press_ms, 1, 1000, "%d ms");
                changed |=
                    slider_int("Delay before return", &settings.return_action.return_delay_ms, 0, 1000, "%d ms");
                changed |= ImGui::Checkbox("Verify desktop position before clicking",
                                           &settings.return_action.verified_target);
                static double test_pixel_x = 0, test_pixel_y = 0;
                static bool test_desktop_coordinates = true;
                ImGui::Checkbox("Test uses desktop coordinates", &test_desktop_coordinates);
                field_label("Test target X");
                ImGui::InputDouble("##test-x", &test_pixel_x, 1, 10, "%.0f");
                field_label("Test target Y");
                ImGui::InputDouble("##test-y", &test_pixel_y, 1, 10, "%.0f");
                if (ImGui::Button("Use image center")) {
                    test_desktop_coordinates = false;
                    test_pixel_x = stats.width / 2.0;
                    test_pixel_y = stats.height / 2.0;
                }
                ImGui::BeginDisabled(!stats.running || !settings.calibration.verified ||
                                     !calibration_status.supported);
                if (ImGui::Button("Test movement only")) {
                    try {
                        app.move_click_return(test_pixel_x, test_pixel_y, test_desktop_coordinates, false);
                        error.clear();
                    } catch (const std::exception& e) {
                        error = e.what();
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Test click and return")) {
                    try {
                        app.move_click_return(test_pixel_x, test_pixel_y, test_desktop_coordinates, true);
                        error.clear();
                    } catch (const std::exception& e) {
                        error = e.what();
                    }
                }
                ImGui::EndDisabled();
                ImGui::EndDisabled();
                if (!calibration_status.operation.empty())
                    ImGui::TextWrapped("Last operation: %s", calibration_status.operation.c_str());
                hint("USB completion does not guarantee that an application processed the click at the "
                     "intermediate position.");
                ImGui::PopID();
            }
            if (columns)
                ImGui::EndTable();
        }

        if (rendered_page == Page::preview) {

            const bool columns = ImGui::BeginTable("Preview layout", 2, ImGuiTableFlags_SizingStretchProp);
            if (columns) {
                ImGui::TableSetupColumn("Window controls", ImGuiTableColumnFlags_WidthStretch, 1.3f);
                ImGui::TableSetupColumn("Overlay controls", ImGuiTableColumnFlags_WidthStretch, 1.f);
                ImGui::TableNextColumn();
            }
            section("Preview window", "View the video and overlays in a separate, resizable window.");
            if (passive_selected) {
                hint("Preview only displays raw video in Setup. The separate overlay window is off.");
                if (ImGui::Button("View raw video in Setup"))
                    go_to(Page::connections);
            }
            ImGui::BeginDisabled(passive_selected);
            changed |= ImGui::Checkbox("Show video window", &settings.preview);
            hint("Show preview brings this window to the front. Closing it turns this option off.");
            if (!receiving)
                hint(stats.running ? "Waiting for fresh video. The preview may show the last received frame."
                                   : "Start the session to receive video.");
            if (simulate)
                hint("Practice shows a fixed example detection; it does not run the model.");
            if (stats.inferred)
                ImGui::Text("%d x %d | %llu frames processed", stats.width, stats.height,
                            static_cast<unsigned long long>(stats.inferred));
            if (columns)
                ImGui::TableNextColumn();
            auto& v = settings.visual;
            section("Overlay content", "These controls change the preview drawing, not target selection.");
            changed |= ImGui::Checkbox("Detection boxes", &v.boxes);
            changed |= ImGui::Checkbox("Search-area circle", &v.fov);
            changed |= ImGui::Checkbox("Confidence labels", &v.confidence);
            changed |= ImGui::Checkbox("Lines to detected targets", &v.tracers);
            if (v.tracers)
                changed |= combo("Line starting point", &v.tracer_origin,
                                 "Bottom of image\0Image center\0Top of image\0");
            section("Overlay appearance", "Colors and sizes are saved with your settings.");
            changed |= slider_float("Overlay opacity", &v.opacity, .1f, 1, "%.2f");
            changed |= slider_float("Line thickness", &v.thickness, 1, 6, "%.1f px");
            changed |= slider_float("Box corner radius", &v.corner_radius, 0, 30, "%.0f px");
            changed |= slider_float("Label text size", &v.font_size, 10, 32, "%.0f px");
            changed |= ImGui::ColorEdit3("Target color", v.box_color.data(), ImGuiColorEditFlags_NoInputs);
            changed |=
                ImGui::ColorEdit3("Search-area color", v.fov_color.data(), ImGuiColorEditFlags_NoInputs);
            if (ImGui::Button("Change search radius"))
                go_to(Page::targeting);
            ImGui::EndDisabled();
            if (columns)
                ImGui::EndTable();
        }

        if (rendered_page == Page::capture) {

            const bool columns = setting_columns("Capture groups");
            section("Image capture", "Save the video images Receiver actually processes.");
            changed |= ImGui::Checkbox("Save received images", &settings.collection.enabled);
            changed |= input_string("Output folder", settings.collection.directory);
            float interval = settings.collection.interval_ms / 1000.f;
            if (slider_float("Time between saved images", &interval, .1f, 10, "%.1f s")) {
                settings.collection.interval_ms = int(std::round(interval * 1000));
                changed = true;
            }
            hint("Capture runs during a session, including while assistance is disarmed. Short intervals can "
                 "reduce processing speed.");
            if (columns)
                ImGui::TableNextColumn();
            section("Training labels", "Optionally save the model's boxes and class IDs beside each image.");
            changed |= ImGui::Checkbox("Save YOLO labels with each image", &settings.collection.auto_label);
            hint("Images go in images/ as lossless PPM files. Labels go in labels/ as normalized YOLO text "
                 "files. Predictions need review before training.");
            section("Capture status",
                    "Save images from the selected video source at the collection interval.");
            ImGui::Text("Capture: %s", !settings.collection.enabled ? "Off"
                                       : stats.running              ? "Saving received images"
                                                                    : "Waiting for a session");
            ImGui::Text("Images saved: %llu", static_cast<unsigned long long>(stats.collected_frames));
            if (!stats.collection_error.empty())
                ImGui::TextWrapped("Capture error: %s", stats.collection_error.c_str());
            if (ImGui::Button("View incoming video"))
                go_to(Page::preview);
            if (columns)
                ImGui::EndTable();
        }

        if (rendered_page == Page::profiles) {

            section("Save and restore profiles",
                    "Save detection settings and mouse preferences. Machine setup stays in setup.json. "
                    "Mouse control is never turned on by loading a file.");
            ImGui::BeginDisabled(busy() || stats.model_loading || stats.benchmarking);
            if (ImGui::Button("Import Aimmy config...", ImVec2(190, 36)) || file_dialog.ready("import")) {
                if (auto path = file_dialog.choose(window, false, 3, "import")) {
                    try {
                        auto imported = receiver::import_aimmy(*path, settings);
                        app.arm(false);
                        settings = imported.settings;
                        import_notes = std::move(imported.notes);
                        profile.clear();
                        changed = true;
                        notice = "Aimmy settings imported. Review the import details in Profiles.";
                        error.clear();
                    } catch (const std::exception& e) {
                        error = e.what();
                    }
                }
            }
            ImGui::EndDisabled();
            if (!import_notes.empty() &&
                ImGui::CollapsingHeader("Import details", ImGuiTreeNodeFlags_DefaultOpen))
                for (const auto& note : import_notes)
                    hint(note.c_str());
            if (ImGui::Button("Save profile as...", ImVec2(190, 36)) || file_dialog.ready("save")) {
                if (auto path = file_dialog.choose(window, true, 0, "save")) {
                    try {
                        receiver::save_settings(preferences.apply_setup(settings), *path);
                        profile = *path;
                        preferences.add_directory(std::filesystem::absolute(*path).parent_path(), false);
                        library_updated = 0;
                        mark_preferences();
                        notice = "Settings saved.";
                        error.clear();
                    } catch (const std::exception& e) {
                        error = e.what();
                    }
                }
            }
            ImGui::Spacing();
            hint("Your latest settings restore automatically next time. Mouse control always starts off.");
            ImGui::BeginDisabled(busy() || stats.model_loading || stats.benchmarking);
            if (ImGui::Button("Load profile...", ImVec2(190, 36)) || file_dialog.ready("profile"))
                if (auto path = file_dialog.choose(window, false, 0, "profile"))
                    open_profile(*path);
            input_string("Search profiles", profile_filter);
            for (const auto& item : library)
                if (!item.model && matches(item.name, profile_filter)) {
                    ImGui::PushID(item.path.string().c_str());
                    if (ImGui::Selectable(item.name.c_str(), item.path.string() == profile))
                        open_profile(item.path.string());
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", item.path.string().c_str());
                    ImGui::PopID();
                }
            ImGui::EndDisabled();
            hint("Profiles use this machine's network and runtime setup from setup.json.");
            if (!profile.empty()) {
                ImGui::Spacing();
                hint("Current settings file");
                ImGui::TextWrapped("%s", profile.c_str());
            }
        }

        if (rendered_page == Page::preferences) {

            const bool columns = setting_columns("App groups");
            section("Window and theme", "Preferences for the Receiver application window.");
            changed |= ImGui::Checkbox("Keep Receiver above other windows", &settings.ui.always_on_top);
            ImGui::BeginDisabled(!windows_desktop);
            changed |= ImGui::Checkbox("Hide Receiver from screen capture", &settings.ui.stream_guard);
            ImGui::EndDisabled();
            hint(windows_desktop ? "Capture exclusion depends on Windows and the recording software."
                                 : "Capture exclusion is unavailable on Linux.");
            changed |= ImGui::ColorEdit3("Interface accent color", settings.ui.accent.data(),
                                         ImGuiColorEditFlags_NoInputs);
            if (columns)
                ImGui::TableNextColumn();
            section("Keyboard shortcuts",
                    windows_desktop
                        ? "Ctrl+Alt shortcuts and the Delete stop key work outside Receiver on Windows."
                        : "Local keyboard shortcuts apply while Receiver has focus on Linux.");
            ImGui::TextUnformatted("Delete  -  Disable mouse control");
            ImGui::TextUnformatted("Q / E   -  Previous / next settings page");
            changed |= ImGui::Checkbox("Enable next-model shortcut", &settings.ui.model_switch);
            ImGui::Text("Next model: %s", gui.key_name(settings.ui.model_switch_key).c_str());
            if (ImGui::Button(capture_model_key ? "Press a key (Esc cancels)" : "Change model shortcut"))
                capture_model_key = !capture_model_key;
            hint("Cycles the model library and disarms assistance. Choose a key not already used below.");
            ImGui::TextWrapped("Ctrl+Alt: A Arm, F10 Disarm, V Show preview, H Hide preview, "
                               "U Status, Q/E Previous/next page, or your chosen next-model key.");
            if (!smoke && !demo) {
                ImGui::Spacing();
                remote.render(settings.bind_ip, [&] { app.end_shortcut_arm(); });
            }
            if (columns)
                ImGui::EndTable();
        }

        if (rendered_page == Page::diagnostics) {
            constexpr size_t capture_to_detection_row = 6;
            if (current_ns >= next_timing_refresh) {
                const auto samples = app.stats();
                const std::array series{&samples.reassembly, &samples.control_handoff, &samples.upload,
                                        &samples.inference, &samples.postprocess, &samples.submit,
                                        &samples.capture_to_detection, &samples.receiver_total};
                for (size_t i = 0; i < series.size(); ++i) {
                    timings[i] = series[i]->percentiles();
                    timing_counts[i] = series[i]->count;
                }
                latency[graph++ % latency.size()] = float(timings.back()[1]);
                next_timing_refresh = current_ns + 250'000'000;
            }
            section("Session performance");
            if (settings.color.mode == 1) {
                ImGui::TextUnformatted("HSV color targeting");
            } else {
                const auto detection_span = stats.last_detection_ns - stats.first_detection_ns;
                if (receiving && stats.detection_frames > 1 && detection_span > 0)
                    ImGui::Text("%s  %.1f FPS (session average)", simulate ? "Practice detections" : "Detections",
                                double(stats.detection_frames - 1) * 1e9 / detection_span);
                else
                    ImGui::TextUnformatted("Detection rate  Waiting for samples");
                if (stats.running && timing_counts[capture_to_detection_row])
                    ImGui::Text("Capture to detection  %.2f ms p95", timings[capture_to_detection_row][1]);
                else
                    ImGui::TextUnformatted("Capture to detection  Waiting for samples");
            }
            ImGui::Text("Stale frames or results  %llu   |   Expired network frames  %llu",
                        static_cast<unsigned long long>(stats.stale),
                        static_cast<unsigned long long>(stats.network.expired));
            if (simulate)
                hint("Practice measures the video and control paths with example detections.");
            ImGui::Spacing();

            if (ImGui::BeginTabBar("Diagnostic views")) {
                if (ImGui::BeginTabItem("Setup checks")) {

                    section("Check your setup",
                            "Run the checks below without a Pi. Starting tests stops your "
                            "current session. Automatic checks never move your real cursor.");
                    auto launch = [&](std::vector<bool> chosen) {
                        app.arm(false);
                        auto opts = test_options;
                        operation = std::async(std::launch::async, [&, chosen, opts] {
                            app.stop();
                            test_hub.start(chosen, opts);
                        });
                    };
                    ImGui::BeginDisabled(passive_selected || busy() || test_hub.running());
                    if (ImGui::Button("Run selected checks", ImVec2(180, 36)))
                        launch(test_selection);
                    ImGui::SameLine();
                    if (ImGui::Button("Run all checks", ImVec2(160, 36)))
                        launch(std::vector<bool>(test_selection.size(), true));
                    ImGui::EndDisabled();
                    if (test_hub.running()) {
                        ImGui::SameLine();
                        if (ImGui::Button("Cancel tests", ImVec2(140, 36)))
                            test_hub.cancel();
                        hint("Tests are running in separate processes. You can read results while they "
                             "finish.");
                    }
                    auto entries = test_hub.entries();
                    if (ImGui::BeginTable("Automatic checks", 4,
                                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                              ImGuiTableFlags_ScrollY,
                                          ImVec2(0, 280))) {
                        ImGui::TableSetupColumn("Use", ImGuiTableColumnFlags_WidthFixed, 40);
                        ImGui::TableSetupColumn("Check", ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableSetupColumn("Result", ImGuiTableColumnFlags_WidthFixed, 110);
                        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 70);
                        ImGui::TableSetupScrollFreeze(0, 1);
                        ImGui::TableHeadersRow();
                        for (size_t i = 0; i < entries.size(); ++i) {
                            auto& entry = entries[i];
                            ImGui::PushID(int(i));
                            ImGui::TableNextRow();
                            ImGui::TableNextColumn();
                            bool checked = test_selection[i];
                            if (ImGui::Checkbox("##use", &checked))
                                test_selection[i] = checked;
                            ImGui::TableNextColumn();
                            if (ImGui::Selectable(entry.name.c_str(), selected_test == int(i)))
                                selected_test = int(i);
                            if (ImGui::IsItemHovered())
                                ImGui::SetTooltip("%s", entry.description.c_str());
                            ImGui::TableNextColumn();
                            auto color = entry.status == "Passed"   ? ImVec4(.3f, .85f, .65f, 1)
                                         : entry.status == "Failed" ? ImVec4(1, .5f, .45f, 1)
                                                                    : ImVec4(.8f, .8f, .8f, 1);
                            ImGui::TextColored(color, "%s", entry.status.c_str());
                            ImGui::TableNextColumn();
                            ImGui::BeginDisabled(busy() || test_hub.running());
                            if (ImGui::SmallButton("Run")) {
                                auto chosen = std::vector<bool>(entries.size(), false);
                                chosen[i] = true;
                                selected_test = int(i);
                                launch(chosen);
                            }
                            ImGui::EndDisabled();
                            ImGui::PopID();
                        }
                        ImGui::EndTable();
                    }
                    if (selected_test >= 0 && size_t(selected_test) < entries.size()) {
                        const auto& entry = entries[selected_test];
                        ImGui::Text("%s  |  %s  |  %.2f s", entry.name.c_str(), entry.status.c_str(),
                                    entry.seconds);
                        hint(entry.description.c_str());
                        ImGui::BeginChild("Test result details", ImVec2(0, 110), ImGuiChildFlags_Borders);
                        ImGui::TextWrapped("%s",
                                           entry.details.empty()
                                               ? "Select Run to see the result and its explanation here."
                                               : entry.details.c_str());
                        ImGui::EndChild();
                    }
                    if (ImGui::CollapsingHeader("Test settings and optional GPU checks")) {
                        ImGui::BeginDisabled(test_hub.running() || busy());
                        input_string("Python executable", test_options.python);
                        if (ImGui::Button("Choose Python...") || file_dialog.ready("python"))
                            if (auto file = file_dialog.choose(window, false, 2, "python"))
                                test_options.python = *file;
                        hint("The first four checks need no Python. The demo launcher fills this path "
                             "automatically. Optional checks require their model files and Python "
                             "dependencies.");
                        input_string("YOLO11n model file", test_options.model);
                        input_string("Reference image file", test_options.image);
                        input_string("CUDA NVRTC DLL", test_options.nvrtc);
                        input_string("GPU settings file", test_options.profile);
                        input_string("Raw RGB test image", test_options.raw);
                        number_input("Raw image width", &test_options.width);
                        number_input("Raw image height", &test_options.height);
                        ImGui::EndDisabled();
                    }
                    auto report = test_hub.report_path();
                    if (!report.empty()) {
                        hint("Detailed logs and a JSON report are saved here:");
                        ImGui::TextWrapped("%s", report.c_str());
                    }

                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Live status and timing")) {

                    section("Connection and output details");
                    ImGui::TextWrapped("%s | %s", stats.status.c_str(), stats.backend.c_str());
                    if (settings.frame_source == "local")
                        ImGui::Text("Video: local display %d | Timing: receiver clock",
                                    settings.capture_output);
                    else
                        ImGui::Text("Video: UDP | Sender timing: %s | Uncertainty: %.3f ms",
                                    stats.synchronized ? "ready" : "waiting", stats.clock_uncertainty_ms);
                    ImGui::Text("Last picture age bound: %.2f ms", stats.frame_age_ms);
                    ImGui::Text("Commands sent: %llu | Physical buttons: 0x%02x",
                                static_cast<unsigned long long>(stats.sent), stats.physical);
                    ImGui::Text("Desired persistent: 0x%02x", stats.injection.persistent_mask);
                    if (stats.pi_ready && stats.injection.has_upt3) {
                        ImGui::Text("Pi applied persistent: 0x%02x | Pi scheduled: 0x%02x | Poll: %u us",
                                    stats.injection.pi_applied_persistent_mask,
                                    stats.injection.pi_scheduled_mask, stats.injection.endpoint_poll_us);
                    } else {
                        ImGui::TextUnformatted(
                            "Pi applied/scheduled state: unavailable (fresh UPT3 required)");
                    }
                    ImGui::Text("Pending click commands: %llu",
                                static_cast<unsigned long long>(stats.injection.pending_clicks));
                    ImGui::Text(
                        "Submitted locally: %llu | Accepted by Pi: %llu | Completed by USB writer: %llu",
                        static_cast<unsigned long long>(stats.injection.click_submitted),
                        static_cast<unsigned long long>(stats.injection.click_accepted),
                        static_cast<unsigned long long>(stats.injection.click_completed));
                    ImGui::Text(
                        "Rejected before acceptance: %llu | Accepted then cancelled/failed: %llu",
                        static_cast<unsigned long long>(stats.injection.click_rejected_before_acceptance),
                        static_cast<unsigned long long>(stats.injection.click_accepted_failed));
                    ImGui::Text("Click retries: %llu | Response timeouts: %llu | QueueFull: %llu",
                                static_cast<unsigned long long>(stats.injection.click_retries),
                                static_cast<unsigned long long>(stats.injection.click_timeouts),
                                static_cast<unsigned long long>(stats.injection.click_queue_full));
                    ImGui::Text(
                        "Release retries: %llu | Superseded cancellations: %llu | Server-epoch resets: %llu",
                        static_cast<unsigned long long>(stats.injection.release_retries),
                        static_cast<unsigned long long>(stats.injection.release_superseded),
                        static_cast<unsigned long long>(stats.injection.click_epoch_resets));
                    ImGui::Text("Last release: %s | ReleaseAll: %s",
                                stats.injection.last_release_reason.c_str(),
                                stats.injection.last_release_all_state.c_str());
                    if (stats.pi_ready && stats.injection.has_upt3) {
                        ImGui::Text(
                            "Pi click totals accepted/completed: %u/%u | Active/queued sequences: %u/%u",
                            stats.injection.pi_accepted_click_total, stats.injection.pi_completed_click_total,
                            stats.injection.pi_active_sequences, stats.injection.pi_queued_sequences);
                        ImGui::Text(
                            "Pi output/pending depths: %u/%u | Physical reports received/submitted: %u/%u",
                            stats.injection.pi_output_queue_depth, stats.injection.pi_pending_synthetic_depth,
                            stats.injection.pi_physical_reports_received,
                            stats.injection.pi_physical_reports_submitted);
                        ImGui::Text("Pi superseded movement: %u | USB writer failures: %u",
                                    stats.injection.pi_superseded_synthetic,
                                    stats.injection.pi_writer_failures);
                    }
                    for (const auto& command : stats.injection.commands) {
                        ImGui::Text(
                            "Command %llu (%s, button %u): %s [accepted %u, completed %u/%u]",
                            static_cast<unsigned long long>(command.id),
                            command.operation == receiver::ClickOperation::release_all ? "ReleaseAll"
                                                                                       : "click",
                            unsigned(command.button), receiver::local_command_state_name(command.state),
                            command.accepted_clicks, command.completed_clicks, command.requested_clicks);
                    }
                    ImGui::Text("Frame pool: 28 MiB | GPU free at load: %.0f / %.0f MiB", stats.gpu_free_mib,
                                stats.gpu_total_mib);
                    ImGui::Text("Expired: %llu | Replaced: %llu | Stale: %llu",
                                static_cast<unsigned long long>(stats.network.expired),
                                static_cast<unsigned long long>(stats.replaced),
                                static_cast<unsigned long long>(stats.stale));
                    ImGui::Text("Invalid: %llu | Duplicates: %llu | Pool drops: %llu",
                                static_cast<unsigned long long>(stats.network.invalid),
                                static_cast<unsigned long long>(stats.network.duplicates),
                                static_cast<unsigned long long>(stats.network.pool_drops));
                    ImGui::Text("Oversized datagrams: %llu",
                                static_cast<unsigned long long>(stats.network.oversized));
                    section("Timing breakdown");
                    if (ImGui::BeginTable("Timings", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
                        for (auto label : {"Stage", "p50 ms", "p95 ms", "p99 ms"})
                            ImGui::TableSetupColumn(label);
                        ImGui::TableHeadersRow();
                        for (size_t row = 0; row < timings.size(); ++row) {
                            ImGui::TableNextRow();
                            ImGui::TableNextColumn();
                            ImGui::TextUnformatted(timing_labels[row]);
                            for (double percentile : timings[row]) {
                                ImGui::TableNextColumn();
                                if (timing_counts[row])
                                    ImGui::Text("%.3f", percentile);
                                else
                                    ImGui::TextUnformatted("-");
                            }
                        }
                        ImGui::EndTable();
                    }
                    hint("p50 is the median; p95 and p99 show slower cases. Practice skips the model, so its "
                         "timings "
                         "do not measure real detection speed.");
                    ImGui::PlotLines("p95 ms", latency.data(), int(latency.size()),
                                     int(graph % latency.size()), nullptr, 0, 50, ImVec2(0, 70));
                    if (ImGui::Button("Save performance report")) {
                        try {
                            app.export_metrics("metrics.csv");
                            notice = "Performance report saved to metrics.csv in the app folder.";
                            error.clear();
                        } catch (const std::exception& e) {
                            error = e.what();
                        }
                    }
                    hint("Timing ends when a command is sent. It does not measure when the other computer "
                         "actually "
                         "moves its cursor.");

                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
        }

        ImGui::PopItemWidth();
        ImGui::EndChild();
        ImGui::EndChild();
        if (changed) {
            try {
                receiver::validate(settings);
                if (stats.running)
                    app.configure(session_settings(settings));
                pending_preview_close = false;
                mark_preferences();
                error.clear();
            } catch (const std::exception& e) {
                error = e.what();
                settings = stats.running ? app.settings() : previous_settings;
            }
        }
        if (!passive_selected && settings.preview) {
            try {
                gui.open_preview(separate_preview, smoke);
                if (!separate_preview.update_options(settings.ui))
                    notice = "Windows could not apply capture exclusion to the separate preview.";
            } catch (const std::exception& e) {
                separate_preview.close();
                settings.preview = false;
                pending_preview_close = true;
                error = e.what();
            }
        } else {
            if (separate_preview.handle())
                separate_preview.close();
            texture.clear();
        }
        if (!smoke && !demo && !preset_session && preferences_dirty && !stats.model_loading && !stats.benchmarking &&
            !app.status().model_loading && !app.status().benchmarking && stats.error.empty() &&
            receiver::now_ns() - preferences_changed > 750'000'000) {
            try {
                preferences.save(settings, profile, names);
                preferences_dirty = false;
            } catch (const std::exception& e) {
                error = e.what();
                preferences_changed = receiver::now_ns();
            }
        }
        if (discovery_beacon) {
            auto discovery_settings = preferences.apply_setup(settings);
            discovery_beacon->configure(discovery_settings);
        }
        ImGui::End();
        file_dialog.render();
        ImGui::Render();
        if (gui.render()) {
            if (separate_preview.handle()) {
                try {
                    const auto picture = app.preview();
                    if (picture.frame)
                        texture.update(*picture.frame);
                    separate_preview.render({texture.id(), texture.w, texture.h}, picture, settings, stats,
                                            names, simulate);
                } catch (const std::exception& e) {
                    separate_preview.close();
                    pending_preview_close = true;
                    error = e.what();
                }
            }
            if (smoke && receiver::now_ns() - smoke_started > 3'000'000'000) {
                try {
                    gui.save_frame("gui-smoke.bmp");
                    if (separate_preview.handle())
                        gui.save_frame("gui-smoke-preview.bmp", &separate_preview);
                    auto result = app.status();
                    if (guided_smoke ? !(setup_delete_seen && !result.running && !result.armed && !result.sent)
                        : passive_smoke ? !(saw_waiting && saw_live && saw_stale && drew_passive_frame &&
                                          !result.running && !result.inferred && !result.sent && !result.pi_ready)
                                      : (!result.inferred || !result.pi_ready || !result.synchronized))
                        smoke_exit = 2;
                    app.export_metrics("gui-smoke-metrics.csv");
                    std::vector<std::string> visible;
                    for (const auto* item : visible_pages)
                        visible.emplace_back(item->slug);
                    for (const auto& item : settings_pages)
                        if (item.page == page) {
                            std::ofstream state("gui-smoke-state.json");
                            state << nlohmann::json{{"page", item.slug},
                                                    {"label", item.label},
                                                    {"visible", visible},
                                                    {"armed", result.armed},
                                                    {"session_preset", preset_session ? preset_session->name : ""},
                                                    {"session_frame_port", app.settings().frame_port},
                                                    {"header_arm", arm_label},
                                                    {"header_summary", session_summary},
                                                    {"header_top_right", summary_top_right},
                                                    {"header_right_gap", summary_right_gap},
                                                    {"preferred_class", settings.class_preference.class_id},
                                                    {"preference_type", settings.class_preference.mode},
                                                    {"color_mode", settings.color.mode},
                                                    {"preview_enabled", settings.preview},
                                                    {"preview_window_open", bool(separate_preview.handle())},
                                                    {"preview_frames", separate_preview.rendered_frames()},
                                                    {"preview_openings", separate_preview.openings()},
                                                    {"preview_width", separate_preview.width()},
                                                    {"preview_height", separate_preview.height()},
                                                    {"main_context_restored",
                                                     ImGui::GetCurrentContext() == main_gui},
                                                    {"gui_error", error},
                                                    {"passive_only", passive_selected},
                                                    {"passive_wide_layout", passive_wide_layout},
                                                    {"guided_step", int(setup_step)},
                                                    {"guided_video_checked", guided_video_checked},
                                                    {"guided_blocker", guided_blocker},
                                                    {"guided_delete_seen", setup_delete_seen},
                                                    {"passive_waiting", saw_waiting},
                                                    {"passive_live", saw_live},
                                                    {"passive_stale", saw_stale},
                                                    {"passive_inline", drew_passive_frame},
                                                    {"passive_sender_mismatch", saw_sender_mismatch},
                                                    {"passive_complete_frames", video.completed},
                                                    {"passive_error", video.error},
                                                    {"active_app_running", result.running},
                                                    {"active_app_inferred", result.inferred},
                                                    {"active_app_sent", result.sent},
                                                    {"width", ImGui::GetIO().DisplaySize.x},
                                                    {"navigation_overflow", navigation_overflow}}
                                         .dump(2);
                            break;
                        }
                } catch (...) {
                    smoke_exit = 3;
                }
                done = true;
            }
            gui.present();
            try {
                separate_preview.present();
            } catch (const std::exception& e) {
                separate_preview.close();
                pending_preview_close = true;
                error = e.what();
            }
        }
        auto remaining = 16'666'667 - (receiver::now_ns() - ui_start);
        if (remaining > 0)
            std::this_thread::sleep_for(std::chrono::nanoseconds(remaining));
    }
    if (operation.valid())
        try {
            operation.get();
        } catch (...) {
        }
    if (!smoke && !demo && !preset_session) {
        try {
            if (app.status().running)
                settings = app.settings();
            preferences.save(settings, profile, names);
        } catch (...) {
        }
    }
    video_preview.stop();
    app.stop();
    separate_preview.close();
    texture.clear();
    inline_texture.clear();
    gui.close();
    return smoke_exit;
}
#ifdef _WIN32
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR arguments, int) {
    try { return run_gui(arguments); }
    catch (const std::exception& e) { MessageBoxA(nullptr, e.what(), "Receiver", MB_ICONERROR); return 1; }
}
#else
int main(int argc, char** argv) {
    std::string options;
    for (int i = 1; i < argc; ++i) {
        if (!options.empty()) options += ' ';
        options += argv[i];
    }
    try { return run_gui(options); }
    catch (const std::exception& e) { std::fprintf(stderr, "Receiver: %s\n", e.what()); return 1; }
}
#endif
