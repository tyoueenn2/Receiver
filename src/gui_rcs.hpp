#pragma once
#include "receiver/rcs_media.hpp"
#include "receiver/rcs_library.hpp"

namespace {
bool button_mode(const char* label, bool& click) {
    int mode = click;
    if (!combo(label, &mode, "While held\0On click (click again to stop)\0"))
        return false;
    click = mode == 1;
    return true;
}

class RcsEditor {
    using Pattern = receiver::RcsPattern;
    using Clip = receiver::RcsClip;
    receiver::RcsLibrary library;
    bool defer_media = false, attempted = false;
    Pattern draft, applied;
    std::vector<Pattern> undo, redo;
    std::string message, original;
    bool locked = false, hide = false, trimming = false, repeat = false;
    int selected = -1, first = 0, last = 0, seek = 0, shown = -1, direction = 0;
    float zoom = 1, rate = 1;
    ImVec2 pan{};
    double ms = 0;
    Texture texture;
    receiver::Frame frame;
    Clip clip;
    std::future<Clip> pending;
    enum class Job { Import, Seek, Confirm, Restore } job{};
    void request(Job type) {
        attempted = true;
        job = type;
        message.clear();
        direction = 0;
        auto source = clip.source;
        pending = std::async(std::launch::async, [type, source = std::move(source), p = draft, first = first,
                                                  last = last, seek = seek]() mutable {
            if (type == Job::Seek)
                return receiver::decode_clip(std::move(source), seek, seek);
            if (type == Job::Confirm)
                return receiver::decode_clip(std::move(source), first, last);
            auto media = receiver::inspect_media(p.media);
            if (type == Job::Restore)
                return receiver::decode_clip(std::move(media), p.first, p.last);
            return receiver::decode_clip(std::move(media), 0, 0);
        });
    }
    void finish() {
        try {
            clip = pending.get();
            shown = -1;
            if (job == Job::Import) {
                first = seek = 0;
                last = int(clip.source.timestamps.size()) - 1;
                trimming = last > 0;
            }
            if (job != Job::Seek) {
                if (job == Job::Confirm || job == Job::Restore)
                    trimming = false;
                draft.first = clip.first;
                draft.last = clip.last;
                ms = clip.time(clip.last);
            }
        } catch (const std::exception& e) {
            if (job == Job::Seek)
                seek = clip.first;
            if (job == Job::Import)
                draft.media.clear();
            message = e.what();
        }
    }
    void reset(Pattern p, bool importing = false) {
        attempted = false;
        draft = std::move(p);
        original = draft.name;
        undo.clear();
        redo.clear();
        message.clear();
        selected = draft.points.empty() ? -1 : 0;
        zoom = 1;
        pan = {};
        ms = 0;
        direction = 0;
        locked = hide = trimming = false;
        clip = {};
        shown = -1;
        if (!draft.media.empty() && (importing || !defer_media))
            request(importing ? Job::Import : Job::Restore);
    }
    void save(bool rename) {
        library.save(draft, original, rename);
        original = draft.name;
        message = "Saved and applied.";
    }
    void history(std::vector<Pattern>& from, std::vector<Pattern>& to) {
        if (from.empty())
            return;
        to.push_back(draft);
        draft = std::move(from.back());
        from.pop_back();
        selected = int(draft.points.size()) - 1;
    }
    void remove_point() {
        if (selected < 0)
            return;
        draft.points.erase(draft.points.begin() + selected);
        selected = std::min(selected, int(draft.points.size()) - 1);
        if (!draft.points.empty())
            draft.points[0].delay_ms = 0;
    }
    void canvas(const receiver::RcsSettings& r) {
        const bool media = !clip.rgb.empty();
        const int w = media ? clip.source.width : 640, h = media ? clip.source.height : 360;
        const ImVec2 top = ImGui::GetCursorScreenPos();
        const float width = std::max(100.f, ImGui::GetContentRegionAvail().x);
        const float height = std::clamp(width * .66f, 245.f, 520.f);
        const ImVec2 end{top.x + width, top.y + height}, mid{top.x + width / 2, top.y + height / 2};
        auto* draw = ImGui::GetWindowDrawList();
        ImGui::InvisibleButton("##pattern-canvas", {width, height},
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                   ImGuiButtonFlags_MouseButtonMiddle);
        const auto& io = ImGui::GetIO();
        bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
        if (hovered && io.MouseWheel) {
            float old = zoom;
            zoom = std::clamp(zoom * std::pow(1.15f, io.MouseWheel), .25f, 24.f);
            if (!locked) {
                pan.x += (io.MousePos.x - mid.x - pan.x) * (1 - zoom / old);
                pan.y += (io.MousePos.y - mid.y - pan.y) * (1 - zoom / old);
            }
        }
        float z = std::min(width / w, height / h) * zoom;
        bool lock = locked && !trimming && !draft.points.empty();
        if (active && !lock && ImGui::IsMouseDragging(2)) {
            pan.x += io.MouseDelta.x;
            pan.y += io.MouseDelta.y;
        }
        const auto v = r.offset(ms);
        const float ox = mid.x + (lock ? -(draft.origin_x + v.x) * z : pan.x - w * z / 2);
        const float oy = mid.y + (lock ? -(draft.origin_y + v.y) * z : pan.y - h * z / 2);
        draw->PushClipRect(top, end, true);
        draw->AddRectFilled(top, end, IM_COL32(9, 15, 24, 255));
        if (media && !hide) {
            int index = clip.frame_at(ms);
            if (shown != index) {
                auto start = clip.rgb.begin() + (index - clip.first) * clip.frame_bytes();
                frame.pixels.assign(start, start + clip.frame_bytes());
                frame.header.width = uint16_t(clip.width);
                frame.header.height = uint16_t(clip.height);
                ++frame.header.sequence;
                texture.update(frame);
                shown = index;
            }
            draw->AddImage(texture.id(), {ox, oy}, {ox + w * z, oy + h * z});
        } else {
            for (float x = mid.x - std::floor(width / 64) * 32; x < end.x; x += 32)
                draw->AddLine({x, top.y}, {x, end.y}, IM_COL32(37, 49, 66, 255));
            for (float y = mid.y - std::floor(height / 64) * 32; y < end.y; y += 32)
                draw->AddLine({top.x, y}, {end.x, y}, IM_COL32(37, 49, 66, 255));
        }
        auto& pts = draft.points;
        // Mark in source coordinates. Reversing a live axis must never mirror a newly entered point.
        const float dx = lock ? r.strength_x : 1.f, dy = lock ? r.strength_y : 1.f;
        const float sx = draft.scale * dx, sy = draft.scale * dy;
        auto screen = [&](float x, float y) {
            return ImVec2(ox + (draft.origin_x + x) * z, oy + (draft.origin_y + y) * z);
        };
        int hit = -1;
        float closest = 12;
        ImVec2 prev{};
        for (int i = 0; i < int(pts.size()); ++i) {
            auto& p = pts[i];
            ImVec2 here = screen((p.x - draft.origin_x) * sx + draft.shift_x * dx,
                                 (p.y - draft.origin_y) * sy + draft.shift_y * dy);
            const float d = std::hypot(io.MousePos.x - here.x, io.MousePos.y - here.y);
            if (d <= closest) {
                closest = d;
                hit = i;
            }
            if (i)
                draw->AddLine(prev, here, IM_COL32(95, 213, 255, 220), 2);
            prev = here;
            draw->AddCircleFilled(here, 10,
                                  i == selected ? IM_COL32(226, 122, 18, 255) : IM_COL32(13, 102, 172, 255));
            auto label = std::to_string(i + 1);
            auto size = ImGui::CalcTextSize(label.c_str());
            draw->AddText({here.x - size.x / 2, here.y - size.y / 2}, IM_COL32_WHITE, label.c_str());
        }
        if (!pts.empty()) {
            auto c = screen(v.x, v.y);
            auto gold = IM_COL32(255, 209, 77, 255);
            draw->AddCircle(c, 14, gold, 0, 2);
            draw->AddLine({c.x - 20, c.y}, {c.x + 20, c.y}, gold);
            draw->AddLine({c.x, c.y - 20}, {c.x, c.y + 20}, gold);
        } else if (!media)
            draw->AddText({top.x + 16, top.y + 16}, IM_COL32_WHITE, "Import media or click to place point 1");
        draw->PopClipRect();
        if (trimming || lock || pending.valid())
            return;
        if (hovered && ImGui::IsMouseClicked(0)) {
            if (io.KeyShift)
                hit = -1;
            selected = hit;
            if (hit < 0 && pts.size() < 512 && sx && sy) {
                float x = (io.MousePos.x - ox) / z, y = (io.MousePos.y - oy) / z;
                if (media && (x < 0 || y < 0 || x > w || y > h))
                    return;
                if (pts.empty()) {
                    draft.origin_x = x;
                    draft.origin_y = y;
                }
                x = draft.origin_x + (x - draft.origin_x - draft.shift_x) / sx;
                y = draft.origin_y + (y - draft.origin_y - draft.shift_y) / sy;
                selected = int(pts.size());
                pts.push_back({x, y, selected ? draft.interval : 0});
            }
        }
        if (active && ImGui::IsMouseDragging(0) && selected >= 0 && sx && sy) {
            pts[selected].x += io.MouseDelta.x / (z * sx);
            pts[selected].y += io.MouseDelta.y / (z * sy);
        }
        if (active && ImGui::IsMouseDragging(1) && !pts.empty()) {
            draft.shift_x += io.MouseDelta.x / z;
            draft.shift_y += io.MouseDelta.y / z;
        }
    }
    void trim() {
        const int max = int(clip.source.timestamps.size()) - 1;
        auto time = [&](int i) {
            return (clip.source.timestamps[i] - clip.source.timestamps.front()) / 1000;
        };
        ImGui::Text("In %.3f s   Out %.3f s   %d frames", time(first), time(last), last - first + 1);
        if (slider_int("In frame", &first, 0, last))
            seek = first = std::clamp(first, 0, last);
        if (slider_int("Out frame", &last, first, max))
            seek = last = std::clamp(last, first, max);
        slider_int("Preview frame", &seek, 0, max);
        seek = std::clamp(seek, 0, max);
        if (ImGui::Button("< Frame"))
            seek = std::max(0, seek - 1);
        ImGui::SameLine();
        if (ImGui::Button("Frame >"))
            seek = std::min(max, seek + 1);
        ImGui::SameLine();
        if (ImGui::Button("Set in"))
            first = std::min(seek, last);
        ImGui::SameLine();
        if (ImGui::Button("Set out"))
            last = std::max(seek, first);
        if (ImGui::Button("Confirm clip", {-1, 0}))
            request(Job::Confirm);
        else if (!pending.valid() && seek != clip.first && !ImGui::IsAnyItemActive())
            request(Job::Seek);
        status_note("Both endpoints are included. Confirm to open the last frame.");
    }
    void timeline(const receiver::RcsSettings& r) {
        const bool video = clip.last > clip.first;
        const double duration =
            video ? clip.time(clip.last) : std::max(1., draft.time_at(draft.points.size()) / double(r.speed));
        if (direction) {
            ms += direction * ImGui::GetIO().DeltaTime * 1000 * rate;
            if (ms < 0 || ms > duration) {
                if (repeat)
                    ms = direction > 0 ? 0 : duration;
                else
                    direction = 0;
            }
        }
        ms = std::clamp(ms, 0., duration);
        auto step = [&](int delta) {
            direction = 0;
            ms = video ? clip.time(std::clamp(clip.frame_at(ms) + delta, clip.first, clip.last))
                       : std::clamp(ms + delta * draft.interval / double(r.speed), 0., duration);
        };
        if (ImGui::Button("< Step"))
            step(-1);
        ImGui::SameLine();
        if (ImGui::Button("Reverse")) {
            if (ms <= 0)
                ms = duration;
            direction = -1;
        }
        ImGui::SameLine();
        if (ImGui::Button(direction ? "Pause" : "Play")) {
            if (direction)
                direction = 0;
            else {
                if (ms >= duration)
                    ms = 0;
                direction = 1;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Step >"))
            step(1);
        ImGui::SameLine();
        if (ImGui::Button("End")) {
            ms = duration;
            direction = 0;
        }
        double zero = 0;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderScalar("##time", ImGuiDataType_Double, &ms, &zero, &duration, "%.1f ms",
                                ImGuiSliderFlags_AlwaysClamp))
            direction = 0;
        if (video)
            ImGui::Text("Frame %d / %d    %.1f ms", clip.frame_at(ms) - clip.first + 1,
                        clip.last - clip.first + 1, clip.time(clip.frame_at(ms)));
        if (!draft.points.empty()) {
            double t = ms * r.speed;
            int total = draft.time_at(draft.points.size());
            if (r.loop)
                t = std::fmod(t, total + draft.interval);
            int at = 0;
            size_t index = 0;
            while (index + 1 < draft.points.size() && at + draft.points[index + 1].delay_ms <= t)
                at += draft.points[++index].delay_ms;
            auto offset = r.offset(ms);
            ImGui::Text("Point %zu / %zu    Center  %+.1f, %+.1f px", index + 1, draft.points.size(),
                        offset.x, offset.y);
        }
        ImGui::Checkbox("Lock point to center", &locked);
        ImGui::SameLine();
        ImGui::Checkbox("Replay", &repeat);
        slider_float("Preview speed", &rate, .1f, 2, "%.2fx");
        if (video && selected >= 0 && ImGui::Button("Set point timing from frame")) {
            int target = int(std::round(clip.time(clip.frame_at(ms)) * r.speed));
            int delay = selected ? target - draft.time_at(selected - 1) : 0;
            if (!selected || delay < 1 || delay > 60000)
                message = "Point 1 starts at 0. Choose a later frame than the preceding point.";
            else {
                draft.points[selected].delay_ms = delay;
                message = "Updated timing for point " + std::to_string(selected + 1);
            }
        }
    }
    void points() {
        auto& pts = draft.points;
        char name[97]{};
        std::snprintf(name, sizeof(name), "%s", draft.name.c_str());
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputTextWithHint("##pattern-name", "Pattern name", name, sizeof(name)))
            draft.name = name;
        float shift[] = {draft.shift_x, draft.shift_y};
        field_label("Pattern position X / Y");
        if (ImGui::DragFloat2("##shift", shift, .25f, -65536, 65536, "%.1f px")) {
            draft.shift_x = shift[0];
            draft.shift_y = shift[1];
        }
        slider_float("Scale", &draft.scale, .01f, 10, "%.2fx");
        draft.scale = std::clamp(draft.scale, .01f, 10.f);
        number_input("Default interval (ms)", &draft.interval, 1, 10);
        draft.interval = std::clamp(draft.interval, 1, 60000);
        if (ImGui::Button("Apply interval to all"))
            for (size_t i = 1; i < pts.size(); ++i)
                pts[i].delay_ms = draft.interval;
        ImGui::Text("%zu dots    %d ms", pts.size(), draft.time_at(pts.size()));
        if (ImGui::BeginTable("Point times", 4,
                              ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV,
                              {0, 176})) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 32);
            ImGui::TableSetupColumn("X");
            ImGui::TableSetupColumn("Y");
            ImGui::TableSetupColumn("Gap ms");
            ImGui::TableHeadersRow();
            for (int i = 0; i < int(pts.size()); ++i) {
                ImGui::PushID(i);
                ImGui::TableNextColumn();
                if (ImGui::Selectable(std::to_string(i + 1).c_str(), selected == i))
                    selected = i;
                for (float* axis : {&pts[i].x, &pts[i].y}) {
                    ImGui::TableNextColumn();
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::DragFloat(axis == &pts[i].x ? "##x" : "##y", axis, .25f, -65536, 65536,
                                         "%.1f"))
                        selected = i;
                }
                ImGui::TableNextColumn();
                if (i) {
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::DragInt("##delay", &pts[i].delay_ms, 1, 1, 60000, "%d",
                                       ImGuiSliderFlags_AlwaysClamp))
                        selected = i;
                } else
                    ImGui::TextDisabled("Start");
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (selected < 0)
            return;
        ImGui::Text("Point %d   %d ms", selected + 1, draft.time_at(selected));
        auto move = [&](int delta) {
            int to = selected + delta;
            if (to < 0 || to >= int(pts.size()))
                return;
            std::swap(pts[selected].x, pts[to].x);
            std::swap(pts[selected].y, pts[to].y);
            selected = to;
        };
        if (ImGui::Button("Up"))
            move(-1);
        ImGui::SameLine();
        if (ImGui::Button("Down"))
            move(1);
        ImGui::SameLine();
        if (ImGui::Button("Insert") && pts.size() < 512) {
            auto p = pts[selected];
            if (selected + 1 < int(pts.size())) {
                p.x = (p.x + pts[selected + 1].x) / 2;
                p.y = (p.y + pts[selected + 1].y) / 2;
            }
            p.delay_ms = draft.interval;
            pts.insert(pts.begin() + selected + 1, p);
            ++selected;
        }
        ImGui::SameLine();
        if (ImGui::Button("Remove"))
            remove_point();
        if (selected >= 0 && ImGui::Button("Use selected as origin")) {
            draft.origin_x = pts[selected].x;
            draft.origin_y = pts[selected].y;
        }
    }
    bool live(receiver::Settings& settings, const std::string& shortcut) {
        auto& r = settings.rcs;
        bool changed = false;
        ImGui::Text("Toggle RCS shortcut: %s", shortcut.c_str());
        if (windows_desktop)
            changed |= ImGui::Checkbox("Allow toggle without focus", &r.background_key);
        status_note("The key toggles RCS. The physical mouse button controls playback while armed.");
        int button = r.button - 1;
        if (combo("Playback button", &button, mouse_buttons, settings.mouse_backend ? 5 : 8)) {
            r.button = button + 1;
            changed = true;
        }
        changed |= button_mode("Playback behavior", r.click);
        if (ImGui::Button("Reverse X")) {
            r.strength_x = -r.strength_x;
            changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Reverse Y")) {
            r.strength_y = -r.strength_y;
            changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset axes")) {
            r.strength_x = r.strength_y = 1;
            changed = true;
        }
        changed |= slider_float("Horizontal strength", &r.strength_x, -5, 5, "%.2fx");
        changed |= slider_float("Vertical strength", &r.strength_y, -5, 5, "%.2fx");
        status_note("1 follows the dots. Negative values reverse that axis.");
        changed |= slider_float("Pattern speed", &r.speed, .1f, 5, "%.2fx");
        changed |= slider_int("Return on release", &r.return_ms, 0, 5000, "%d ms");
        changed |= ImGui::Checkbox("Smooth between points", &r.smooth);
        changed |= ImGui::Checkbox("Repeat instead of holding last", &r.loop);
        changed |= ImGui::Checkbox("Show center in live preview", &r.preview);
        return changed;
    }

  public:
    void load(Pattern& active) {
        library.refresh();
        library.restore(active);
    }
    void clear() {
        texture.clear();
    }
    bool render(receiver::Settings& s, const receiver::AppStatus& stats, GuiBackend& gui, FileDialog& files,
                const std::string& shortcut) {
        auto& r = s.rcs;
        bool changed = ImGui::Checkbox("Enable RCS", &r.enabled);
        ImGui::SameLine();
        ImGui::Text("Active pattern: %s    %s", r.pattern.name.empty() ? "None" : r.pattern.name.c_str(),
                    stats.rcs_playing ? "Playing" : "");
        defer_media = stats.armed;
        if (!library.warning().empty())
            status_note(library.warning().c_str());
        if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            finish();
        if (!pending.valid() && applied != r.pattern) {
            applied = r.pattern;
            reset(applied);
        }
        if (!stats.armed && !pending.valid() && clip.rgb.empty() && !draft.media.empty() && !attempted)
            request(Job::Restore);
        auto apply = [&] {
            applied = r.pattern = draft;
            changed = true;
        };
        ImGui::BeginDisabled(pending.valid());
        ImGui::SetNextItemWidth(195);
        if (ImGui::BeginCombo("##library", original.empty() ? "Pattern library" : original.c_str())) {
            if (ImGui::IsWindowAppearing() && !stats.armed)
                library.refresh();
            for (const auto& [name, item] : library.entries()) {
                if (ImGui::Selectable(name.c_str(), original == name)) {
                    reset(item.pattern);
                    apply();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("New"))
            reset({});
        ImGui::SameLine();
        if (ImGui::Button("Duplicate")) {
            original.clear();
            draft.name = draft.name.substr(0, 90) + " copy";
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!library.contains(original));
        if (ImGui::Button("Delete"))
            ImGui::OpenPopup("Delete pattern?");
        if (ImGui::BeginPopupModal("Delete pattern?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Remove %s from the library?", original.c_str());
            if (ImGui::Button("Delete permanently")) {
                try {
                    library.erase(original);
                    bool active = r.pattern.name == original;
                    reset({});
                    if (active)
                        apply();
                } catch (const std::exception& e) {
                    message = e.what();
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel"))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Import JSON") || files.ready("rcs-import"))
            if (auto file = files.choose(gui.window, false, 0, "rcs-import")) {
                try {
                    reset(receiver::read_pattern(receiver::read_json_file(*file)));
                    original.clear();
                } catch (const std::exception& e) {
                    message = e.what();
                }
            }
        ImGui::SameLine();
        ImGui::BeginDisabled(draft.points.empty() || trimming);
        if (ImGui::Button("Export JSON") || files.ready("rcs-export"))
            if (auto file = files.choose(gui.window, true, 0, "rcs-export")) {
                try {
                    receiver::write_json_atomic(receiver::pattern_json(draft), *file);
                } catch (const std::exception& e) {
                    message = e.what();
                }
            }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (pending.valid())
            ImGui::TextDisabled("Reading media...");
        else if (!message.empty())
            ImGui::TextWrapped("%s", message.c_str());
        if (!ImGui::BeginTable("RCS editor", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV))
            return changed;
        ImGui::TableSetupColumn("Media", ImGuiTableColumnFlags_WidthStretch, 1.45f);
        ImGui::TableSetupColumn("Pattern", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableNextColumn();
        ImGui::BeginDisabled(pending.valid());
        if (ImGui::Button("Upload image or video") || files.ready("rcs-media"))
            if (auto file = files.choose(gui.window, false, 4, "rcs-media")) {
                Pattern p;
                p.media = *file;
                reset(p, true);
            }
        ImGui::SameLine();
        if (ImGui::Button("Fit")) {
            pan = {};
            zoom = 1;
        }
        ImGui::SameLine();
        ImGui::Checkbox("Hide media", &hide);
        ImGui::EndDisabled();
        bool editing = !pending.valid() && !trimming;
        if (editing) {
            if (ImGui::Button("Undo"))
                history(undo, redo);
            ImGui::SameLine();
            if (ImGui::Button("Redo"))
                history(redo, undo);
        }
        Pattern before = draft;
        if (editing) {
            ImGui::SameLine();
            if (ImGui::Button("Clear points")) {
                draft.points.clear();
                selected = -1;
            }
        }
        auto preview = r;
        preview.pattern = draft;
        canvas(preview);
        if (trimming) {
            ImGui::BeginDisabled(pending.valid());
            trim();
            ImGui::EndDisabled();
        } else if (editing) {
            timeline(preview);
            status_note(
                "Click in order. Shift-click adds overlapping dots. Drag to edit, right-drag to shift, "
                "middle-drag to pan. Wheel zooms. "
                "Unlock to edit.");
        }
        ImGui::TableNextColumn();
        if (editing) {
            points();
            ImGui::BeginDisabled(draft.points.empty());
            if (ImGui::Button("Save & apply", {-1, 0})) {
                try {
                    save(false);
                    apply();
                } catch (const std::exception& e) {
                    message = e.what();
                }
            }
            if (original != draft.name && library.contains(original) && ImGui::Button("Rename & apply")) {
                try {
                    save(true);
                    apply();
                } catch (const std::exception& e) {
                    message = e.what();
                }
            }
            ImGui::EndDisabled();
            if (draft != before) {
                message.clear();
                if (undo.size() >= 100)
                    undo.erase(undo.begin());
                undo.push_back(std::move(before));
                redo.clear();
            }
        }
        if (ImGui::CollapsingHeader("Playback and hotkey", ImGuiTreeNodeFlags_DefaultOpen))
            changed |= live(s, shortcut);
        ImGui::EndTable();
        return changed;
    }
};
} // namespace
