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
#include "spike_page.hpp"
#else
#include "gui_sdl.hpp"
#endif
#include "gui_file_dialog.hpp"
#include "remote_shortcuts_ui.hpp"
#include "hotkeys.hpp"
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
    spike,
    capture,
    silent_aim,
    rcs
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
#ifdef _WIN32
    {Page::spike, "spike", "Spike Tracker", "Session",
     "Monitor Sender audio and timing in a separate HUD.", "audio spike defuse waveform"},
#endif
    {Page::targeting, "targeting", "Targets", "Controls",
     "Choose what to follow, where to aim, and how to track moving targets.",
     "targeting hsv color hybrid detection confidence class preference preferred head player proximity distance type "
     "fov search radius target lock keep current target match distance reacquire sticky persistence prediction "
     "kalman lead offset crosshair"},
    {Page::activation, "activation", "When it runs", "Controls",
     "Choose when mouse control runs and when it should pause.",
     "activation aim mode aim assist tracking flick aim automatic flick keybind primary secondary button "
     "constant tracking continuous cursor frame age stop safety maximum"},
    {Page::movement, "movement", "Movement", "Controls",
     "Adjust sensitivity, smoothing, and the path of each mouse correction.",
     "mouse control motion humanization abcurves timed trajectory assist strength minimum jerk planning horizon ema gain speed deadzone curve "
     "bezier jitter noise directional direction "
     "aim assist strength maximum correction limits response units counts calibrate calibration"},
    {Page::rcs, "rcs", "RCS", "Controls",
     "Move the tracking center along a saved pattern.",
     "mouse control recoil pattern offsets crosshair video dots hotkey interval"},
    {Page::auto_click, "auto-click", "Triggerbot", "Controls",
     "Click automatically when a selected target stays under the crosshair.",
     "mouse control auto-click auto click trigger spray fire repeat interval delay press duration button hold timing first"},
    {Page::silent_aim, "silent-aim", "Silent Aim", "Controls",
     "Move to a target, click once, and return to the starting position.",
     "mouse control move, click, and return move,click,move snap single shot legacy calibration raspberry pi timing"},
    {Page::profiles, "profiles", "Profiles", "Tools",
     "Save a setup, restore a profile, or import an Aimmy configuration.",
     "saved settings load open file json cfg import export configuration"},
    {Page::capture, "data-capture", "Capture and replay", "Tools",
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
           page == Page::silent_aim || page == Page::rcs;
}

