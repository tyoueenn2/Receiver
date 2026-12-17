#pragma once
#include "wire.h"
#include "panel_link.h"
#include <semaphore>
struct Capture {
    Ring<Block, 128> ring;
    counting_semaphore<128> ready{0};
    atomic<bool> online{}, gap{}, quit{};
    string source;
    mutex guard;
    spike_panel::Stats stats;
    atomic<int> error{};
    spike_panel::Stats snapshot() {
        lock_guard lock(guard);
        auto result = stats;
        result.error = error;
        result.online = online;
        return result;
    }
    void run() {
        WSADATA wsa{};
        if (int err = WSAStartup(MAKEWORD(2, 2), &wsa)) {
            error = err;
            return;
        }
        SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock == INVALID_SOCKET)
            error = WSAGetLastError();
        else {
            listenAudio(sock);
            closesocket(sock);
        }
        WSACleanup();
    }
    void listenAudio(SOCKET sock) {
        using namespace spike_wire;
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(port);
        in_addr allowed{};
        if (InetPtonA(AF_INET, source.c_str(), &allowed) != 1 || !allowed.s_addr) {
            error = WSAEINVAL;
            return;
        }
        DWORD timeout = 50;
        if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (char *)&timeout, sizeof timeout) ||
            bind(sock, (sockaddr *)&local, sizeof local)) {
            error = WSAGetLastError();
            return;
        }
        Stream stream;
        double last = 0, probe = 0;
        uint16_t peerPort = 0;
        while (!quit) {
            Packet p;
            sockaddr_in peer{};
            int size = sizeof peer;
            int n = recvfrom(sock, (char *)&p, sizeof p, 0, (sockaddr *)&peer, &size);
            double now = clockSec();
            if (online && now - last > .5) {
                online = false;
                gap = true;
            }
            if (n < 0) {
                int e = WSAGetLastError();
                if (e != WSAETIMEDOUT && e != WSAECONNRESET && e != WSAEMSGSIZE) {
                    error = e;
                    return;
                }
                continue;
            }
            if (peer.sin_addr.s_addr != allowed.s_addr)
                continue;
            if (p.valid(n, pong) && peer.sin_port == peerPort) {
                stream.sync(p, now);
                continue;
            }
            if (!p.valid(n, pcm))
                continue;
            if (online && (peer.sin_port != peerPort || stream.session != p.session))
                continue;
            bool missing = false;
            Block b;
            if (!stream.decode(p, now, b, missing)) {
                if (missing)
                    gap = true;
                continue;
            }
            if (missing)
                gap = true;
            last = now;
            online = true;
            peerPort = peer.sin_port;
            if (now >= probe) {
                Packet q;
                q.kind = ping;
                q.session = p.session;
                q.origin = stream.pending = uint64_t(now * 1e6);
                sendto(sock, (char *)&q, header, 0, (sockaddr *)&peer, sizeof peer);
                probe = now + (stream.syncTime ? 1. : .2);
            }
            if (ring.push(b))
                ready.release();
            else
                gap = true;
            unique_lock lock(guard, try_to_lock);
            if (lock) {
                stats.synced = stream.syncTime && now - stream.syncTime < 6;
                stats.age = 1000 * stream.age;
                stats.rtt = 1000 * stream.rtt;
                stats.packets = stream.received;
                stats.lost = stream.missed;
                stats.late = stream.reordered;
                copy(b.x.begin(), b.x.end(), stats.wave);
            }
        }
    }
};
