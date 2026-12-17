#include "../src/wire.h"
#include "../src/detectors.h"
#include <iostream>
#include <stdexcept>
#ifndef _WIN32
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
using namespace spike_wire;
#define check(ok)                                                                                  \
    if (!(ok))                                                                                     \
        throw runtime_error("Failed " #ok);

int main(int argc, char **argv) {
    Packet p;
    p.session = 1;
    p.sequence = 0xffffffff;
    Block in{100}, out;
    in.x[2] = -.22;
    p.encode(in, 100.008);
    check(p.valid(520, pcm) && !p.valid(519, pcm) && !p.valid(520, pong));
    Stream s;
    bool gap = false;
    check(s.decode(p, 10.01, out, gap) && !gap && abs(out.x[2] + .22) < .00004);
    check(!s.decode(p, 10.01, out, gap) && s.reordered == 1);
    Packet response;
    response.session = 1;
    response.kind = pong;
    response.origin = s.pending = 10020000;
    response.remote = 100021000;
    check(response.valid(header, pong) && s.sync(response, 10.022) && abs(s.offset + 90) < 1e-6);
    check(!s.sync(response, 10.023));
    p.sequence = 0;
    check(s.decode(p, 10.024, out, gap) && !gap && abs(out.t - 10) < 1e-6);
    p.sequence = 2;
    check(s.decode(p, 10.029, out, gap) && gap && s.missed == 1);
    p.sequence = 1;
    check(!s.decode(p, 10.03, out, gap));
    p.session = 42;
    gap = false;
    check(s.decode(p, 10.03, out, gap) && gap && s.received == 1);
    p.remote = p.origin - 1;
    check(!s.decode(p, 10.03, out, gap));
    cout << "Packet, offset, session, sequence wrap and loss checks passed\n";
#ifndef _WIN32
    if (argc != 2)
        return 0;
    int rx = socket(AF_INET, SOCK_DGRAM, 0), tx = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof addr;
    check(bind(rx, (sockaddr *)&addr, len) == 0 && getsockname(rx, (sockaddr *)&addr, &len) == 0);
    auto refs = loadBank();
    Config cfg;
    for (auto [file, k, at] :
         vector<tuple<string, Cue, double>>{{"full", Full, .24},
                                            {"half", Short, .7},
                                            {"defuse_start_1", Full, .32},
                                            {"defuse_start_2", Short, .11},
                                            {"valorant_spike_plant_full", Plant, 4.44}}) {
        auto v = loadWav(fs::path(argv[1]) / (file + ".wav"));
        Detector d;
        Stream stream;
        uint32_t n = 0;
        int hits = 0;
        for (size_t i = 0; i + 240 <= v.size(); i += 240) {
            Block input{50 + i / 48000.}, result;
            copy_n(v.data() + i, 240, input.x.begin());
            Packet packet, received;
            packet.session = 123;
            packet.sequence = n++;
            packet.encode(input, input.t + .01);
            check(sendto(tx, &packet, sizeof packet, 0, (sockaddr *)&addr, len) == sizeof packet);
            auto size = recv(rx, &received, sizeof received, 0);
            bool loss = false;
            check(received.valid(size, pcm) &&
                  stream.decode(received, input.t + 100.01, result, loss) && !loss);
            d.process(result, refs, cfg, [&](Event e) {
                if (e.cue == Pulse || e.cue == Boom)
                    return;
                check(e.cue == k && abs(e.t - 150 - at) < .04);
                hits++;
            });
        }
        check(hits == 1 && n == stream.received);
        cout << file << " " << n << " datagrams, detected " << names[k] << "\n";
    }
    close(rx);
    close(tx);
#endif
}