void hover_help(const char* text) {
    if (!text || !ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    if (ImGui::BeginTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

bool input_string(const char* label, std::string& value, const char* help = nullptr) {
    std::array<char, 1024> b{};
    std::snprintf(b.data(), b.size(), "%s", value.c_str());
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    hover_help(help);
    ImGui::SetNextItemWidth(-1);
    const bool edited = ImGui::InputText("##value", b.data(), b.size());
    hover_help(help);
    ImGui::PopID();
    if (edited) {
        value = b.data();
        return true;
    }
    return false;
}
void status_note(const char* text) {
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
        status_note(description);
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

void field_label(const char* label, const char* value = nullptr, const char* help = nullptr) {
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x -
                        (value ? ImGui::CalcTextSize(value).x : 0);
    ImGui::PushTextWrapPos(value ? right - 10 : 0);
    ImGui::TextUnformatted(label);
    hover_help(help);
    ImGui::PopTextWrapPos();
    if (value) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(right);
        ImGui::TextColored(accent, "%s", value);
    }
    ImGui::SetNextItemWidth(-1);
}
bool slider_float(const char* label, float* value, float low, float high, const char* format = "%.3f",
                  const char* help = nullptr) {
    ImGui::PushID(label);
    char formatted[64];
    std::snprintf(formatted, sizeof(formatted), format, *value);
    field_label(label, formatted, help);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
    const bool edited = ImGui::SliderFloat("##value", value, low, high, "");
    hover_help(help);
    ImGui::PopStyleVar();
    ImGui::PopID();
    return edited;
}
bool slider_int(const char* label, int* value, int low, int high, const char* format = "%d",
                const char* help = nullptr) {
    ImGui::PushID(label);
    char formatted[64];
    std::snprintf(formatted, sizeof(formatted), format, *value);
    field_label(label, formatted, help);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
    const bool edited = ImGui::SliderInt("##value", value, low, high, "");
    hover_help(help);
    ImGui::PopStyleVar();
    ImGui::PopID();
    return edited;
}
bool begin_combo(const char* label, const char* value, const char* help = nullptr) {
    const std::string id = std::string("##") + label;
    field_label(label, nullptr, help);
    if (ImGui::BeginCombo(id.c_str(), value))
        return true;
    hover_help(help);
    return false;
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
bool platform_combo(const char* label, int* value, const char* const* items, int count, int windows_only,
                    const char* help = nullptr) {
    bool changed = false;
    if (begin_combo(label, items[*value], help)) {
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
#include "gui_rcs.hpp"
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
    auto bindings = shortcuts::defaults();
    const std::filesystem::path key_file = "user-settings/hotkeys.txt";
    std::string key_notice;
    bool plain_keys = true, key_save_failed = false;
    std::optional<size_t> listening;
    int64_t listen_deadline = 0;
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
    std::optional<receiver::SessionPreset> last_session;
    std::string preset_name;
    bool setup_ready = smoke || demo;
    bool preferences_dirty = false;
    int64_t preferences_changed = 0, library_updated = 0;
    uint64_t model_revision = 0;
    std::string model_draft, model_filter, profile_filter;
    int performance_goal = 1;
    std::vector<receiver::LibraryEntry> library;
    std::future<std::vector<receiver::LibraryEntry>> library_scan;
    bool library_visible = false;
    std::string library_error;
    auto library_feedback = [&](bool empty, bool filtered, const char* type) {
        if (!library_error.empty()) ImGui::TextWrapped("Library refresh failed: %s", library_error.c_str());
        if (!empty) return;
        if (library_scan.valid()) ImGui::Text("Looking for %s...", type);
        else if (library_error.empty()) ImGui::Text("No %s%s", filtered ? "matching " : "", type);
    };
    receiver::ModelImport model_import;
    bool show_import_options = false;
    int import_fixed_size = 0, import_engine_action = 0;
    std::string import_progress;
    std::mutex import_mutex;
    std::atomic<bool> import_cancelled = false;
    std::future<receiver::ModelBundle> import_task;
    const auto prepare_import = [&](const std::filesystem::path& source, const std::filesystem::path& bundle) {
        try {
            model_import = {};
            model_import.source = source;
            model_import.existing_bundle = bundle;
            model_import.input_size = settings.input_size;
            import_fixed_size = 0;
            auto ext = source.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return char(std::tolower(c)); });
            if (ext == ".onnx") {
                receiver::Settings probe;
                probe.model = source.string();
                const auto info = receiver::inspect_model(probe);
                import_fixed_size = info.fixed_size;
                if (info.preferred_size)
                    model_import.input_size = info.preferred_size;
            } else if (ext != ".pt") {
                throw std::runtime_error("Select an .onnx model or .pt checkpoint to import");
            }
            import_engine_action = bundle.empty() ? 0 : 1;
            show_import_options = true;
            error.clear();
        } catch (const std::exception& e) {
            show_import_options = false;
            error = e.what();
        }
    };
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
    RcsEditor editor;
    if (!smoke) editor.load(settings.rcs.pattern);
    std::error_code key_ec;
    if (!smoke && std::filesystem::exists(key_file, key_ec)) {
        if (!shortcuts::load(key_file, bindings, plain_keys))
            key_notice = "Could not read hotkeys.txt. Using defaults.";
    } else if (!smoke) {
        auto legacy = bindings;
        legacy[shortcuts::model_index].key = settings.ui.model_switch_key;
        if (shortcuts::validate(legacy).empty()) bindings = legacy;
    }
    auto draft_keys = bindings;
    bool draft_plain = plain_keys;
    auto capture_hint = [&]() {
        for (size_t i = 0; i < bindings.size(); ++i)
            if (shortcuts::rows[i].action == remote_shortcuts::Action::capture && bindings[i].key)
                return shortcuts::describe(bindings[i]);
        return std::string("Unassigned (see App settings)");
    };

    if ((!smoke && !demo) || preset_smoke) {
        try {
            presets = preferences.session_presets();
        } catch (const std::exception& e) {
            notice = std::string("Session presets could not be loaded: ") + e.what();
        }
        try {
            last_session = preferences.last_session();
        } catch (const std::exception& e) {
            notice = std::string("Last session could not be loaded: ") + e.what();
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
    std::shared_ptr<const receiver::Frame> loading_frame;
    bool remember_session = false;
    int64_t last_session_saved = 0;
    auto start_session = [&](bool use_simulation, std::shared_ptr<const receiver::Frame> frame = {}) {
        const auto cfg = session_settings(settings);
        loading_frame = std::move(frame);
        remember_session = !use_simulation && !smoke && !demo;
        names = use_simulation ? std::vector<std::string>{"Example object"} : std::vector<std::string>{};
        model_revision = 0;
        operation = std::async(std::launch::async,
                               [&, cfg, use_simulation] { app.start(cfg, use_simulation); });
    };
    Texture texture;
    Texture inline_texture;
    Texture replay_texture;
    std::vector<receiver::Preview> playback;
    std::vector<std::string> playback_names;
    std::future<std::string> replay_save;
    float replay_position = 0;
    bool replay_playing = false, replay_simulated = false;
    receiver::gui::PreviewWindow separate_preview;
#ifdef _WIN32
    receiver::gui::SpikePage spike;
#endif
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
            auto held_frame = running_preview_source == preview_source(cfg) ? video_preview.snapshot().frame
                                                                            : nullptr;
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
            start_session(simulate, std::move(held_frame));
            notice.clear();
            error.clear();
        } catch (const std::exception& e) {
            restore_before_preset();
            error = e.what();
        }
    };
    const auto remember_working_session = [&] {
        receiver::SessionPreset saved{preset_session ? preset_session->name : "", app.settings(), false};
        preferences.save_last_session(saved);
        last_session = std::move(saved);
        last_session_saved = receiver::now_ns();
        remember_session = false;
    };
    constexpr const char* stream_formats[] = {"Sender", "RGB24", "BGRA", "RGB565", "JPEG 98"};
    const auto save_sender_cap = [&](int cap, int format) {
        try {
            auto cfg = app.settings();
            cfg.sender_fps = cap;
            cfg.sender_format = format;
            app.configure(cfg);
            settings.sender_fps = cap;
            settings.sender_format = format;
            mark_preferences();
            if (preset_session) {
                const auto found = std::find_if(presets.begin(), presets.end(),
                    [&](const auto& entry) { return entry.name == preset_session->name; });
                if (found != presets.end()) {
                    auto updated = *found;
                    updated.settings.sender_fps = cap;
                    updated.settings.sender_format = format;
                    preferences.save_session_preset(updated, true);
                    *found = std::move(updated);
                }
            }
            remember_working_session();
            notice = cap || format ? "Stream settings saved." : "Using Sender settings.";
            error.clear();
        } catch (const std::exception& e) {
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
        if (smoke && page == Page::rcs) {
            auto& p = settings.rcs.pattern;
            p.name = "Timing check";
            p.origin_x = 320;
            p.origin_y = 300;
            p.points = {{320,300,0}, {314,248,100}, {327,202,95}, {290,158,105}, {300,113,100},
                        {352,93,90}, {386,58,110}};
        }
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
        if (replay_save.valid() && replay_save.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                notice = "Replay saved to " + replay_save.get();
            } catch (const std::exception& e) {
                error = e.what();
            }
        }
        if (import_task.valid() && import_task.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                const auto imported = import_task.get();
                library_updated = 0;
                model_draft = imported.preferred().path.string();
                notice = "Added " + imported.name + " to the model library.";
            } catch (const std::exception& e) {
                error = e.what();
            }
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
                    notice = "No Pi found. Check the proxy, UDP port, and firewall.";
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
        // Keep a usable snapshot while slow disks or network folders are scanned.
        const bool viewing_library = page == Page::models || page == Page::profiles;
        if (viewing_library && !library_visible && !library_scan.valid()) library_updated = 0;
        library_visible = viewing_library;
        const auto scan_interval = viewing_library ? 2'000'000'000LL : 10'000'000'000LL;
        const bool need_library = viewing_library || (!passive_selected && settings.ui.model_switch);
        try {
            if (library_scan.valid() && library_scan.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                auto result = library_scan.get();
                // A new import or directory change invalidates an in-flight result.
                if (library_updated) {
                    library = std::move(result);
                    library_updated = receiver::now_ns();
                    library_error.clear();
                }
            }
            if (need_library && !library_scan.valid() &&
                (!library_updated || receiver::now_ns() - library_updated >= scan_interval)) {
                library_scan = preferences.scan_library_async();
                library_updated = receiver::now_ns();
            }
        } catch (const std::exception& e) {
            library_error = e.what();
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
                        if (entry.model)
                            models.push_back(entry.bundle && entry.bundle->find(settings.model)
                                                 ? settings.model : entry.path.string());
                    if (models.empty()) {
                        notice = library_scan.valid() ? "Looking for models. Try the shortcut again shortly." :
                                 !library_error.empty() ? library_error : "Add a model in Model before using the switch key.";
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
            case Action::capture: {
                using Mode = receiver::CollectionMode;
                const bool manual = settings.collection.enabled && settings.collection.mode == Mode::manual;
                if (manual && !stats.capture_recording && !stats.replay_frames) {
                    if (!app.start_capture_clip())
                        return Outcome::blocked;
                    notice = "Recording a clip.";
                    return Outcome::applied;
                }
                if (manual || (settings.collection.enabled && settings.collection.mode == Mode::replay)) {
                    auto clip = manual ? app.finish_capture_clip() : app.instant_replay();
                    if (clip.empty()) {
                        notice = manual ? "The recording received no frames." : "Wait for the replay buffer.";
                        return Outcome::blocked;
                    }
                    app.arm(false);
                    playback = std::move(clip);
                    playback_names = names;
                    replay_position = 0;
                    replay_playing = true;
                    replay_simulated = simulate;
                    go_to(Page::capture);
                    return Outcome::applied;
                }
                if (app.capture_frame()) {
                    notice = "Waiting for the next frame to save.";
                    return Outcome::applied;
                }
                return Outcome::blocked;
            }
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
            // Older Senders use this as a key; newer ones only need the capability flag.
            const auto configured_key = uint8_t(bindings[shortcuts::model_index].key);
            const auto key = remote_shortcuts::usable_model_key(configured_key) ? configured_key : uint8_t(220);
            if (settings.ui.model_switch)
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
        // Sample each assigned key once, including while modifiers are released.
        std::array<bool, 256> sampled{}, pressed{};
        auto sample = [&](int key) {
            if (!key || sampled[key]) return;
            sampled[key] = true;
            const bool down = gui.key_down(key);
            pressed[key] = down && !previous_keys[key];
            previous_keys[key] = down;
        };
        for (auto chord : bindings) sample(chord.key);
        sample(0x2E);
        const bool focused = gui.focused();
        const int mods = (gui.key_down(0x12) ? 1 : 0) | (gui.key_down(0x11) ? 2 : 0) |
                         (gui.key_down(0x10) ? 4 : 0);
        const bool reserved = windows_desktop && (gui.key_down(0xA5) || gui.key_down(0x5B) || gui.key_down(0x5C));
        if (listening) {
            // Capture only a deliberate new chord in the focused settings window.
            if (!focused || page != Page::preferences || gui.key_down(0x1B) || stats.armed ||
                receiver::now_ns() >= listen_deadline) {
                listening.reset();
            } else {
                for (int key : shortcuts::keys) {
                    sample(key);
                    if (!listening || !pressed[key] || reserved || !shortcuts::supported_mods(mods)) continue;
                    draft_keys[*listening] = {mods, key};
                    key_save_failed = false;
                    listening.reset();
                }
            }
        } else if (!smoke && !reserved && (windows_desktop || focused) && !pressed[0x2E]) {
            for (size_t i = 0; i < bindings.size(); ++i) {
                const auto chord = bindings[i];
                const auto action = shortcuts::rows[i].action;
                if (!chord.key || !pressed[chord.key]) continue;
                const bool local = plain_keys && shortcuts::has_plain_key(action);
                const bool plain = local && !mods && focused && !ImGui::GetIO().WantTextInput &&
                                   !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
                if (mods == chord.mods || plain) {
                    if (action == shortcuts::toggle_rcs) {
                        if ((focused && !ImGui::GetIO().WantTextInput) || (!focused && settings.rcs.background_key)) {
                            settings.rcs.enabled = !settings.rcs.enabled;
                            changed = true;
                        }
                    } else invoke_action(action);
                    break;
                }
            }
        }
        if (!smoke && stats.running && focused && pressed[0x2E]) invoke_action(Action::disarm);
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
            status_note(simulate ? "Practice mode" : "Live mode");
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
            : stats.stream_report.running ? "Tuning the live stream..."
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
            : settings.direction.enabled && !settings.humanization.uses_timed() && !stats.motion_available && settings.mouse_backend == 1
                ? "Waiting for local physical mouse readings."
            : settings.direction.enabled && !settings.humanization.uses_timed() && !stats.motion_available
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
            hover_help("Raw video only. Switch sessions in Setup for mouse control.");
        } else if (!stats.running) {
            if (ImGui::Button(simulate ? "Start practice" : "Start session", ImVec2(150, 34))) {
                start_session(simulate);
            }
            if (!simulate && settings.color.mode != 1 && settings.model.empty())
                hover_help("Choose a detection model in Model before starting.");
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
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, .65f, .5f, 1));
            ImGui::TextWrapped("%s", error.empty() ? stats.error.c_str() : error.c_str());
            ImGui::PopStyleColor();
        }
        if (!passive_selected && !stats.model_error.empty())
            ImGui::TextColored(ImVec4(1, .65f, .5f, 1), "%s", stats.model_error.c_str());
        if (!passive_selected && !stats.model_message.empty())
            status_note(stats.model_message.c_str());
        if (!notice.empty())
            ImGui::TextWrapped("%s", notice.c_str());
        ImGui::Spacing();

        const float body_height = std::max(100.f, ImGui::GetContentRegionAvail().y);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 14));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 2));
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
            if (ImGui::Button(mouse_menu ? "Mouse control" : item->label, ImVec2(-1, 27))) {
                page = mouse_menu ? mouse_page : item->page;
#ifdef _WIN32
                if (page == Page::spike && !smoke)
                    spike.open(preferences.apply_setup(previous_settings).sender_ip);
#endif
            }
            if (selected) {
                const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                ImGui::GetWindowDrawList()->AddLine(a, ImVec2(a.x, b.y),
                                                    ImGui::ColorConvertFloat4ToU32(accent), 2);
            }
            ImGui::PopStyleColor(2);
        }
        ImGui::PopStyleVar();
        if (visible_pages.empty())
            status_note("No matching pages.");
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
            if (begin_combo("Display", selected.c_str(), "Keep Receiver outside the capture area.")) {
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
            if (platform_combo("Device", &selected, outputs, 3, 1,
                               stats.running ? "Stop the session to change mouse output." : nullptr)) {
                // Keep an unsaved MAKCU selection in the guide until its port is entered.
                if (!in_guide || selected != 2 || !settings.makcu_port.empty()) {
                    settings.mouse_backend = selected;
                    settings.activation_button = 2;
                    settings.secondary_button = 0;
                    settings.tracking.fov_button = 1;
                    settings.rcs.button = 1;
                    if (selected == 2)
                        settings.direction.enabled = false;
                    changed = true;
                }
            }
            if (in_guide && selected != 0)
                return;
            if (selected == 2) {
                ImGui::Text("MAKCU serial port: %s", settings.makcu_port.c_str());
                status_note(windows_desktop
                         ? "Set the MAKCU control port in setup.json, such as COM3."
                         : "Set the MAKCU control port in setup.json, such as /dev/ttyACM0. "
                           "Your user needs serial-port access.");
                status_note("Close other MAKCU apps. Enabling mouse control moves the connected mouse, even in practice.");
            } else if (selected == 1) {
                status_note("Enabling mouse control moves this computer's mouse, even in practice.");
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
            if (last_session || !presets.empty() || preset_session)
                section("Session presets");
            if (preset_session) {
                if (preset_session->name.empty())
                    ImGui::TextUnformatted("Last session restored");
                else
                    ImGui::TextWrapped("Current preset: %s", preset_session->name.c_str());
                status_note("Stop the session to return to your previous setup.");
            } else if (!stats.running && (last_session || !presets.empty())) {
                status_note("Start with these saved settings. Mouse control stays off.");
                ImGui::BeginDisabled(!setup_ready || busy() || pi_search.valid() || test_hub.running());
                if (last_session && ImGui::Button("Resume last session")) {
                    launch_preset(*last_session);
                    if (preset_session)
                        changed = false;
                }
                if (!preset_session && !presets.empty()) {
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
                }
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
            status_note("Setup never enables mouse control.");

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
                    status_note("Color-only detection is selected in Targets. A model is optional in this mode.");
                if (!configured.model.empty())
                    ImGui::TextWrapped("Selected: %s", configured.model.c_str());
#ifdef RECEIVER_HAS_TENSORRT
                status_note("Use a .pt, .onnx, or .engine file for your runtime.");
#else
                status_note("Choose a .pt file. ONNX and .engine need a TensorRT build.");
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
                status_note("Receiver checks the device connection after the session starts.");
                if (ImGui::Button("Continue to shortcuts"))
                    setup_step = SetupStep::shortcuts;
            } else if (setup_step == SetupStep::shortcuts) {
                section("Check your shortcuts");
                ImGui::TextWrapped("%s", windows_desktop
                    ? "Delete stops mouse control in a running Windows session, even outside Receiver."
                    : "Delete stops mouse control while Receiver has focus.");
                status_note("Press Delete here to check the key without starting mouse control.");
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
                    auto held_frame = video.frame;
                    stop_preview();
                    simulate = false;
                    settings.preview = true;
                    start_session(false, std::move(held_frame));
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
                hover_help(video_state == VideoState::stale ? "Showing the last frame."
                           : video_state == VideoState::waiting
                               ? (local_video ? "Change something on the selected display."
                                              : "Start FrameSender on the sending computer.")
                               : nullptr);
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
                    ImGui::Text("%d x %d | %llu frames", int(video.frame->header.width),
                                int(video.frame->header.height), static_cast<unsigned long long>(video.completed));
                if (mismatch)
                    ImGui::TextWrapped("A Sender announced itself from a different IP. Stop preview, correct "
                                       "the Sender IPv4 address, then start again.");
                else if (video_state == VideoState::waiting)
                    status_note(local_video ? "Change something on the selected display to get a fresh image."
                                     : "Start FrameSender and wait for the first complete frame.");
                else if (video_state == VideoState::stale)
                    status_note("Showing the last frame. If the sending screen is still, change it to check for fresh video.");
                else if (!video.error.empty())
                    ImGui::TextWrapped("Video error: %s", video.error.c_str());
                else if (video_state == VideoState::off)
                    status_note(local_video ? "Choose your display, then select Start preview."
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
                    status_note(video.running ? "Stop preview to change the display." : "Preview shows the center of this display.");
                    return;
                }
                if (input_string("Sender IPv4 address", sender_draft,
                                 video.running ? "Stop preview to edit this address."
                                               : "IPv4 address of the FrameSender computer."))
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
                if (!video.running && !sender_feedback.empty()) {
                    ImGui::PushStyleColor(ImGuiCol_Text, video_status_color(
                        sender_feedback_error ? VideoState::error : VideoState::live));
                    ImGui::TextWrapped("%s", sender_feedback.c_str());
                    ImGui::PopStyleColor();
                }
                ImGui::Spacing();
                if (ImGui::TreeNode("Connection details")) {
                    ImGui::TextWrapped("Allowed Sender: %s", configured.sender_ip.c_str());
                    ImGui::TextWrapped("Listen: %s:%d", configured.bind_ip.c_str(), configured.frame_port);
                    hover_help("Automatic crop uses 320 x 320. Manual crop uses the sender's size.");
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
            hover_help(stats.running ? "Stop the session to switch." : "View incoming video without overlays.");
            ImGui::EndDisabled();
        }

        if (rendered_page == Page::connections && !guided_in_this_frame) {
            section("Session mode");
            ImGui::BeginDisabled(stats.running || busy() || pi_search.valid());
            if (ImGui::RadioButton("Practice", simulate)) {
                simulate = true;
                mark_preferences();
            }
            hover_help(stats.running ? "Stop the session to change modes."
                                     : windows_desktop ? "Start Demo.cmd supplies video and simulated mouse output."
                                                       : "tools/ui_demo.py supplies video and simulated mouse output.");
            ImGui::SameLine();
            if (ImGui::RadioButton("Live", !simulate)) {
                simulate = false;
                mark_preferences();
            }
            hover_help(stats.running ? "Stop the session to change modes."
                                     : "Use your model or HSV settings on incoming video.");

            const bool columns = setting_columns("Device setup");
            section("Video input");
            int source = settings.frame_source == "local" ? 1 : 0;
            const char* sources[] = {"Network video (UDP)", "Local desktop capture (Windows)"};
            if (platform_combo("Source", &source, sources, 2, 1,
                               stats.running ? "Stop the session to change video source."
                               : source == 1 ? "Capture a centered square at the model's input size."
                                             : "Use FrameSender or a compatible sender.")) {
                settings.frame_source = source ? "local" : "udp";
                changed = true;
            }
            if (settings.frame_source == "local") {
                choose_display();
                status_note("Captures a centered square at the model's input size. Keep Receiver outside that area.");
            } else {
                status_note("Use FrameSender or a compatible sender on the computer supplying video.");
            }
            if (columns)
                ImGui::TableNextColumn();
            section("Mouse output");
            int backend = settings.mouse_backend;
            choose_output(simulate, backend, false);
            if (columns)
                ImGui::EndTable();
            ImGui::EndDisabled();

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
                hover_help(stats.running ? "Stop the session to reload."
                                         : "Apply edits to network addresses, ports, and Python settings.");
                ImGui::EndDisabled();
                if (discovery_beacon && !discovery_beacon->error().empty())
                    status_note(discovery_beacon->error().c_str());
            }
        }

        if (rendered_page == Page::models) {

            const bool columns = setting_columns("Model groups");
            const bool model_ready = stats.running && !stats.model_loading && stats.model_revision &&
                                     !stats.calibration_only && !simulate && settings.color.mode != 1;
            if (model_ready) {
                ImGui::TextWrapped("Current runtime  %s", stats.backend.c_str());
                ImGui::Text("Active input size  %d x %d", settings.input_size, settings.input_size);
            } else if (stats.running && settings.color.mode == 1) {
                ImGui::TextUnformatted("Current runtime  HSV color targeting");
            } else if (stats.running && simulate) {
                ImGui::TextUnformatted("Current runtime  Practice detections");
            }
#ifdef RECEIVER_HAS_TENSORRT
            const char* model_formats = ".pt uses PyTorch. .onnx and .engine use TensorRT.";
#else
            const char* model_formats = ".pt uses PyTorch. .onnx and .engine require a TensorRT build.";
#endif
            const char* model_help = stats.running && simulate ? "Stop practice to choose a model." : model_formats;
            ImGui::BeginDisabled(busy() || stats.model_loading || stats.benchmarking ||
                                 (stats.running && simulate));
            input_string("Model file", model_draft, model_help);
            if (ImGui::Button("Load selected model"))
                open_model(model_draft);
            ImGui::SameLine();
            if (ImGui::Button("Browse...") || file_dialog.ready("model"))
                if (auto path = file_dialog.choose(window, false, 1, "model"))
                    open_model(*path);
            hover_help(model_help);
            ImGui::SameLine();
            ImGui::BeginDisabled(import_task.valid());
            if (ImGui::Button("Import model...") || file_dialog.ready("model-import"))
                if (auto path = file_dialog.choose(window, false, 1, "model-import"))
                    prepare_import(*path, {});
            ImGui::EndDisabled();
            input_string("Search models", model_filter);
            ImGui::BeginChild("Model library", ImVec2(0, 145), ImGuiChildFlags_Borders);
            bool found_model = false;
            for (const auto& item : library)
                if (item.model && matches(item.name, model_filter)) {
                    found_model = true;
                    ImGui::PushID(item.path.string().c_str());
                    if (item.bundle) {
                        const auto& bundle = *item.bundle;
                        if (ImGui::TreeNode(item.name.c_str())) {
                            const auto source_label = "ONNX source (" + std::to_string(bundle.onnx.input_size) + ")";
                            if (ImGui::Selectable(source_label.c_str(), bundle.onnx.path.string() == settings.model))
                                open_model(bundle.onnx.path.string());
                            hover_help(bundle.onnx.path.string().c_str());
                            for (const auto& engine : bundle.engines) {
                                const auto label = engine.path.filename().string();
                                if (ImGui::Selectable(label.c_str(), engine.path.string() == settings.model))
                                    open_model(engine.path.string());
                                hover_help(engine.path.string().c_str());
                            }
#ifdef RECEIVER_HAS_TENSORRT
                            ImGui::BeginDisabled(import_task.valid());
                            if (ImGui::SmallButton("Build FP16 variant"))
                                prepare_import(bundle.onnx.path, bundle.directory);
                            ImGui::EndDisabled();
#endif
                            ImGui::TreePop();
                        }
                    } else {
                        if (ImGui::Selectable(item.name.c_str(), item.path.string() == settings.model))
                            open_model(item.path.string());
                        hover_help(item.path.string().c_str());
                    }
                    ImGui::PopID();
                }
            library_feedback(!found_model, !model_filter.empty(), "models");
            ImGui::EndChild();
            if (show_import_options) {
                section("Import options");
                ImGui::TextWrapped("%s", model_import.source.filename().string().c_str());
                const bool adding_variant = !model_import.existing_bundle.empty();
                ImGui::BeginDisabled(import_fixed_size != 0);
                ImGui::InputInt("Square input size", &model_import.input_size, 32, 128);
                ImGui::EndDisabled();
                if (import_fixed_size)
                    hover_help("This ONNX graph uses a fixed input size.");
                if (!adding_variant)
                    combo("Engine", &import_engine_action, "ONNX only\0Build FP16 engine\0Attach existing engine\0");
                if (import_engine_action == 2) {
                    if (ImGui::Button("Choose engine...") || file_dialog.ready("import-engine"))
                        if (auto path = file_dialog.choose(window, false, 1, "import-engine"))
                            model_import.existing_engine = *path;
                    if (!model_import.existing_engine.empty())
                        ImGui::TextWrapped("%s", model_import.existing_engine.filename().string().c_str());
                }
                bool can_import = model_import.input_size >= 32 && model_import.input_size <= 1024 &&
                                  model_import.input_size % 32 == 0 &&
                                  (import_engine_action != 2 || !model_import.existing_engine.empty());
#ifndef RECEIVER_HAS_TENSORRT
                if (import_engine_action == 1) {
                    ImGui::TextWrapped("Use a TensorRT build of Receiver to create an engine.");
                    can_import = false;
                }
#endif
                ImGui::BeginDisabled(!can_import || import_task.valid());
                if (ImGui::Button(adding_variant ? "Build engine" : "Add to model library")) {
                    model_import.build_engine = import_engine_action == 1;
                    if (import_engine_action != 2)
                        model_import.existing_engine.clear();
                    model_import.python = settings.omni_python;
                    model_import.omni_source = settings.omni_source;
                    import_cancelled = false;
                    {
                        std::lock_guard lock(import_mutex);
                        import_progress = "Starting model import";
                    }
                    import_task = std::async(std::launch::async, [&, request = model_import] {
                        return receiver::import_model_bundle(request, [&](const std::string& message) {
                            std::lock_guard lock(import_mutex);
                            import_progress = message;
                        }, [&] { return import_cancelled.load(); });
                    });
                    show_import_options = false;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Button("Close import options"))
                    show_import_options = false;
            }
            if (import_task.valid()) {
                std::string message;
                {
                    std::lock_guard lock(import_mutex);
                    message = import_progress;
                }
                ImGui::TextWrapped("%s", message.c_str());
                ImGui::BeginDisabled(import_cancelled);
                if (ImGui::Button(import_cancelled ? "Cancelling import..." : "Cancel import"))
                    import_cancelled = true;
                ImGui::EndDisabled();
            }
            section("Inference settings");
            changed |= ImGui::Checkbox("Use model-recommended input size", &settings.auto_size);
            hover_help("Fixed-size models always use their required size.");
            if (!settings.auto_size)
                changed |= number_input("Input resolution", &settings.input_size, 32, 160);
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
                hover_help("Configure the Python executable and PyTorch device in setup.json.");
                if (settings.frame_source == "udp" && settings.inference_backend != "yolo_omni") {
                    changed |= ImGui::Checkbox("Overlap TensorRT frames", &settings.tensorrt_pipeline);
                    hover_help("Allow two UDP frames in flight. Compare average speed and frame age.");
                }
                input_string("Model metadata file", settings.metadata, "Supply class names or image sizes missing from the model.");
                if (ImGui::IsItemDeactivatedAfterEdit())
                    changed = true;
            }
            ImGui::EndDisabled();
            if (columns)
                ImGui::TableNextColumn();
            section("Setup benchmark");
            const char* benchmark_wait =
                stats.benchmarking        ? "Measurement in progress."
                : simulate                ? "Switch to a live model session."
                : settings.color.mode == 1 ? "Choose a model as the target source."
                : !stats.running          ? "Start the session first."
                : output_operation || busy() ? "Wait for the current operation."
                : stats.calibration_only  ? "Start a session with a model after calibration."
                : stats.model_loading     ? "Wait for the model to load."
                : !stats.video_complete_ns ? "Waiting for a video frame."
                                           : nullptr;
            ImGui::BeginDisabled(benchmark_wait != nullptr);
            combo("Optimization goal", &performance_goal, "Lowest latency\0Balanced\0Lower GPU load\0");
            hover_help(benchmark_wait);
            if (ImGui::Button("Measure model performance")) {
                try {
                    app.benchmark(receiver::PerformanceGoal(performance_goal));
                    error.clear();
                } catch (const std::exception& e) {
                    error = e.what();
                }
            }
            hover_help(benchmark_wait ? benchmark_wait
                       : !settings.preview ? "Show preview to retain a frame for measurement."
                                           : "Compare processing speed using one frame. Mouse control turns off.");
            ImGui::EndDisabled();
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
                        hover_help(sample.error.c_str());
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
                using R = receiver::Recommendation;
                const auto& report = stats.benchmark;
                const auto& prediction = report.prediction;
                ImGui::BeginDisabled(!stats.running || stats.model_loading || stats.benchmarking || busy());
                auto apply = [&](R row) {
                    receiver::apply_recommendation(settings, report, row);
                    changed = true;
                };
                if (ImGui::Button("Apply all"))
                    apply(R::all);
                if (ImGui::BeginTable("Recommendations", 3, ImGuiTableFlags_SizingStretchProp)) {
                    ImGui::TableSetupColumn("Setting", ImGuiTableColumnFlags_WidthStretch, 1.2f);
                    ImGui::TableSetupColumn("Suggested", ImGuiTableColumnFlags_WidthStretch, 1.f);
                    ImGui::TableSetupColumn("##apply", ImGuiTableColumnFlags_WidthFixed, 68);
                    ImGui::TableHeadersRow();
                    auto row = [&](R key, const char* name, const std::string& value) {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextUnformatted(name);
                        ImGui::TableNextColumn();
                        ImGui::TextColored(accent, "%s", value.c_str());
                        ImGui::TableNextColumn();
                        ImGui::PushID(int(key));
                        if (ImGui::Button("Apply"))
                            apply(key);
                        ImGui::PopID();
                    };
                    row(R::resolution, "Input size", std::to_string(report.recommended_size) + " px");
                    row(R::fps, "FPS limit", report.recommended_fps ? std::to_string(report.recommended_fps) : "Unlimited");
                    if (report.recommended_age_ms) {
                        row(R::frame_age, "Frame age", std::to_string(report.recommended_age_ms) + " ms");
                        ImGui::SetItemTooltip("P99 age plus one frame. Never raises your current limit.");
                    }
                    if (prediction.frames)
                        row(R::prediction, "Prediction", !prediction.enabled ? "Off"
                                                         : prediction.source == 1 ? "Inference" : "Output");
                    if (prediction.enabled) {
                        const char* methods[] = {"Kalman", "Smoothed", "Recent avg"};
                        row(R::method, "Method", methods[prediction.method]);
                        row(R::multiplier, "Lead", std::to_string(int(prediction.multiplier * 100)) + "%");
                        if (prediction.method == 1)
                            row(R::smoothing, "Smoothing", std::to_string(int(prediction.smoothing_ms)) + " ms");
                    }
                    ImGui::EndTable();
                }
                if (prediction.frames) {
                    ImGui::Text("Pre-test age  P50 %.1f ms  /  P95 %.1f ms", prediction.median_ms, prediction.p95_ms);
                    ImGui::Text("Replay error  %.2f -> %.2f px", prediction.baseline_px, prediction.predicted_px);
                    ImGui::SetItemTooltip("Off vs. suggested settings. Synthetic motion over %d live frames.",
                                          int(prediction.frames));
                } else {
                    ImGui::TextDisabled("Prediction needs 16 synchronized frames.");
                }
                ImGui::EndDisabled();
            }
            if (settings.frame_source == "udp") {
                section("Live video tuning");
                const auto& report = stats.stream_report;
                ImGui::BeginDisabled(benchmark_wait || !stats.synchronized || !stats.last_detection_ns);
                if (ImGui::Button("Optimize pipeline")) {
                    try {
                        app.tune_live_stream();
                        error.clear();
                    } catch (const std::exception& e) {
                        error = e.what();
                    }
                }
                hover_help("Keep the picture moving. Compatible Senders test four formats, including lossy RGB565 and JPEG. Mouse control stays off.");
                ImGui::EndDisabled();
                if (!report.message.empty())
                    status_note(report.message.c_str());
                if (!report.samples.empty() && ImGui::BeginTable("Live stream results", 6, ImGuiTableFlags_Borders)) {
                    for (const auto* heading : {"Format", "Cap", "Video FPS", "Model FPS", "Age p95", "Incomplete"})
                        ImGui::TableSetupColumn(heading);
                    ImGui::TableHeadersRow();
                    for (const auto& sample : report.samples) {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(stream_formats[sample.format]);
                        ImGui::TableNextColumn();
                        if (sample.cap)
                            ImGui::Text("%d", sample.cap);
                        else
                            ImGui::TextUnformatted("Sender");
                        ImGui::TableNextColumn();
                        ImGui::Text("%.1f", sample.video_fps);
                        ImGui::TableNextColumn();
                        ImGui::Text("%.1f", sample.detection_fps);
                        ImGui::TableNextColumn();
                        if (sample.p95_ms)
                            ImGui::Text("%.2f", *sample.p95_ms);
                        else
                            ImGui::TextUnformatted("-");
                        ImGui::TableNextColumn();
                        if (sample.completed || sample.incomplete)
                            ImGui::Text("%.1f%%", sample.loss() * 100.);
                        else
                            ImGui::TextUnformatted("-");
                    }
                    ImGui::EndTable();
                }
                if (report.recommended_cap) {
                    const int cap = *report.recommended_cap;
                    ImGui::Text("Suggested format: %s", stream_formats[report.recommended_format]);
                    if (report.recommended_format >= 3)
                        ImGui::TextWrapped("Lossy format. Check colors and detection accuracy before saving.");
                    if (!report.samples.empty()) {
                        const auto& base = report.samples.front();
                        if (base.incomplete)
                            ImGui::TextWrapped("Incomplete frames detected. Check network load and packet loss.");
                        else if (base.video_fps > base.detection_fps * 1.15)
                            ImGui::TextWrapped("Model processing or its FPS limit may be slowing detection.");
                        else if (base.cap && base.video_fps < base.cap * .9)
                            ImGui::TextWrapped("Video below cap. Check capture cadence and link capacity.");
                    }
                    if (cap)
                        ImGui::Text("Suggested Sender cap: %d FPS", cap);
                    else
                        ImGui::TextUnformatted("Suggested: use Sender's own rate");
                    ImGui::BeginDisabled(benchmark_wait != nullptr);
                    if (ImGui::Button("Apply and save stream settings"))
                        save_sender_cap(cap, report.recommended_format);
                    ImGui::EndDisabled();
                }
                if (settings.sender_fps || settings.sender_format) {
                    ImGui::Text("Saved format: %s | Cap: %d (0 = Sender)", stream_formats[settings.sender_format], settings.sender_fps);
                    ImGui::BeginDisabled(benchmark_wait != nullptr);
                    if (ImGui::Button("Use FrameSender settings"))
                        save_sender_cap(0, 0);
                    ImGui::EndDisabled();
                }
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
            if (!silent) {
                changed |= ImGui::Checkbox("Require activation button", &flick.require_button);
                hover_help("Clear to flick on target detection. Re-enable mouse control after changing this setting.");
            }
            ImGui::BeginDisabled(!silent && !flick.require_button);
            const int first_button = silent ? 2 : 1;
            int button = flick.button - first_button;
            if (combo("Activation button", &button, mouse_buttons + (first_button - 1),
                      9 - first_button)) {
                flick.button = button + first_button;
                changed = true;
            }
            ImGui::EndDisabled();
            changed |= slider_int("Movement duration", &flick.duration_ms, 0, 200, "%d ms");
            if (number_input("Flick step size (px)", &flick.step_px, 1, 10)) {
                flick.step_px = std::clamp(flick.step_px, 0, receiver::FlickSettings::max_step_px);
                changed = true;
            }
            hover_help("0 uses automatic spacing.");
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
                status_note(calibration_status.error.c_str());
            if (stats.running && !calibration_status.flick_supported)
                status_note("Waiting for Pi timed-flick support.");
            else if (stats.running && flick.step_px && !calibration_status.flick_steps_supported)
                status_note("Waiting for Pi pixel-step support.");
        };

        if (rendered_page == Page::rcs) {
            changed |= editor.render(settings, stats, gui, file_dialog, shortcuts::describe(bindings[shortcuts::rcs_index]));
            if (ImGui::Button("Configure keyboard shortcuts")) go_to(Page::preferences);
        }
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
            hover_help(settings.mouse_backend != 0 ? "Flick Aim and Silent Aim require Pi output."
                                                   : "Flick Aim moves to a target with optional button activation.");
            ImGui::EndDisabled();
            const bool flick_mode = settings.flick.mode != receiver::AimMode::tracking;
            if (settings.flick.mode == receiver::AimMode::silent) {
                if (ImGui::Button("Configure Silent Aim"))
                    go_to(Page::silent_aim);
            } else if (flick_mode) {
                discrete_aim_settings(false);
                if (!settings.calibration.verified && ImGui::Button("Open calibration settings"))
                    go_to(Page::movement);
            } else {
                int mode = settings.constant_tracking ? 1 : 0;
                if (combo("Run mouse control", &mode,
                          "Use activation buttons\0Continuously while enabled\0")) {
                    settings.constant_tracking = mode == 1;
                    changed = true;
                }
                hover_help("Changing this setting turns off mouse control.");
                section("Activation buttons");
                ImGui::BeginDisabled(settings.constant_tracking);
                const char* button_help = settings.constant_tracking ? "Continuous mode uses no activation button."
                                          : simulate && settings.mouse_backend == 0
                                              ? "The simulated mouse holds the right button."
                                              : nullptr;
                int button = settings.activation_button - 1;
                if (combo("Primary button", &button, mouse_buttons, settings.mouse_backend != 0 ? 5 : 8)) {
                    settings.activation_button = button + 1;
                    changed = true;
                }
                hover_help(button_help);
                changed |= button_mode("Primary behavior", settings.primary_click);
                const char* secondary[] = {
                    "None",          "Left mouse button", "Right mouse button", "Middle mouse button",
                    "Side button 1", "Side button 2",     "Button 6",           "Button 7",
                    "Button 8"};
                changed |= combo("Alternate button", &settings.secondary_button, secondary,
                                 settings.mouse_backend != 0 ? 6 : 9);
                hover_help(button_help ? button_help : "Either configured button activates assist.");
                if (settings.secondary_button)
                    changed |= button_mode("Alternate behavior", settings.alternate_click);
                ImGui::EndDisabled();
            }
            if (columns)
                ImGui::TableNextColumn();
            section("Pause conditions");
            ImGui::BeginDisabled(flick_mode || !windows_desktop || settings.mouse_backend != 1);
            changed |= ImGui::Checkbox("Pause while the Windows cursor is visible", &settings.cursor_check);
            if (flick_mode || !windows_desktop || settings.mouse_backend != 1)
                hover_help("Requires Aim assist with Windows mouse output.");
            ImGui::EndDisabled();
            changed |= slider_int("Maximum frame age", &settings.max_age_ms, 1, 250, "%d ms",
                                  "Pause movement and clicks when a frame exceeds this age.");
            if (ImGui::Button("Change mouse output"))
                go_to(Page::connections);
            if (columns)
                ImGui::EndTable();
        }

        if (rendered_page == Page::targeting) {

            const bool columns = setting_columns("Targeting groups");
            auto& t = settings.tracking;
            auto& c = settings.color;
            changed |= combo("Target source", &c.mode, "Model\0HSV color only\0Model + HSV color\0");
            hover_help(c.mode == 1 ? "Aim at the highest matching pixel in the search area."
                       : c.mode == 2 ? "Aim at the highest matching pixel in the model box. Fall back to the box aim point."
                                     : nullptr);
            if (c.mode) {
                section("HSV color range");
                constexpr auto hue_help = "A minimum above the maximum wraps through red.";
                changed |= slider_float("Minimum hue", &c.min_h, 0, 360, "%.0f deg", hue_help);
                changed |= slider_float("Maximum hue", &c.max_h, 0, 360, "%.0f deg", hue_help);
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
                changed |= slider_float("Color horizontal offset", &c.offset_x, -1024, 1024, "%.1f px",
                                        "Positive moves right, within the image or selected box.");
                changed |= slider_float("Color vertical offset", &c.offset_y, -1024, 1024, "%.1f px",
                                        "Positive moves down, within the image or selected box.");
                changed |= ImGui::Checkbox("Show color aim in preview", &c.preview);
                if (c.mode == 1) {
                    int units = settings.input_size / 32;
                    if (slider_int("Capture size", &units, 1, 32, "%d x 32 px",
                                   "FrameSender follows this size. Manual senders use their own size.")) {
                        settings.input_size = units * 32;
                        changed = true;
                    }
                }
            }
            ImGui::BeginDisabled(c.mode == 1);
            section("Detection filters");
            changed |= percent_slider("Minimum confidence", settings.confidence);
            std::string selected_class = settings.classes.empty() ? "All classes" : "Custom selection";
            if (settings.classes.size() == 1 && size_t(settings.classes[0]) < names.size())
                selected_class = names[settings.classes[0]];
            if (begin_combo("Target class", selected_class.c_str(),
                            c.mode == 1 ? "Available for model targets."
                            : names.empty() ? "Class names appear when a model loads. Enter IDs under Advanced detection filters."
                                            : nullptr)) {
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

            int selection = settings.highest_confidence ? 1 : 0;
            if (combo("Target priority", &selection, "Closest to crosshair\0Highest confidence\0")) {
                settings.highest_confidence = selection == 1;
                changed = true;
            }
            section("Class preference");
            auto& preference = settings.class_preference;
            std::string preferred_label = preference.class_id < 0 ? "Off"
                                          : size_t(preference.class_id) < names.size()
                                              ? names[size_t(preference.class_id)]
                                              : "Class " + std::to_string(preference.class_id);
            if (begin_combo("Preferred class", preferred_label.c_str(),
                            "A preferred class can be outside the target filter. Confidence and radius still apply.")) {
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
                hover_help("-1 turns class preference off.");
            }
            if (preference.class_id >= 0) {
                changed |= combo("Preference type", &preference.mode,
                                 "Whenever available\0Near the normal target\0");
                hover_help(preference.mode == 1 ? "Look near a normal target of a different class."
                                                : "Use the preferred class anywhere in the search area.");
                if (preference.mode == 1) {
                    changed |= slider_float("Maximum association distance", &preference.max_distance, 0, 512,
                                            "%.0f px", "Distance from the preferred box center to the normal box.");
                }
            }
            ImGui::EndDisabled();
            section("Aim area (FOV)");
            changed |= slider_float("Search radius", &settings.fov_radius, 0, 1024, "%.0f px");
            if (ImGui::CollapsingHeader("Change radius with a button")) {
                changed |= ImGui::Checkbox("Use a second search radius", &t.dynamic_fov);
                ImGui::BeginDisabled(!t.dynamic_fov);
                int button = t.fov_button - 1;
                if (combo("Radius-change button", &button, mouse_buttons,
                          settings.mouse_backend != 0 ? 5 : 8)) {
                    t.fov_button = button + 1;
                    changed = true;
                }
                changed |= button_mode("Radius behavior", t.fov_click);
                changed |= slider_float("Second radius", &t.held_radius, 1, 1024, "%.0f px");
                ImGui::EndDisabled();
            }
            if (ImGui::CollapsingHeader("Advanced detection filters")) {
                changed |= slider_float("Duplicate-box threshold", &settings.nms_iou, 0, 1, "%.2f IoU",
                                        "Overlap needed to suppress duplicate boxes of the same class.");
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
            static const auto hold_hint = "Wait up to " +
                                          std::to_string(receiver::TrackingSettings::target_reacquire_ms) +
                                          " ms to reacquire a lost target.";
            hover_help(c.mode == 1 ? "Available for model targets." : hold_hint.c_str());
            if (settings.persistence) {
                changed |= slider_float("Match distance", &t.sticky_distance, 0, 500, "%.0f px",
                                        "Distance from the expected target position. 0 uses box overlap.");
                if (ImGui::CollapsingHeader("Advanced target matching"))
                    changed |= slider_float("Required box overlap", &settings.persistence_iou, .01f, 1, "%.2f IoU");
            }
            ImGui::EndDisabled();
            section("Aim point inside the box");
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
                changed |= slider_float("Horizontal offset", &settings.offset_x, -1024, 1024, "%.0f px",
                                        "Positive moves right from the box aim point.");
                changed |= slider_float("Vertical offset", &settings.offset_y, -1024, 1024, "%.0f px",
                                        "Positive moves down from the box aim point.");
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
                    hover_help("Image pixels. -1 centers this axis.");
                    changed |= number_input("Crosshair Y", &settings.reference_y);
                    hover_help("Image pixels. -1 centers this axis.");
                }
            }
            section("Movement prediction");
            changed |= ImGui::Checkbox("Predict target movement", &t.prediction);
            hover_help("Aim ahead of visible targets. A longer lead can overshoot.");
            if (t.prediction) {
                changed |= combo("Prediction method", &t.prediction_method,
                                 "Kalman filter\0Smoothed velocity\0Recent velocity average\0");
                changed |= combo("Lead time", &t.lead_source,
                                 "Fixed\0Capture to inference\0Capture to output\0");
                if (t.lead_source == 0) {
                    changed |= slider_float("Look-ahead time", &t.lead_ms, 0, 300, "%.0f ms");
                } else {
                    const auto age = t.lead_source == 1 ? stats.prediction_age.inference_ms
                                                        : stats.prediction_age.pipeline_ms;
                    if (receiving && age > 0) {
                        ImGui::Text("Measured age  %.1f ms", age);
                        ImGui::SetItemTooltip("Estimated at inference end or before output calculation. "
                                              "Proxy delivery is not measured.");
                    }
                    changed |= slider_float("Latency offset", &t.latency_offset_ms, -100, 100, "%+.1f ms");
                }
                changed |= slider_float("Lead multiplier", &t.lead_multiplier, 0, 5, "%.2fx");
                changed |= slider_float("Maximum lead distance", &t.max_lead, 0, 500, "%.0f px");
                if (t.prediction_method == 1)
                    changed |= slider_float("Velocity smoothing", &t.velocity_smoothing_ms, 1, 200, "%.0f ms");
            }
            if (columns)
                ImGui::EndTable();
        }

        if (rendered_page == Page::movement) {

            auto& h = settings.humanization;
            auto& d = settings.direction;
            const bool columns = setting_columns("Movement groups");
            section("Sensitivity");
            changed |= slider_float("Horizontal sensitivity", &settings.gain_x, 0, 2, "%.2f");
            changed |= slider_float("Vertical sensitivity", &settings.gain_y, 0, 2, "%.2f");
            section("Smoothing");
            ImGui::BeginDisabled(h.uses_minimum_jerk() || h.uses_guidance() || h.uses_timed());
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
            if (h.uses_minimum_jerk())
                hover_help("Minimum jerk uses Planning horizon under Movement path.");
            else if (h.uses_guidance())
                hover_help("Guidance and hold controls its own smoothing.");
            if (smoothing == 1)
                changed |= slider_float("Smoothing time", &settings.smoothing_ms, 1, 100, "%.0f ms",
                                        "Longer times smooth more and react more slowly.");
            if (smoothing == 2)
                changed |= slider_float("EMA response", &h.ema_alpha, .01f, 1, "%.2f",
                                        "Lower values smooth more and react more slowly.");
            ImGui::EndDisabled();
            section("Correction limits");
            changed |= slider_int("Maximum correction per update", &settings.max_step, 1, 127, "%d counts",
                                  "Counts are the mouse device's movement units.");
            changed |= slider_float("Dead zone around aim point", &settings.deadzone, 0, 20, "%.1f px",
                                    "Pause corrections inside this radius, measured in image pixels.");
            if (ImGui::Button("Reset movement settings")) {
                h = {};
                d = {};
                settings.gain_x = settings.gain_y = .2f;
                settings.smoothing_ms = 0;
                settings.deadzone = 1;
                settings.max_step = 32;
                changed = true;
            }
            hover_help("Restore sensitivity, smoothing, limits, path, and direction defaults.");
            section("Calibration");
            ImGui::TextUnformatted(calibration_status.message.c_str());
            if (stats.calibration_only)
                status_note("Calibration session. Restart for tracking.");
            if (settings.calibration.verified)
                ImGui::Text("Landing error %.2f px; return error %.2f px; range +/- %d counts",
                            settings.calibration.error_px, settings.calibration.return_error_px,
                            settings.calibration.max_counts);
            if (!calibration_status.error.empty())
                status_note(calibration_status.error.c_str());
            static int calibration_context = 0, calibration_method = 0;
            ImGui::BeginDisabled(passive_selected || settings.mouse_backend != 0 || stats.model_loading || stats.benchmarking ||
                                 calibration_status.operation_active);
            if (ImGui::Button("Calibrate...")) {
                calibration_context = settings.calibration.context;
                ImGui::OpenPopup("Calibrate mouse");
            }
            hover_help(settings.mouse_backend != 0 ? "Calibration requires Pi output."
                       : passive_selected ? "Switch to an advanced session in Setup."
                                          : "Measure pixels per mouse count using short movements.");
            ImGui::EndDisabled();
            if (calibration_status.running) {
                ImGui::ProgressBar(calibration_status.total
                                       ? float(calibration_status.completed) / calibration_status.total
                                       : 0);
                if (ImGui::Button("Cancel calibration"))
                    app.cancel_calibration();
            }
            if (ImGui::BeginPopupModal("Calibrate mouse", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::TextUnformatted("Calibration moves the mouse without clicking.");
                ImGui::TextUnformatted("Keep the mouse still during measurement.");
                ImGui::BeginDisabled(passive_selected || calibration_status.running);
                combo("Calibration context", &calibration_context,
                      "Desktop cursor\0Fixed crosshair / rotating view\0");
                if (calibration_context != 0)
                    hover_help("Use a stationary, textured scene.");
                ImGui::RadioButton("Automatic", &calibration_method, 0);
                ImGui::SameLine();
                ImGui::RadioButton("Manual", &calibration_method, 1);
                if (calibration_method == 0) {
                    if (ImGui::Button("Start automatic calibration")) {
                        try {
                            app.start_calibration(settings, calibration_context);
                            error.clear();
                        } catch (const std::exception& e) {
                            error = e.what();
                        }
                    }
                    hover_help(calibration_context == 0 ? "Requires cursor feedback from an updated FrameSender."
                                                        : "Measures background motion in a textured scene.");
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
                }
                if (ImGui::Button("Verify calibration")) {
                    try {
                        app.start_calibration(settings, calibration_context, true);
                        error.clear();
                    } catch (const std::exception& e) {
                        error = e.what();
                    }
                }
                hover_help("Verify the measured values with short mouse movements.");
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
            section("Movement path");
            changed |= ImGui::Checkbox("Customize movement path", &h.enabled);
            ImGui::BeginDisabled(!h.enabled);
            changed |= combo("Path style", &h.path,
                             "Straight\0Curved (Bezier)\0Gradual acceleration\0Slower near the "
                             "target\0Smooth random variation\0ABCurves\0ABCurves (additive)\0Minimum jerk\0"
                             "Guidance and hold\0ABCurves (timed trajectory)\0");
            hover_help(h.path == receiver::HumanizationSettings::abcurves_path
                           ? "Requires ABCurves 2 and Pi two-radius steering."
                       : h.path == receiver::HumanizationSettings::abcurves_trajectory_path
                           ? "Requires ABCurves 2 and Pi mouse-motion history."
                           : nullptr);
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
                                        h.abcurves_range_px - 1, "%.0f px",
                                        "Redirect movement inside this radius. 0 turns it off.");
                ImGui::EndDisabled();
                changed |= slider_float("ABCurves steering angle", &h.abcurves_angle_deg, .5f, 90, "%.1f deg",
                                        "Angular limit for steering between the two radii.");
                if (!stats.movement_status.empty())
                    ImGui::TextWrapped("%s", stats.movement_status.c_str());
            } else if (h.path == receiver::HumanizationSettings::abcurves_trajectory_path) {
                if (!stats.movement_status.empty())
                    ImGui::TextWrapped("%s", stats.movement_status.c_str());
            } else if (h.path == receiver::HumanizationSettings::timed_path) {
                changed |= slider_int("Assist strength", &h.timed_strength, 0, 100, "%d%%",
                                      "0 turns assistance off. Higher values travel the route faster.");
                ImGui::TextWrapped("Uses a fixed ABCurves path even when your hand is still. "
                                   "Only runs while active with a fresh target.");
            } else if (h.path == receiver::HumanizationSettings::minimum_jerk_path) {
                changed |= slider_float("Planning horizon", &h.minimum_jerk_ms,
                                        receiver::HumanizationSettings::minimum_jerk_min_ms,
                                        receiver::HumanizationSettings::minimum_jerk_max_ms, "%.0f ms",
                                        "Plan from current motion on each new frame. Shorter horizons respond faster.");
            } else if (h.path == receiver::HumanizationSettings::guidance_path) {
                changed |= slider_int("Approach strength", &h.approach_strength, 0, mouse_guidance::max_approach,
                                      "%d%%", "Gently guide your movement when it would pass beside the target.");
                changed |= slider_int("Hold strength", &h.hold_strength, 0, mouse_guidance::max_hold, "%d%%",
                                      "Reduce outward movement near the aim point.");
                ImGui::TextWrapped("Keeps correcting a fresh target when your mouse is still. Pull away to take "
                                   "over, then reactivate to resume.");
                if (!stats.movement_status.empty())
                    ImGui::TextWrapped("%s", stats.movement_status.c_str());
            } else if (ImGui::CollapsingHeader("Random jitter")) {
                changed |= slider_float("Jitter amount", &h.jitter, 0, 20, "%.1f counts");
                changed |= slider_float("Jitter interval", &h.jitter_interval_ms, 8, 250, "%.0f ms");
            }
            ImGui::EndDisabled();
            if (!h.uses_timed()) {
                section("Direction-based aim assist");
                const bool additive = h.uses_abcurves_trajectory();
                const bool guided = h.uses_guidance();
                ImGui::BeginDisabled(settings.mouse_backend == 2 || additive || guided);
                changed |= ImGui::Checkbox("Adapt to my mouse direction", &d.enabled);
                hover_help(guided ? "Guidance and hold has its own approach and hold controls."
                           : additive ? "ABCurves (additive) already uses physical mouse movement."
                           : settings.mouse_backend == 2 ? "Requires physical motion readings. MAKCU reports buttons only."
                                                        : "Adjust correction strength using your mouse movement.");
                ImGui::EndDisabled();
                if (d.enabled && !additive && !guided) {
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
                    if (stats.motion_available)
                        ImGui::Text("Physical mouse speed: %.0f counts/s", stats.mouse_speed);
                    else if (stats.running)
                        status_note("Waiting for physical mouse input.");
                }
            }
            if (columns)
                ImGui::EndTable();
        }

        if (rendered_page == Page::auto_click) {

            const bool columns = setting_columns("Auto click groups");
            const bool tracking = settings.flick.mode == receiver::AimMode::tracking;
            ImGui::BeginDisabled(settings.mouse_backend != 0 || !tracking);
            changed |= ImGui::Checkbox("Enable triggerbot", &settings.trigger.enabled);
            hover_help(settings.mouse_backend != 0 ? "Requires Pi output with scheduled-click support."
                       : !tracking ? "Available in Aim assist mode."
                       : settings.color.mode == 1 ? "Clicks when the selected color surrounds the crosshair."
                                                  : "Clicks while a target is under the crosshair.");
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
                section("Color match");
                if (slider_int("Color scan distance", &settings.trigger.color_radius, 1, 1024, "%d px",
                               "Scan left, right, and above the crosshair.")) {
                    settings.trigger.color_tolerance =
                        std::min(settings.trigger.color_tolerance, settings.trigger.color_radius);
                    changed = true;
                }
                changed |= slider_int("Color scan tolerance", &settings.trigger.color_tolerance, 0,
                                      settings.trigger.color_radius, "%d px",
                                      "Widen the scan strips. Aim offsets leave these strips in place.");
            }
            if (columns)
                ImGui::TableNextColumn();
            section("Click timing");
            changed |= slider_int("Wait before first click", &settings.trigger.delay_ms, 0, 1000, "%d ms");
            if (settings.trigger.spray)
                changed |=
                    slider_int("Time between clicks", &settings.trigger.interval_ms, 10, 1000, "%d ms");
            changed |= slider_int("Button hold duration", &settings.trigger.press_ms, 1, 1000, "%d ms");
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            if (settings.trigger.enabled) {
                ImGui::TextWrapped("%s", stats.trigger_status.empty() ? "Waiting for activation"
                                                                    : stats.trigger_status.c_str());
                hover_help("Requires active assist and Pi scheduled clicks. Holding the click button pauses it.");
            }
            if (settings.trigger.enabled || stats.auto_triggered)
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
            bool enabled = settings.flick.mode == receiver::AimMode::silent;
            ImGui::BeginDisabled(settings.mouse_backend != 0 || calibration_status.running ||
                                 calibration_status.operation_active);
            if (ImGui::Checkbox("Enable Silent Aim", &enabled))
                set_aim_mode(enabled ? receiver::AimMode::silent : receiver::AimMode::tracking);
            hover_help(settings.mouse_backend != 0 ? "Requires Pi output with timed flick support."
                                                   : "Tap to aim, click once, and return. Requires verified calibration.");
            ImGui::EndDisabled();
            if (enabled)
                discrete_aim_settings(true);

            if (columns)
                ImGui::TableNextColumn();
            section("Setup");
            if (passive_selected) {
                if (ImGui::Button("Open Setup"))
                    go_to(Page::connections);
                hover_help("Switch to an advanced session to use mouse control.");
            } else if (settings.mouse_backend != 0) {
                if (ImGui::Button("Choose mouse output"))
                    go_to(Page::connections);
                hover_help("Silent Aim requires Pi output.");
            } else {
                if (stats.running)
                    ImGui::TextWrapped("Calibration: %s", calibration_status.message.c_str());
                if (ImGui::Button("Open calibration settings"))
                    go_to(Page::movement);
            }
            if (ImGui::CollapsingHeader("Legacy aim and return")) {
                ImGui::PushID("Legacy aim and return");
                ImGui::BeginDisabled(settings.mouse_backend != 0 ||
                                     settings.flick.mode != receiver::AimMode::tracking ||
                                     calibration_status.running || calibration_status.operation_active);
                changed |= ImGui::Checkbox("Enable legacy aim and return", &settings.return_action.enabled);
                hover_help("Requires Aim assist mode and Pi output.");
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
                ImGui::PopID();
            }
            if (columns)
                ImGui::EndTable();
        }

