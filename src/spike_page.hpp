#pragma once
#include "../spike/src/panel_link.h"
#include <imgui.h>
#include <filesystem>
#include <string>

namespace receiver::gui {
class SpikePage {
    spike_panel::Link link;
    spike_panel::Stats stats;
    HANDLE process = nullptr;
    std::string address, error;
    bool initialized = false;
    bool running() {
        if (process && WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
            DWORD code = 0;
            if (GetExitCodeProcess(process, &code) && code)
                error = "Tracker exited with code " + std::to_string(code);
            CloseHandle(process);
            process = nullptr;
        }
        return process != nullptr;
    }

  public:
    ~SpikePage() {
        if (process) {
            InterlockedExchange(&link.data->exit, 1);
            CloseHandle(process);
        }
    }
    void open(const std::string &configured) {
        if (running()) {
            InterlockedExchange(&link.data->show, 1);
            return;
        }
        if (!initialized) {
            address = configured;
            initialized = true;
        }
        if (address.empty() || address.size() > 15 ||
            address.find_first_not_of("0123456789.") != std::string::npos) {
            error = "Enter the Sender PC's IPv4 address.";
            return;
        }
        DWORD id = GetCurrentProcessId();
        if (!link.data && !link.open(id, true)) {
            error = "Could not create tracker status channel.";
            return;
        }
        *link.data = {};
        stats = {};
        wchar_t path[32768]{};
        GetModuleFileNameW(nullptr, path, 32768);
        auto exe = std::filesystem::path(path).parent_path() / L"spike_tracker.exe";
        auto args = L"\"" + exe.wstring() + L"\" " + std::to_wstring(id) + L" " +
                    std::wstring(address.begin(), address.end());
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), args.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                            &startup, &pi)) {
            error = "Could not open spike_tracker.exe beside Receiver. Windows error " +
                    std::to_string(GetLastError());
            return;
        }
        CloseHandle(pi.hThread);
        process = pi.hProcess;
        error.clear();
    }
    void draw(const std::string &configured) {
        const bool active = running();
        if (!initialized) {
            address = configured;
            initialized = true;
        }
        if (active)
            link.exchange(stats, false);
        ImGui::Spacing();
        ImGui::TextUnformatted("Sender IPv4");
        ImGui::BeginDisabled(active);
        char ip[32]{};
        snprintf(ip, sizeof ip, "%s", address.c_str());
        ImGui::SetNextItemWidth(190);
        if (ImGui::InputText("##audioSource", ip, sizeof ip))
            address = ip;
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(active ? "Show HUD settings" : "Open pop-out"))
            open(configured);
        if (active) {
            ImGui::SameLine();
            if (ImGui::Button("Close pop-out"))
                InterlockedExchange(&link.data->exit, 1);
        }
        if (!error.empty())
            ImGui::TextWrapped("%s", error.c_str());
        if (active && stats.error)
            ImGui::TextWrapped("Socket error %d. Check the IP and availability of UDP 39572.",
                               stats.error);
        ImGui::Spacing();
        ImGui::TextColored(active && stats.online ? ImVec4(.35f, .88f, .71f, 1)
                                                  : ImVec4(.94f, .73f, .33f, 1),
                           "%s   /   UDP 39572   /   48 kHz mono",
                           !active        ? "Stopped"
                           : stats.online ? "Receiving"
                                          : "Waiting for Sender");
        if (active) {
            ImGui::PlotLines("##signal", stats.wave, 240, 0, nullptr, -.55f, .55f, ImVec2(-1, 72));
            auto total = stats.packets + stats.lost;
            ImGui::Text("Audio age %.1f ms (%s)    RTT %.1f ms", stats.age,
                        stats.synced ? "clock synced" : "estimated", stats.rtt);
            ImGui::Text("Packets %llu    Missing %llu (%.2f%%)    Late / duplicate %llu",
                        (unsigned long long)stats.packets, (unsigned long long)stats.lost,
                        total ? 100. * stats.lost / total : 0., (unsigned long long)stats.late);
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Text("%s   /   %.31s   /   Tap score %.2f", stats.sim ? "Simulation" : "Live",
                        stats.badge, stats.confidence);
            int ms = int(stats.margin * 1000 + .5f);
            ImGui::SetNextItemWidth(250);
            if (ImGui::SliderInt("Peek margin", &ms, 400, 1200, "%d ms"))
                InterlockedExchange(&link.data->marginMs, ms);
            if (ImGui::Button(stats.sim ? "Return to live" : "Start simulation"))
                InterlockedExchange(&link.data->simulate, 1);
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextWrapped("Enable Send all playback audio in FrameSender before starting it. Use "
                           "a trusted LAN. The stream includes calls and is unencrypted.");
        ImGui::TextWrapped("Close the pop-out to change the source IP. Ctrl+F6 unlocks the HUD for "
                           "dragging. Ctrl+F8 opens calibration and audio diagnostics.");
        ImGui::TextWrapped("The tracker works independently of the video session. Audio only "
                           "updates the display.");
    }
};
} // namespace receiver::gui
