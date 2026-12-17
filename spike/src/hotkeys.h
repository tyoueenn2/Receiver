#pragma once
struct Hotkeys {
    HWND h;
    bool conflict[10] = {};
    void bind(Config &c) {
        for (int i = 0; i < 10; i++)
            UnregisterHotKey(h, i + 1);
        for (int i = 0; i < 10; i++) {
            int key = c.keys[i];
            conflict[i] =
                key && !RegisterHotKey(h, i + 1, MOD_NOREPEAT | (key >= 100 ? MOD_CONTROL : 0),
                                       VK_F1 + key % 100 - 1);
        }
    }
    void panel(Config &c) {
        const char *labels[] = {"Plant", "Full tap", "Halved tap", "Toggle half", "Clear attempt",
                                "Reset", "Lock",     "Visibility", "Settings",    "Simulation"};
        for (int i = 0; i < 10; i++) {
            ui::PushID(i);
            auto name = [](int x) -> string {
                return x ? string(x >= 100 ? "Ctrl + F" : "F") + to_string(x % 100) : "Disabled";
            };
            ui::SetNextItemWidth(145);
            if (ui::BeginCombo(labels[i], name(c.keys[i]).c_str())) {
                for (int k = 0; k <= 48; k++) {
                    int id = k > 24 ? k + 76 : k;
                    if (ui::Selectable(name(id).c_str(), id == c.keys[i])) {
                        c.keys[i] = id;
                        bind(c);
                    }
                }
                ui::EndCombo();
            }
            if (conflict[i]) {
                ui::SameLine();
                ui::TextColored({1, .4, .3, 1}, "Unavailable");
            }
            ui::PopID();
        }
    }
};
