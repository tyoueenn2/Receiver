#pragma once
#include "receiver/remote_shortcuts.hpp"
#include "imgui.h"
#include <memory>

namespace receiver::gui {
// GUI owns the listener. The core independently expires control if this thread stalls.
class RemoteShortcuts {
    std::unique_ptr<remote_shortcuts::Server> listener_;
    std::string secret_;
    std::string notice_;
    bool tested_{};
    bool show_code_{};

  public:
    template<class Dispatch, class State, class Lost>
    void poll(Dispatch dispatch, State state, Lost lost) {
        if (!listener_) return;
        try {
            listener_->poll([&](auto action, auto expiry) {
                if (action == remote_shortcuts::Action::test) tested_ = true;
                return dispatch(action, expiry);
            }, state, lost);
        } catch (const std::exception& error) {
            lost();
            listener_.reset();
            secret_.clear();
            notice_ = error.what();
        }
    }
    template<class Lost>
    void render(const std::string& bind_address, Lost lost) {
        if (listener_) {
            if (ImGui::Button("Stop Sender shortcut control")) {
                lost();
                listener_.reset();
                secret_.clear();
                notice_.clear();
                tested_ = show_code_ = false;
                return;
            }
            ImGui::TextUnformatted(listener_->connected() ? "Sender paired and connected"
                                                         : "Waiting for paired Sender");
            if (ImGui::Button("Copy pairing key")) ImGui::SetClipboardText(secret_.c_str());
            ImGui::SameLine();
            if (ImGui::Button(show_code_ ? "Hide key" : "Show key")) show_code_ = !show_code_;
            if (show_code_) ImGui::TextWrapped("%s", secret_.c_str());
            ImGui::TextWrapped("Paste the key into FrameSender and turn on Control Receiver from this PC. "
                               "Allow inbound UDP 39571 if your firewall blocks it. Keep the key private.");
            if (tested_) ImGui::TextUnformatted("Shortcut test received from Sender.");
        } else {
            if (ImGui::Button("Pair a Sender for shortcuts")) {
                try {
                    const auto key = remote_shortcuts::new_key();
                    if (!key) throw std::runtime_error("Could not generate a secure pairing key.");
                    listener_ = std::make_unique<remote_shortcuts::Server>(*key, bind_address);
                    secret_ = remote_shortcuts::key_text(*key);
                    tested_ = show_code_ = false;
                    notice_.clear();
                } catch (const std::exception& error) {
                    listener_.reset();
                    secret_.clear();
                    notice_ = error.what();
                }
            }
            if (!notice_.empty()) ImGui::TextWrapped("%s", notice_.c_str());
        }
        ImGui::TextWrapped("Sender shortcuts are off by default. Pairing lasts until you close Receiver "
                           "or stop shortcut control. This does not affect video.");
    }
};
} // namespace receiver::gui
