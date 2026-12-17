#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include "../src/panel_link.h"
#include "../src/wire.h"
#include <iostream>

// Send only the tracker's own simulated commands, scoped to this test child.
// Compare relative sizes to work with desktop scaling on the Windows runners.
static bool checkLayout(DWORD pid, spike_panel::Link& link, int tap) {
    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr, window, L"SpikeAudio", nullptr))) {
        DWORD owner = 0;
        GetWindowThreadProcessId(window, &owner);
        if (owner == pid) break;
    }
    if (!window) return false;
    auto height = [&]() {
        RECT r{};
        GetClientRect(window, &r);
        return r.bottom - r.top;
    };
    auto command = [&](int id, auto observed) {
        if (!PostMessageW(window, WM_HOTKEY, id, 0)) return false;
        const double deadline = clockSec() + 3;
        spike_panel::Stats stats{};
        do {
            Sleep(15);
            link.exchange(stats, false);
            if (observed(height(), stats)) return true;
        } while (clockSec() < deadline);
        std::cerr << "HUD command " << id << " height " << height() << " state " << stats.badge << '\n';
        return false;
    };
    // Simulation always opens the settings drawer. Close it before measuring.
    const auto expanded = height();
    if (!command(9, [&](LONG h, const auto&) { return h > 0 && h < expanded; })) return false;
    const auto compact = height();
    if (!command(tap, [&](LONG h, const auto& stats) {
        return h > 2 * compact && std::string(stats.badge) == "DEFUSING";
    })) return false;
    return command(5, [&](LONG h, const auto&) { return h == compact; });
}

int main(int argc, char** argv) {
    using namespace spike_wire;
    WSADATA wsa{};
    spike_panel::Link link;
    const DWORD pid = GetCurrentProcessId();
    if (argc != 2 || WSAStartup(MAKEWORD(2, 2), &wsa) || !link.open(pid, true))
        return 1;
    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) return 2;
    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    dest.sin_port = htons(port);
    for (int cycle = 0; cycle < 2; ++cycle) {
        *link.data = {};
        std::string command = std::string("\"") + argv[1] + "\" " + std::to_string(pid) + " 127.0.0.1";
        STARTUPINFOA si{sizeof(si)};
        PROCESS_INFORMATION child{};
        if (!CreateProcessA(argv[1], command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &child))
            return 3;
        CloseHandle(child.hThread);
        InterlockedExchange(&link.data->simulate, 1);
        InterlockedExchange(&link.data->marginMs, 850);
        spike_panel::Stats report{};
        Packet p;
        p.session = cycle + 1;
        bool ok = false;
        const double deadline = clockSec() + 15;
        while (clockSec() < deadline && WaitForSingleObject(child.hProcess, 10) == WAIT_TIMEOUT) {
            Block block{clockSec() - .005};
            block.x[10] = .25f;
            ++p.sequence;
            p.encode(block, clockSec());
            sendto(sock, reinterpret_cast<const char*>(&p), sizeof(p), 0,
                   reinterpret_cast<sockaddr*>(&dest), sizeof(dest));
            link.exchange(report, false);
            if (report.error) break;
            if (report.online && report.packets >= 3 && report.wave[10] > .24f &&
                report.sim && abs(report.margin - .85f) < .001f) {
                ok = checkLayout(child.dwProcessId, link, cycle == 0 ? 2 : 3);
                break;
            }
        }
        InterlockedExchange(&link.data->exit, 1);
        const auto stopped = WaitForSingleObject(child.hProcess, 5000);
        DWORD code = 0;
        GetExitCodeProcess(child.hProcess, &code);
        CloseHandle(child.hProcess);
        if (!ok || stopped != WAIT_OBJECT_0 || code) {
            std::cerr << "cycle " << cycle << " exit " << code << " socket " << report.error
                      << " packets " << report.packets << " simulation " << report.sim << '\n';
            return 4;
        }
    }
    closesocket(sock);
    WSACleanup();
}
