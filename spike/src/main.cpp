#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <d3d11.h>
#include "calibration.h"
#include "window.h"
#include "hotkeys.h"
#include <mmsystem.h>
static bool unlocked = false;
static float zoom = 1;
static float hudHeight = 102;
LRESULT CALLBACK handler(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCHITTEST && unlocked) {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(h, &p);
        if (p.y < hudHeight * zoom)
            return HTCAPTION;
    }
    if (msg == WM_MOUSEACTIVATE)
        return MA_NOACTIVATE;
    return WndProc(h, msg, w, l);
}
void drawer(Config &c, Runtime &rt, Simulation &sim, bool &mode, bool &open, Hotkeys &keys,
            Calibration &cal, State s) {
    if (ui::Button("Close"))
        open = false;
    ui::SameLine();
    ui::Checkbox("Simulation", &mode);
    ui::SameLine();
    ui::Checkbox("Locked", &c.locked);
    ui::SameLine();
    if (ui::Button("Exit"))
        PostQuitMessage(0);
    if (mode)
        simulate(sim);
    ui::Text("Sync %.0f%% | phase %d | tap %.2f", s.sync * 100, s.phase, s.confidence);
    if (s.alternative >= 0)
        ui::Text("Alternative full deadline +%.2fs", s.alternative - s.start);
    ui::Text("Cadence %.2f Hz | %s", s.candidate >= 0 ? 1 / c.period[s.candidate] : 0,
             rt.cap.online ? "Connected" : "Reconnecting");
    if (ui::CollapsingHeader("Display & timing", ImGuiTreeNodeFlags_DefaultOpen)) {
        int lead = lround(c.margin * 1000);
        if (ui::SliderInt("Peek lead", &lead, 400, 1200, "%d ms"))
            c.margin = lead / 1000.f;
        ui::SliderFloat("Opacity", &c.opacity, .2, 1);
        ui::SliderFloat("Scale", &c.scale, .65, 1.8);
        ui::SliderInt("FPS", &c.fps, 15, 144);
        ui::SliderFloat("Offset (s)", &c.offset, -.3, .3);
        ui::Checkbox("Peek half", &c.marker);
        ui::SameLine();
        ui::Checkbox("Flash", &c.flash);
        ui::Checkbox("Trust live coverage after next plant", &c.trust);
        ui::TextWrapped("Missed taps or checkpoints can cause false WIN BY TIME calls.");
    }
    if (ui::CollapsingHeader("Audio / templates / diagnostics")) {
        auto net = rt.cap.snapshot();
        ui::Text("Sender %s   UDP 39572", rt.cap.source.c_str());
        if (net.error)
            ui::Text("Socket error %d", net.error);
        ui::Text("Audio age %.1f ms | RTT %.1f ms | %s", net.age, net.rtt,
                 net.synced ? "Synced" : "Estimated");
        ui::Text("Packets %llu | Lost %llu | Late %llu", (unsigned long long)net.packets,
                 (unsigned long long)net.lost, (unsigned long long)net.late);
        ui::PlotLines("##live", net.wave, 240, 0, nullptr, -.6, .6, ImVec2(-1, 52));
        cal.panel(rt, c, sim, mode);
    }
    if (!c.keys[8] || keys.conflict[8])
        ui::TextWrapped("Settings shortcut unavailable. Restart to reopen this drawer.");
    if (ui::CollapsingHeader("Global hotkeys"))
        keys.panel(c);
    if (ui::Button("Restore defaults")) {
        c = {};
        keys.bind(c);
        SetWindowPos(keys.h, nullptr, c.x, c.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}
int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR args, int) {
    spike_panel::Link panel;
    unsigned long pid = 0;
    char source[16] = {};
    if (sscanf(args, "%lu %15[0-9.]", &pid, source) != 2 || !panel.open(pid, false))
        return 2;
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!parent)
        return 3;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    wchar_t exe[32768];
    GetModuleFileNameW(nullptr, exe, 32768);
    fs::current_path(fs::path(exe).parent_path());
    Config c;
    bool loaded = persist(c, false);
    WNDCLASSW wc{};
    wc.lpfnWndProc = handler;
    wc.hInstance = instance;
    wc.lpszClassName = L"SpikeAudio";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    if (!MonitorFromPoint({c.x, c.y}, MONITOR_DEFAULTTONULL)) {
        c.x = c.y = 60;
    }
    DWORD style = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE;
    HWND h = CreateWindowExW(style, wc.lpszClassName, L"Spike Audio", WS_POPUP, c.x, c.y, 450, 148,
                             nullptr, nullptr, instance, nullptr);
    if (!h || !CreateDeviceD3D(h))
        return 1;
    ui::CreateContext();
    auto &io = ui::GetIO();
    io.IniFilename = nullptr;
    ImFontConfig font;
    font.SizePixels = 26;
    io.Fonts->AddFontDefault(&font);
    ui::StyleColorsDark();
    auto base = ui::GetStyle();
    base.FrameRounding = 4;
    base.Colors[ImGuiCol_WindowBg] = {.07, .09, .12, 1};
    ImGui_ImplWin32_Init(h);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);
    Hotkeys keys{h};
    keys.bind(c);
    bool open = !loaded || !c.keys[8] || keys.conflict[8], visible = true, mode = false,
         done = false;
    auto rt = make_unique<Runtime>();
    rt->target = h;
    rt->cap.source = source;
    rt->configure(c);
    rt->start();
    Simulation sim;
    Calibration cal;
    Config saved = c;
    double saveAt = 0;
    timeBeginPeriod(1);
    while (!done) {
        if (WaitForSingleObject(parent, 0) != WAIT_TIMEOUT ||
            InterlockedCompareExchange(&panel.data->exit, 0, 0))
            break;
        if (InterlockedExchange(&panel.data->show, 0))
            open = visible = true;
        if (InterlockedExchange(&panel.data->simulate, 0)) {
            mode = !mode;
            open = visible = true;
        }
        if (auto ms = InterlockedExchange(&panel.data->marginMs, 0))
            c.margin = clamp(ms, 400L, 1200L) / 1000.f;
        double frame = clockSec();
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                done = true;
                break;
            }
            if (msg.message == WM_HOTKEY) {
                int i = int(msg.wParam) - 1;
                if (i < 6 && i >= 0) {
                    Cue k[] = {Plant, Full, Short, Toggle, Clear, Reset};
                    if (mode)
                        sim.insert(k[i]);
                    else {
                        if (!rt->manual.push({clockSec(), k[i]}))
                            rt->lost = true;
                        rt->wake.notify_one();
                    }
                }
                if (i == 6)
                    c.locked = !c.locked;
                if (i == 7)
                    visible = !visible;
                if (i == 8) {
                    open = !open;
                    visible = true;
                }
                if (i == 9) {
                    mode = !mode;
                    open = visible = true;
                }
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (done)
            break;
        State s;
        {
            lock_guard l(rt->snapshot);
            s = rt->state;
        }
        double now = clockSec();
        if (mode) {
            sim.run(now, c);
            s = sim.line.s;
            now = sim.time;
        } else
            sim.prev = 0;
        auto view = s.view(now, c);
        hudHeight = view.height();
        unlocked = !c.locked;
        DWORD desired = style | (!open && c.locked ? WS_EX_TRANSPARENT : 0);
        if (DWORD(GetWindowLongPtrW(h, GWL_EXSTYLE)) != desired)
            SetWindowLongPtrW(h, GWL_EXSTYLE, desired);
        RECT rect;
        GetWindowRect(h, &rect);
        c.x = rect.left;
        c.y = rect.top;
        MONITORINFO mon{sizeof(mon)};
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mon);
        auto work = mon.rcWork;
        zoom = min(c.scale * GetDpiForWindow(h) / 96.f, (work.right - work.left) / 450.f);
        int width = int(450 * zoom),
            height = min(int((open ? 700 : hudHeight) * zoom), int(work.bottom - work.top));
        int x = clamp(c.x, int(work.left), int(work.right) - width),
            y = clamp(c.y, int(work.top), int(work.bottom) - height);
        if (width != rect.right - rect.left || height != rect.bottom - rect.top || x != c.x ||
            y != c.y)
            SetWindowPos(h, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE);
        if (bool(IsWindowVisible(h)) != visible)
            ShowWindow(h, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
        SetLayeredWindowAttributes(h, 0, BYTE(c.opacity * 255), LWA_ALPHA);
        if (g_ResizeWidth && g_ResizeHeight) {
            CleanupRenderTarget();
            if (FAILED(g_pSwapChain->ResizeBuffers(0, g_ResizeWidth, g_ResizeHeight,
                                                   DXGI_FORMAT_UNKNOWN, 0)))
                break;
            g_ResizeWidth = g_ResizeHeight = 0;
            CreateRenderTarget();
        }
        auto report = rt->cap.snapshot();
        report.sim = mode;
        report.margin = c.margin;
        report.confidence = s.confidence;
        snprintf(report.badge, sizeof report.badge, "%s", view.badge.c_str());
        panel.exchange(report, true);
        if (visible) {
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            io.FontGlobalScale = zoom * 16 / 26;
            ui::GetStyle() = base;
            ui::GetStyle().ScaleAllSizes(zoom);
            ui::NewFrame();
            auto panel = [&](const char *title, float top, float bottom) {
                ui::SetNextWindowPos({0, top});
                ui::SetNextWindowSize({float(width), bottom - top});
                ui::Begin(title, nullptr,
                          ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                              ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            };
            panel("Spike", 0, hudHeight * zoom);
            hud(s, view, now, c, zoom, mode, rt->cap.online);
            ui::End();
            if (open) {
                panel("Settings", hudHeight * zoom, height);
                drawer(c, *rt, sim, mode, open, keys, cal, s);
                ui::End();
            }
            ui::Render();
            float clear[4] = {0, 0, 0, 1};
            g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
            g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear);
            ImGui_ImplDX11_RenderDrawData(ui::GetDrawData());
            g_pSwapChain->Present(0, 0);
        }
        if (memcmp(&saved, &c, sizeof c)) {
            rt->configure(c);
            saved = c;
            saveAt = frame + .35;
        }
        if (saveAt && frame >= saveAt) {
            persist(c, true);
            saveAt = 0;
        }
        double interval = visible && (open || mode || (s.start >= 0 && s.fuse < 0) || s.fuse > now)
                              ? 1. / c.fps
                              : .25;
        DWORD wait = DWORD(max(1., ceil((interval - clockSec() + frame) * 1000)));
        MsgWaitForMultipleObjectsEx(0, nullptr, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
    persist(c, true);
    rt.reset();
    CloseHandle(parent);
    timeEndPeriod(1);
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(h);
    CoUninitialize();
    return 0;
}
