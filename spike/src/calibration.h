#pragma once
#include "runtime.h"
#include "hud.h"
#include <commdlg.h>
inline fs::path choose() {
    wchar_t path[4096] = {};
    OPENFILENAMEW f{sizeof(f)};
    f.lpstrFile = path;
    f.nMaxFile = 4096;
    f.lpstrFilter = L"Wave files\0*.wav\0\0";
    f.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameW(&f) ? path : L"";
}
struct Calibration {
    Clip clip;
    float first = 0, last = 0;
    int label = 0;
    string status;
    fs::path path;
    vector<Event> hits;
    Simulation replay;
    void set(Clip v) {
        clip = move(v);
        first = 0;
        last = clip.size() / 48000.f;
        hits.clear();
        status =
            clip.empty() ? "Unsupported or empty WAV" : "Set start to cue onset. First 80 ms used.";
    }
    void evaluate(Runtime &rt, Config c) {
        Detector det;
        hits.clear();
        replay = {};
        replay.cfg = c;
        auto refs = rt.bank.load();
        ofstream report("detected.tsv");
        report << "seconds\tclass\tscore\tdelay_ms\n";
        for (size_t i = 0; i + 240 <= clip.size(); i += 240) {
            Block b{i / 48000.};
            copy_n(clip.data() + i, 240, b.x.begin());
            det.process(b, *refs, c, [&](Event e) {
                e.t = max(0., e.t);
                hits.push_back(e);
                replay.line.add(e, c);
                report << fixed << e.t << '\t' << names[e.cue] << '\t' << e.score << '\t'
                       << (b.t + .005 - e.t + c.offset) * 1000 << '\n';
            });
        }
        status = to_string(hits.size()) + " events written to detected.tsv";
    }
    void panel(Runtime &rt, Config &c, Simulation &sim, bool &mode) {
        Diagnostics info;
        shared_ptr<Clip> received;
        {
            lock_guard l(rt.diagnostics);
            info = rt.diag;
            received = move(rt.recording);
        }
        if (received) {
            path.clear();
            set(move(*received));
        }
        ui::Text("%zu refs | %d hits | %s %.2f | %.1f ms", rt.bank.load()->size(), info.count,
                 names[info.event.cue], info.event.score, 1000 * info.latency);
        ui::Text("Last onset %.3f s", info.event.t);
        ui::Checkbox("Public cue profiles", &c.measured);
        if (c.measured)
            ui::TextWrapped("Experimental. Halved taps confirm half. Disable profiles to use your "
                            "own tap and beep WAVs.");
        if (!c.measured && rt.bank.load()->empty())
            ui::TextWrapped("No templates. Record or import cues before live use.");
        for (int i = 0; i < cueCount; i++) {
            ui::PushID(i);
            ui::Text("%.2f", info.scores[i]);
            ui::SameLine();
            ui::SliderFloat(names[i], c.threshold + i, .1, 1);
            ui::PopID();
        }
        ui::SliderFloat("Sensitivity", &c.sensitivity, .5, 1.5);
        ui::DragFloat("Beep Hz override", &c.hz, 5, 0, 22000, "%.0f");
        ui::InputFloat("Adjust Hz", &c.hz, 1, 100, "%.0f");
        c.hz = clamp(c.hz, 0.f, 22000.f);
        ui::SliderFloat("Noise multiplier", &c.snr, 1, 30);
        for (int i = 0; i < 4; i++) {
            ui::PushID(20 + i);
            ui::SliderFloat("Phase interval", c.period + i, .1, 1.2);
            ui::PopID();
        }
        if (ui::Button(rt.record ? "Stop" : "Record output (15s max)"))
            rt.record = !rt.record;
        ui::SameLine();
        if (ui::Button("Import WAV")) {
            auto p = choose();
            if (!p.empty()) {
                path = p;
                set(loadWav(p));
            }
        }
        ui::TextWrapped("%s", status.c_str());
        if (clip.empty())
            return;
        float len = clip.size() / 48000.f;
        ui::SliderFloat("Trim start", &first, 0, len, "%.4f");
        ui::InputFloat("Onset (s)", &first, .001, .01, "%.4f");
        first = clamp(first, 0.f, len);
        if (first < len)
            ui::SliderFloat("Trim end", &last, first, len, "%.4f");
        last = clamp(last, first, len);
        int a = min(int(clip.size()), int(first * 48000)),
            b = min(int(clip.size()), int(last * 48000));
        if (b - a < 3840) {
            ui::Text("Select at least 80 ms");
            return;
        }
        ui::PlotLines("##wave", clip.data() + a, b - a, 0, nullptr, -1, 1, {365, 60});
        auto p = ui::GetCursorScreenPos();
        auto d = ui::GetWindowDrawList();
        Spectral fft;
        float z = ui::GetIO().FontGlobalScale * 26 / 16;
        for (int i = 0; i < 180; i++) {
            auto s = fft.analyze(clip.data() + a + int(double(b - a - 240) * i / 180));
            for (int j = 0; j < 64; j++) {
                float x = p.x + 2 * i * z, y = p.y + (63 - j) * z;
                int val = min(255, int(800 * s[j]));
                d->AddRectFilled({x, y}, {x + 2 * z, y + z}, IM_COL32(18, val, 60 + val / 2, 255));
            }
        }
        for (auto e : hits)
            if (e.t >= first && e.t <= last) {
                float x = p.x + 360 * z * (e.t - first) / (last - first);
                d->AddLine({x, p.y}, {x, p.y + 64 * z}, 0xff5050ff);
            }
        ui::Dummy({360 * z, 65 * z});
        ui::Combo("Class", &label, names, cueCount);
        if (ui::Button("Save selection")) {
            fs::path dir = fs::path("templates") / names[label];
            error_code ec;
            fs::create_directories(dir, ec);
            if (saveWav(dir / (to_string(chrono::system_clock::now().time_since_epoch().count()) +
                               ".wav"),
                        Clip(clip.begin() + a, clip.begin() + b))) {
                rt.bank.store(make_shared<Bank>(loadBank()));
                status = "Saved and reloaded";
            } else
                status = "Save failed";
        }
        ui::SameLine();
        if (ui::Button("Analyze full clip"))
            evaluate(rt, c);
        if (!hits.empty() && ui::Button("Replay detections in simulation")) {
            sim = replay;
            mode = true;
        }
    }
};
