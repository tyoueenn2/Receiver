#include "receiver/app.hpp"
#include "receiver/remote_shortcuts.hpp"
#include <cstdlib>
#include <iostream>
#include <thread>

using namespace remote_shortcuts;
namespace {
void require(bool condition, const char* detail) {
    if (condition) return;
    std::cerr << detail << '\n';
    std::exit(1);
}
uint16_t free_port() {
    lan_discovery::Socket reservation(0, "127.0.0.1");
    return reservation.port();
}
}
int main() {
    // Keep all sockets on loopback and use simulated inference, never physical mouse output.
    receiver::Settings settings;
    settings.bind_ip = settings.sender_ip = settings.pi_ip = "127.0.0.1";
    settings.frame_port = free_port();
    lan_discovery::Socket pi_sink(0, "127.0.0.1");
    settings.pi_port = pi_sink.port();
    receiver::App app;
    app.start(settings, true);
    const Key key{};
    Server server(key, "127.0.0.1", 0);
    Client client(key, "127.0.0.1", server.bound_port());
    auto pump = [&] {
        client.poll();
        server.poll([&](Action action, Time expiry) {
            auto deadline = std::chrono::duration_cast<std::chrono::nanoseconds>(
                expiry.time_since_epoch()).count();
            switch (action) {
            case Action::arm:
                return app.arm(true, deadline) ? Outcome::applied : Outcome::blocked;
            case Action::disarm:
                app.arm(false);
                break;
            case Action::goodbye:
                app.end_shortcut_arm();
                break;
            default:
                app.renew_shortcut_arm(deadline);
                break;
            }
            return Outcome::applied;
        }, [&] {
            return StateSnapshot{uint8_t(app.status().armed ? armed : 0), 0};
        }, [&] { app.end_shortcut_arm(); });
        client.poll();
    };
    auto until = [&](auto predicate) {
        const auto deadline = Clock::now() + 600ms;
        do {
            pump();
            if (predicate()) return true;
            std::this_thread::sleep_for(5ms);
        } while (Clock::now() < deadline);
        return false;
    };
    require(!app.status().armed, "app starts disarmed");
    require(until([&] { return client.connected(); }), "Sender and Receiver pair");
    require(client.trigger(Action::arm), "explicit arm sent");
    require(until([&] { return client.result().has_value(); }) &&
        client.result()->outcome == Outcome::applied && app.status().armed,
        "authenticated command arms the simulated Receiver App");
    const auto sustain = Clock::now() + lease_time + 40ms;
    while (Clock::now() < sustain) {
        pump();
        std::this_thread::sleep_for(5ms);
    }
    require(app.status().armed, "authenticated pings renew a remotely armed app");
    require(client.trigger(Action::disarm), "explicit disarm sent");
    require(until([&] { return client.result().has_value(); }) && !app.status().armed,
        "disarm ACK follows Disarm in the simulated Receiver App");
    require(client.trigger(Action::arm), "fresh explicit arm sent");
    require(until([&] { return client.result().has_value(); }) && app.status().armed,
        "Receiver can be explicitly armed again");
    const auto fail_safe = Clock::now() + lease_time + 160ms;
    while (app.status().armed && Clock::now() < fail_safe)
        std::this_thread::sleep_for(5ms); // Simulate a stalled GUI/control transport.
    require(!app.status().armed, "core disarms even if the GUI and network callback stop running");
    require(until([&] { return client.connected(); }) && !app.status().armed,
        "reconnect does not restore remote arm");
    app.stop();
}
