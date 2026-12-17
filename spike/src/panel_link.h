#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
// Local UI telemetry only. Never block a render loop on the other process.
namespace spike_panel {
struct Stats {
    float wave[240]{}, age = 0, rtt = 0, confidence = 0, margin = .75f;
    uint64_t packets = 0, lost = 0, late = 0;
    bool online = false, synced = false, sim = false;
    int error = 0;
    char badge[32]{};
};
struct Shared {
    volatile LONG busy = 0, show = 0, exit = 0, simulate = 0, marginMs = 0;
    Stats stats;
};
struct Link {
    HANDLE mapping = nullptr;
    Shared *data = nullptr;
    Link() = default;
    Link(const Link &) = delete;
    bool open(DWORD pid, bool create) {
        std::wstring name = L"Local\\SpikePanel_" + std::to_wstring(pid);
        mapping = create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                              sizeof(Shared), name.c_str())
                         : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
        if (!mapping)
            return false;
        data = static_cast<Shared *>(
            MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
        return data != nullptr;
    }
    ~Link() {
        if (data)
            UnmapViewOfFile(data);
        if (mapping)
            CloseHandle(mapping);
    }
    void exchange(Stats &value, bool publish) {
        if (!data || InterlockedCompareExchange(&data->busy, 1, 0))
            return;
        if (publish)
            data->stats = value;
        else
            value = data->stats;
        InterlockedExchange(&data->busy, 0);
    }
};
} // namespace spike_panel