#ifdef _WIN32
        if (rendered_page == Page::spike)
            spike.draw(preferences.current.sender_ip);
#endif
        if (rendered_page == Page::preview) {

            const bool columns = ImGui::BeginTable("Preview layout", 2, ImGuiTableFlags_SizingStretchProp);
            if (columns) {
                ImGui::TableSetupColumn("Window controls", ImGuiTableColumnFlags_WidthStretch, 1.3f);
                ImGui::TableSetupColumn("Overlay controls", ImGuiTableColumnFlags_WidthStretch, 1.f);
                ImGui::TableNextColumn();
            }
            section("Preview window");
            if (passive_selected) {
                if (ImGui::Button("View raw video in Setup"))
                    go_to(Page::connections);
            }
            ImGui::BeginDisabled(passive_selected);
            changed |= ImGui::Checkbox("Show video window", &settings.preview);
            hover_help(passive_selected ? "The overlay window requires an advanced session."
                                        : "Use Show preview to bring the window forward.");
            if (stats.inferred)
                ImGui::Text("%d x %d | %llu frames processed", stats.width, stats.height,
                            static_cast<unsigned long long>(stats.inferred));
            if (columns)
                ImGui::TableNextColumn();
            auto& v = settings.visual;
            section("Overlays");
            changed |= ImGui::Checkbox("Detection boxes", &v.boxes);
            changed |= ImGui::Checkbox("Search-area circle", &v.fov);
            changed |= ImGui::Checkbox("Confidence labels", &v.confidence);
            changed |= ImGui::Checkbox("Lines to detected targets", &v.tracers);
            if (v.tracers)
                changed |= combo("Line starting point", &v.tracer_origin,
                                 "Bottom of image\0Image center\0Top of image\0");
            section("Overlay appearance");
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
            auto& collection = settings.collection;
            using Mode = receiver::CollectionMode;
            const bool columns = setting_columns("Capture groups");
            int capture_mode = collection.enabled ? int(collection.mode) + 1 : 0;
            if (combo("Capture mode", &capture_mode, "Off\0Interval\0On hotkey\0Instant replay\0Record on hotkey\0")) {
                collection.enabled = capture_mode != 0;
                if (collection.enabled)
                    collection.mode = Mode(capture_mode - 1);
                changed = true;
            }
            if (collection.enabled && collection.mode == Mode::interval)
                changed |= slider_int("Time between saved images", &collection.interval_ms, 100, 60'000, "%d ms");
            if (collection.enabled && collection.mode == Mode::replay) {
                changed |= slider_int("Replay length", &collection.replay_seconds, 1, 12, "%d s");
                ImGui::TextWrapped("%zu frames in memory. Replay shortcut: %s", stats.replay_frames, capture_hint().c_str());
                ImGui::BeginDisabled(!stats.replay_frames);
                if (ImGui::Button("Play instant replay"))
                    invoke_action(Action::capture);
                ImGui::EndDisabled();
            } else if (collection.enabled && collection.mode == Mode::manual) {
                changed |= slider_int("Clip length limit", &collection.replay_seconds, 1, 12, "%d s");
                ImGui::TextWrapped("Record, then press again to play: %s", capture_hint().c_str());
                ImGui::BeginDisabled(!stats.running);
                if (ImGui::Button(stats.capture_recording ? "Stop and play" :
                                  stats.replay_frames ? "Play recorded clip" : "Record clip"))
                    invoke_action(Action::capture);
                ImGui::EndDisabled();
            } else if (collection.enabled && collection.mode == Mode::hotkey) {
                ImGui::TextWrapped("Save one frame: %s", capture_hint().c_str());
                ImGui::BeginDisabled(!stats.running || stats.capture_pending);
                if (ImGui::Button("Save next frame"))
                    invoke_action(Action::capture);
                ImGui::EndDisabled();
            }
            if (columns)
                ImGui::TableNextColumn();
            changed |= input_string("Output folder", collection.directory, "Images are saved as lossless PPM files.");
            changed |= ImGui::Checkbox("Save YOLO labels with each image", &collection.auto_label);
            hover_help("Review predictions in labels/ before training.");
            if (collection.enabled && !stats.running)
                status_note("Waiting for a session.");
            if (collection.enabled || stats.collected_frames)
                ImGui::Text("Images saved: %llu", static_cast<unsigned long long>(stats.collected_frames));
            if (!stats.collection_error.empty())
                ImGui::TextWrapped("Capture error: %s", stats.collection_error.c_str());
            if (ImGui::Button("View incoming video"))
                go_to(Page::preview);
            if (columns)
                ImGui::EndTable();
            if (!playback.empty()) {
                section("Instant replay");
                const auto origin = playback.front().frame->complete_ns;
                const float length = float(double(playback.back().frame->complete_ns - origin) / 1e9);
                if (replay_playing) {
                    replay_position = std::min(replay_position + ImGui::GetIO().DeltaTime, length);
                    replay_playing = replay_position < length;
                }
                ImGui::BeginDisabled(length <= 0);
                if (ImGui::Button(replay_playing ? "Pause" : "Play")) {
                    if (replay_position >= length)
                        replay_position = 0;
                    replay_playing = !replay_playing;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(replay_save.valid());
                if (ImGui::Button("Save replay frames")) {
                    replay_save = std::async(std::launch::async,
                        [clip = playback, output = collection, classes = playback_names]() mutable {
                            const auto parent = std::filesystem::path(output.directory) / "replays";
                            const auto id = std::to_string(receiver::random_id());
                            const auto path = parent / id, temporary = parent / (".saving-" + id);
                            std::filesystem::create_directories(parent);
                            if (!std::filesystem::create_directory(temporary))
                                throw std::runtime_error("Cannot create a replay folder");
                            try {
                                output.directory = temporary.string();
                                output.enabled = true;
                                auto frames = nlohmann::json::array();
                                for (size_t i = 0; i < clip.size(); ++i) {
                                    const auto name = std::to_string(i);
                                    receiver::collect_sample(*clip[i].frame, clip[i].detections, output, name);
                                    frames.push_back({{"image", "images/" + name + ".ppm"},
                                                      {"offset_ns", clip[i].frame->complete_ns -
                                                                    clip.front().frame->complete_ns}});
                                }
                                receiver::write_json_atomic({{"version", 1}, {"classes", classes},
                                                             {"frames", std::move(frames)}},
                                                            temporary / "replay.json");
                                std::filesystem::rename(temporary, path);
                            } catch (...) {
                                std::error_code ignored;
                                std::filesystem::remove_all(temporary, ignored);
                                throw;
                            }
                            return path.string();
                        });
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Button("Close replay")) {
                    playback.clear();
                    replay_texture.clear();
                }
                if (!playback.empty()) {
                    if (ImGui::SliderFloat("Playback position", &replay_position, 0, length, "%.2f s"))
                        replay_playing = false;
                    const auto at = replay_position >= length ? playback.back().frame->complete_ns
                                                             : origin + int64_t(replay_position * 1e9);
                    const auto end = std::upper_bound(playback.begin(), playback.end(), at,
                        [](int64_t timestamp, const receiver::Preview& image) {
                            return timestamp < image.frame->complete_ns;
                        });
                    const auto& picture = end == playback.begin() ? playback.front() : *std::prev(end);
                    replay_texture.update(*picture.frame);
                    receiver::gui::draw_preview_image({replay_texture.id(), replay_texture.w, replay_texture.h},
                        picture, settings, stats, playback_names, replay_simulated,
                        {ImGui::GetContentRegionAvail().x, 310}, 2);
                }
            }
        }

        if (rendered_page == Page::profiles) {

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
                        notice = "Aimmy settings imported.";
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
                    status_note(note.c_str());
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
            ImGui::BeginDisabled(busy() || stats.model_loading || stats.benchmarking);
            if (ImGui::Button("Load profile...", ImVec2(190, 36)) || file_dialog.ready("profile"))
                if (auto path = file_dialog.choose(window, false, 0, "profile"))
                    open_profile(*path);
            hover_help("Loading turns off mouse control. Machine setup comes from setup.json.");
            input_string("Search profiles", profile_filter);
            bool found_profile = false;
            for (const auto& item : library)
                if (!item.model && matches(item.name, profile_filter)) {
                    found_profile = true;
                    ImGui::PushID(item.path.string().c_str());
                    if (ImGui::Selectable(item.name.c_str(), item.path.string() == profile))
                        open_profile(item.path.string());
                    hover_help(item.path.string().c_str());
                    ImGui::PopID();
                }
            library_feedback(!found_profile, !profile_filter.empty(), "profiles");
            ImGui::EndDisabled();
            if (!profile.empty()) {
                ImGui::Spacing();
                status_note("Current profile");
                ImGui::TextWrapped("%s", profile.c_str());
            }
        }

        if (rendered_page == Page::preferences) {

            const bool columns = setting_columns("App groups");
            section("Window and theme");
            changed |= ImGui::Checkbox("Keep Receiver above other windows", &settings.ui.always_on_top);
            ImGui::BeginDisabled(!windows_desktop);
            changed |= ImGui::Checkbox("Hide Receiver from screen capture", &settings.ui.stream_guard);
            hover_help(windows_desktop ? "Capture exclusion depends on the recorder." : "Available on Windows.");
            ImGui::EndDisabled();
            changed |= ImGui::ColorEdit3("Interface accent color", settings.ui.accent.data(),
                                         ImGuiColorEditFlags_NoInputs);
            if (columns) ImGui::TableNextColumn();
            section("Mouse control");
            ImGui::TextWrapped(windows_desktop ? "Delete stops mouse control even outside Receiver."
                                              : "Press Delete while Receiver has focus to stop mouse control.");
            changed |= ImGui::Checkbox("Allow model switching by keyboard", &settings.ui.model_switch);
            hover_help("Applies to both PCs. Switching models disarms assistance.");
            if (columns) ImGui::EndTable();
            section("Keyboard shortcuts", windows_desktop ? "These shortcuts work system-wide on this PC."
                                                         : "Keep Receiver focused. Use the left modifier keys.");
            if (ImGui::Checkbox("Allow single-key shortcuts for pages and models while focused", &draft_plain))
                key_save_failed = false;
            if (listening) {
                ImGui::TextColored(accent, "Setting %s. Hold two modifiers and press a key. Esc cancels.",
                                   shortcuts::rows[*listening].name);
            } else {
                status_note("Choose Off to unassign a key. Sender has its own shortcuts.");
            }
            if (ImGui::BeginTable("Shortcuts", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch, 1.3f);
                ImGui::TableSetupColumn("Hold", ImGuiTableColumnFlags_WidthStretch, 1.2f);
                ImGui::TableSetupColumn("Press", ImGuiTableColumnFlags_WidthStretch, .8f);
                ImGui::TableSetupColumn("Quick set", ImGuiTableColumnFlags_WidthFixed, 88);
                ImGui::TableHeadersRow();
                for (size_t i = 0; i < draft_keys.size(); ++i) {
                    auto& chord = draft_keys[i];
                    ImGui::PushID(int(i));
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(shortcuts::rows[i].name);
                    ImGui::TableNextColumn();
                    ImGui::BeginDisabled(listening.has_value());
                    const auto before = chord;
                    ImGui::BeginDisabled(!chord.key);
                    ImGui::SetNextItemWidth(-1);
                    int idx = int(std::find(std::begin(shortcuts::masks), std::end(shortcuts::masks), chord.mods)
                                  - std::begin(shortcuts::masks));
                    if (ImGui::Combo("##mods", &idx, shortcuts::modifiers, int(std::size(shortcuts::masks))))
                        chord.mods = shortcuts::masks[idx];
                    ImGui::EndDisabled();
                    ImGui::TableNextColumn();
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##key", shortcuts::label(chord.key).c_str())) {
                        for (int k : shortcuts::keys)
                            if (ImGui::Selectable(shortcuts::label(k).c_str(), k == chord.key)) chord.key = k;
                        ImGui::EndCombo();
                    }
                    if (before != chord) key_save_failed = false;
                    ImGui::EndDisabled();
                    ImGui::TableNextColumn();
                    ImGui::BeginDisabled(stats.armed || (listening && *listening != i));
                    if (ImGui::Button(listening == i ? "Cancel" : "Set keys", ImVec2(-1, 0))) {
                        if (listening) listening.reset();
                        else {
                            listening = i;
                            listen_deadline = receiver::now_ns() + 10'000'000'000LL;
                            for (int k : shortcuts::keys) if (k) previous_keys[k] = gui.key_down(k);
                        }
                    }
                    hover_help(stats.armed ? "Disarm first to record a shortcut." :
                               "Press Ctrl+Alt, Ctrl+Shift, Alt+Shift or all three, then A-Z, 0-9, F1-F11 or backslash.");
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            const auto issue = shortcuts::validate(draft_keys, draft_plain);
            ImGui::BeginDisabled(listening.has_value());
            ImGui::BeginDisabled(!issue.empty() || smoke);
            if (ImGui::Button("Save shortcuts")) {
                key_save_failed = !shortcuts::save(key_file, draft_keys, draft_plain);
                if (!key_save_failed) {
                    bindings = draft_keys;
                    plain_keys = draft_plain;
                    key_notice = "Saved on this PC.";
                    for (auto chord : bindings)
                        if (chord.key) previous_keys[chord.key] = gui.key_down(chord.key);
                }
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Undo changes")) {
                draft_keys = bindings;
                draft_plain = plain_keys;
                key_save_failed = false;
                key_notice.clear();
            }
            ImGui::SameLine();
            if (ImGui::Button("Restore defaults")) {
                draft_keys = shortcuts::defaults();
                draft_plain = true;
                key_save_failed = false;
            }
            ImGui::EndDisabled();
            if (!issue.empty()) ImGui::TextWrapped("%s", issue.c_str());
            else if (key_save_failed) ImGui::TextWrapped("Save failed. Check user-settings folder permissions.");
            else if (draft_keys != bindings || draft_plain != plain_keys) ImGui::TextUnformatted("Save to apply changes.");
            else ImGui::TextUnformatted(key_notice.c_str());
            if (!smoke && !demo) {
                ImGui::Spacing();
                remote.render(settings.bind_ip, [&] { app.end_shortcut_arm(); });
            }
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
                if (receiving && stats.detection_frames > 1 && detection_span > 0) {
                    ImGui::Text("%s  %.1f FPS", simulate ? "Practice detections" : "Detections",
                                double(stats.detection_frames - 1) * 1e9 / detection_span);
                    hover_help(simulate ? "Session average using example detections." : "Session average.");
                } else
                    ImGui::TextUnformatted("Detection rate  Waiting for samples");
                if (stats.running && timing_counts[capture_to_detection_row])
                    ImGui::Text("Capture to detection  %.2f ms p95", timings[capture_to_detection_row][1]);
                else
                    ImGui::TextUnformatted("Capture to detection  Waiting for samples");
            }
            ImGui::Text("Stale frames or results  %llu   |   Expired network frames  %llu",
                        static_cast<unsigned long long>(stats.stale),
                        static_cast<unsigned long long>(stats.network.expired));
            ImGui::Spacing();

            if (ImGui::BeginTabBar("Diagnostic views")) {
                if (ImGui::BeginTabItem("Setup checks")) {

                    auto launch = [&](std::vector<bool> chosen) {
                        app.arm(false);
                        auto opts = test_options;
                        operation = std::async(std::launch::async, [&, chosen, opts] {
                            app.stop();
                            test_hub.start(chosen, opts);
                        });
                    };
                    const char* test_help = passive_selected ? "Switch to an advanced session in Setup."
                                                             : "Checks use simulated mouse output.";
                    if (stats.running && !test_hub.running())
                        status_note("Running checks stops the session.");
                    ImGui::BeginDisabled(passive_selected || busy() || test_hub.running());
                    if (ImGui::Button("Run selected checks", ImVec2(180, 36)))
                        launch(test_selection);
                    hover_help(test_help);
                    ImGui::SameLine();
                    if (ImGui::Button("Run all checks", ImVec2(160, 36)))
                        launch(std::vector<bool>(test_selection.size(), true));
                    hover_help(test_help);
                    ImGui::EndDisabled();
                    if (test_hub.running()) {
                        ImGui::SameLine();
                        if (ImGui::Button("Cancel tests", ImVec2(140, 36)))
                            test_hub.cancel();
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
                            hover_help(entry.description.c_str());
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
                    if (selected_test >= 0 && size_t(selected_test) < entries.size() &&
                        !entries[selected_test].details.empty()) {
                        const auto& entry = entries[selected_test];
                        ImGui::Text("%s  |  %s  |  %.2f s", entry.name.c_str(), entry.status.c_str(),
                                    entry.seconds);
                        ImGui::BeginChild("Test result details", ImVec2(0, 110), ImGuiChildFlags_Borders);
                        ImGui::TextWrapped("%s", entry.details.c_str());
                        ImGui::EndChild();
                    }
                    if (ImGui::CollapsingHeader("Test settings and optional GPU checks")) {
                        ImGui::BeginDisabled(test_hub.running() || busy());
                        input_string("Python executable", test_options.python,
                                     "Optional model checks need Python and their model dependencies.");
                        if (ImGui::Button("Choose Python...") || file_dialog.ready("python"))
                            if (auto file = file_dialog.choose(window, false, 2, "python"))
                                test_options.python = *file;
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
                    if (!report.empty())
                        ImGui::TextWrapped("Test report: %s", report.c_str());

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
                    ImGui::Text("Evicted: %llu | Partial frames skipped: %llu",
                                static_cast<unsigned long long>(stats.network.evicted),
                                static_cast<unsigned long long>(stats.network.partial_skipped));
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
                    hover_help("p50 is the median. p95 and p99 show slower frames.");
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
                    ImGui::PlotLines("p95 ms", latency.data(), int(latency.size()),
                                     int(graph % latency.size()), nullptr, 0, 50, ImVec2(0, 70));
                    if (ImGui::Button("Save performance report")) {
                        try {
                            app.export_metrics("metrics.csv");
                            notice = "Saved metrics.csv in the app folder.";
                            error.clear();
                        } catch (const std::exception& e) {
                            error = e.what();
                        }
                    }
                    hover_help("Timing ends when Receiver sends the mouse command.");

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
            loading_frame.reset();
        }
        if (!smoke && !demo && !simulate && !busy() && stats.running && !stats.calibration_only &&
            !stats.model_loading && !stats.benchmarking && stats.model_revision && stats.video_complete_ns &&
            stats.pi_ready && stats.error.empty() &&
            (remember_session || (preferences_changed > last_session_saved &&
                                  current_ns - preferences_changed > 750'000'000))) {
            try {
                remember_working_session();
            } catch (const std::exception& e) {
                remember_session = false;
                last_session_saved = receiver::now_ns();
                error = e.what();
            }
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
                    auto picture = app.preview();
                    const char* caption = nullptr;
                    if (picture.frame || (!stats.running && !busy()) || !stats.error.empty()) {
                        loading_frame.reset();
                    } else if (loading_frame) {
                        picture.frame = loading_frame;
                        caption = stats.model_loading || !stats.model_revision ? "Loading model..."
                                                                               : "Waiting for live video...";
                    }
                    if (picture.frame)
                        texture.update(*picture.frame);
                    separate_preview.render({texture.id(), texture.w, texture.h}, picture, settings, stats,
                                            names, simulate, caption);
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
    import_cancelled = true;
    app.stop();
    separate_preview.close();
    texture.clear();
    inline_texture.clear();
    replay_texture.clear();
    editor.clear();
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
