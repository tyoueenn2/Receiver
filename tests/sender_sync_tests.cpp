#include "receiver/app.hpp"
#include "receiver/stream_rate.hpp"
#include "receiver/receiver_stats_wire.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>

using namespace receiver;
namespace {
template <class F> void until(const App& app, const std::string& waiting_for, F predicate, int ms = 3000) {
    const auto deadline = now_ns() + int64_t(ms) * 1'000'000;
    while (!predicate()) {
        if (now_ns() > deadline) {
            const auto error = app.stats().error;
            if (!error.empty())
                throw std::runtime_error("Receiver failed while waiting for " + waiting_for + ": " + error);
            throw std::runtime_error("Sender synchronization timed out waiting for " + waiting_for);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}
class FakeBackend : public Backend {
    int size_;
    std::array<float, 5> output_{80, 80, 20, 20, .9f};

  public:
    explicit FakeBackend(int size) : size_(size) {}
    Inference run(const Frame&) override {
        return {output_, 1, 1, 0, .1};
    }
    std::string description() const override {
        return "Sender sync test";
    }
    std::vector<std::string> class_names() const override {
        return {"object"};
    }
    int input_size() const override {
        return size_;
    }
};

// Independent control peer: decode UVN1's bytes and send frames using the
// requested shape. Clock service also proves negotiation shares the owned socket.
class Peer {
    Address target_;
    int64_t last_hello_ = 0, last_frame_ = 0;
    uint32_t sequence_ = 0;
    uint16_t size_ = 0;

  public:
    UdpSocket socket{"127.0.0.1", 0};
    uint64_t session = 0x0102030405060708ull;
    std::vector<uint16_t> requests;
    int rate = -1, format = 0;
    bool allow_formats = false;
    bool acknowledge_rate = false;
    bool extended = false;
    bool frames = false;
    uint64_t stats_token = 0;
    std::optional<receiver_stats_wire::Sample> stats;
    explicit Peer(int port) : target_(address("127.0.0.1", port)) {}
    void query_stats() {
        stats.reset();
        const auto query = receiver_stats_wire::encode(receiver_stats_wire::Query{session, ++stats_token});
        CHECK(socket.send(query, target_));
    }
    void poll(bool heartbeat = true) {
        auto now = now_ns();
        if (heartbeat && now - last_hello_ >= 20'000'000) {
            std::array<uint8_t, 16> hello{};
            std::memcpy(hello.data(), "UVH1", 4);
            put64(hello.data() + 8, session);
            CHECK(socket.send(hello, target_));
            last_hello_ = now;
        }
        std::array<uint8_t, 256> packet{};
        Address from{};
        for (int i = 0; i < 64; ++i) {
            int n = socket.receive(packet, from, 0);
            if (n <= 0)
                break;
            CHECK(from == target_);
            if (n == int(receiver_stats_wire::reply_size)) {
                stats = receiver_stats_wire::parse_sample(Bytes(packet.data(), size_t(n)), {session, stats_token});
                continue;
            }
            if (n == int(stream_rate::packet_size)) {
                const auto request = stream_rate::decode(Bytes(packet.data(), size_t(n)), session);
                CHECK(request.has_value());
                rate = request->fps;
                format = request->format;
                if (acknowledge_rate)
                    CHECK(socket.send(stream_rate::encode(*request, true), target_));
                continue;
            }
            if (n == 16 && !std::memcmp(packet.data(), "UVT1", 4)) {
                if (be64(packet.data() + 8) == session) {
                    CHECK(be32(packet.data() + 4) == 0x01030000u);
                    extended = true;
                    if (allow_formats) {
                        std::memcpy(packet.data(), "UVFA", 4);
                        CHECK(socket.send(Bytes(packet.data(), 16), target_));
                    }
                }
                continue;
            }
            if (n != 24 || be64(packet.data() + 8) != session)
                continue;
            if (!std::memcmp(packet.data(), "UVC1", 4)) {
                std::array<uint8_t, 40> reply{};
                std::memcpy(reply.data(), "UVS1", 4);
                put64(reply.data() + 8, session);
                put64(reply.data() + 16, be64(packet.data() + 16));
                put64(reply.data() + 24, uint64_t(now_ns()));
                put64(reply.data() + 32, uint64_t(now_ns()));
                CHECK(socket.send(reply, target_));
            } else if (!std::memcmp(packet.data(), "UVN1", 4)) {
                CHECK(packet[4] == 1 && packet[5] == 2 && be16(packet.data() + 6) == 0);
                CHECK(be32(packet.data() + 20) == 0);
                size_ = be16(packet.data() + 16);
                CHECK(size_ >= 1 && size_ <= 1024 && be16(packet.data() + 18) == size_);
                requests.push_back(size_);
            }
        }
        if (frames && size_ && now - last_frame_ >= 25'000'000) {
            send_frame(size_);
            last_frame_ = now;
        }
    }
    uint32_t send_frame(uint16_t size, bool reversed = false, bool partial = false) {
        FrameHeader h;
        h.session = session;
        h.sequence = sequence_++;
        h.capture_ns = now_ns();
        h.width = h.height = size;
        h.format = 2;
        h.bytes = uint32_t(size) * size * 4;
        h.stride = 1352;
        h.count = uint16_t((h.bytes + h.stride - 1) / h.stride);
        for (uint16_t fragment = 0; fragment < (partial ? 1 : h.count); ++fragment) {
            h.index = reversed ? uint16_t(h.count - 1 - fragment) : fragment;
            h.offset = uint32_t(h.index) * h.stride;
            auto header = encode_frame(h);
            std::vector<uint8_t> data(header.begin(), header.end());
            data.resize(48 + std::min<uint32_t>(h.stride, h.bytes - h.offset),
                        uint8_t((h.offset / h.stride) % 256));
            CHECK(socket.send(data, target_));
        }
        return h.sequence;
    }
    void malformed_burst() {
        std::array<uint8_t, 2600> oversized{};
        std::array<uint8_t, 48> invalid{'U', 'V', 'F', '1'};
        CHECK(socket.send(oversized, target_));
        for (size_t i = 0; i < 80; ++i)
            CHECK(socket.send(invalid, target_));
    }
    void pump_for(int ms, bool heartbeat = true) {
        const auto deadline = now_ns() + int64_t(ms) * 1'000'000;
        while (now_ns() < deadline) {
            poll(heartbeat);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    void expect(const App& app, uint16_t size, const std::string& phase) {
        until(app, std::to_string(size) + "px resolution " + phase, [&] {
            poll();
            return !requests.empty() && requests.back() == size;
        });
    }
};

void protocol_vectors() {
    constexpr std::array<uint8_t, 24> expected{
        'U', 'V', 'N', '1', 1, 2, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8,
        0x02, 0x80, 0x01, 0x40, 0, 0, 0, 0};
    CHECK(encode_resolution_request(0x0102030405060708ull, 640, 320) == expected);
    test::rejects([] { encode_resolution_request(0, 320, 320); });
    test::rejects([] { encode_resolution_request(1, 0, 320); });
    test::rejects([] { encode_resolution_request(1, 320, 1025); });
    constexpr std::array<uint8_t, 32> rate{
        'U', 'V', 'T', '1', 1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8,
        0, 0, 0, 0, 0, 0, 0, 42, 0, 120, 0, 0, 0, 0, 0, 0};
    CHECK((stream_rate::encode({0x0102030405060708ull, 42, 120}) == rate));
    auto trial = rate;
    trial[4] = 2;
    trial[5] = 4;
    const auto request = stream_rate::decode(trial, 0x0102030405060708ull);
    CHECK(request && request->format == 4 && stream_rate::encode(*request) == trial);
    trial[5] = 0;
    CHECK(!stream_rate::decode(trial, 0x0102030405060708ull));
}

void receive_datagrams(UdpSocket& receive_socket, const Address& target) {
    UdpSocket transmit_socket("127.0.0.1", 0);
    const std::array<uint8_t, 8> oversized{};
    const std::array<uint8_t, 4> valid{3, 1, 4, 2};
    std::array<uint8_t, 4> buffer{};
    Address from{};
    CHECK(receive_socket.receive(buffer, from, 0) == 0 && from == Address{});
    CHECK(transmit_socket.send(oversized, target));
    CHECK(transmit_socket.send(valid, target));
    CHECK(receive_socket.receive(buffer, from, 100) == 0 && from == Address{});
    CHECK(receive_socket.receive(buffer, from, 100) == int(valid.size()) && buffer == valid);
    CHECK(from.ip == target.ip && from.port != 0);
    CHECK(receive_socket.receive(buffer, from, 0) == 0);
}

std::unique_ptr<UdpSocket> bind_test_endpoints(Settings& s) {
    // Keep Receiver and Pi ports below the ephemeral range and absorb Pi datagrams
    // so Windows does not report asynchronous errors from an unopened UDP port.
    std::unique_ptr<UdpSocket> pi_sink;
    for (int attempt = 0; attempt < 100 && !pi_sink; ++attempt) {
        const int port = 12000 + int(random_id() % 18000);
        try {
            UdpSocket receiver_probe(s.bind_ip, port);
            pi_sink = std::make_unique<UdpSocket>(s.pi_ip, port + 1);
            s.frame_port = port;
            s.pi_port = port + 1;
        } catch (const std::runtime_error&) {
            // Probe another pair if either port is occupied or reserved.
        }
    }
    if (!pi_sink)
        throw std::runtime_error("No available loopback ports for sender synchronization");
    return pi_sink;
}

void capture_and_report_stats() {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("receiver capture " + std::to_string(random_id()));
    struct Cleanup {
        fs::path root;
        ~Cleanup() { std::error_code ignored; fs::remove_all(root, ignored); }
    } cleanup{root};
    Settings s;
    s.model = "test.pt";
    s.input_size = 96;
    s.bind_ip = s.sender_ip = s.pi_ip = "127.0.0.1";
    s.max_age_ms = 100;
    s.collection.directory = root.string();
    auto pi_sink = bind_test_endpoints(s);
    Peer peer(s.frame_port);
    peer.frames = true;
    App app([](const Settings& profile, const BackendProgress&, const BackendCancel&) {
        return std::make_unique<FakeBackend>(profile.input_size);
    });
    app.start(s);
    until(app, "live detections", [&] { peer.poll(); return app.status().detection_frames >= 4; });
    CHECK(!app.capture_frame() && app.instant_replay().empty() && !fs::exists(root));

    peer.query_stats();
    until(app, "Receiver stats", [&] { peer.poll(); return peer.stats.has_value(); });
    CHECK(peer.stats->completed >= 4 && peer.stats->width == 96 && peer.stats->height == 96);
    CHECK(peer.stats->flags & receiver_stats_wire::model_ready);
    CHECK(peer.stats->inference_p95_us != receiver_stats_wire::unavailable);
    peer.pump_for(350);
    peer.query_stats();
    until(app, "live Receiver rates", [&] { peer.poll(); return peer.stats.has_value(); });
    CHECK(peer.stats->video_mfps && peer.stats->detection_mfps);

    auto changed = app.settings();
    changed.collection.enabled = changed.collection.auto_label = true;
    changed.collection.mode = CollectionMode::hotkey;
    app.configure(changed);
    peer.pump_for(150);
    CHECK(!fs::exists(root));
    CHECK(app.capture_frame());
    until(app, "a hotkey capture", [&] { peer.poll(); return app.status().collected_frames == 1; });
    peer.pump_for(200);
    CHECK(app.status().collected_frames == 1 && fs::is_directory(root / "labels"));

    changed.collection.mode = CollectionMode::replay;
    app.configure(changed);
    until(app, "replay frames", [&] { peer.poll(); return app.status().replay_frames >= 5; });
    const auto clip = app.instant_replay();
    CHECK(clip.size() >= 5 && !app.capture_frame());
    for (const auto& p : clip) {
        CHECK(p.frame->pixels.size() == p.frame->header.bytes && !p.frame->cuda_pinned());
        CHECK(p.detections.size() == 1);
    }
    CHECK(clip.front().frame->complete_ns < clip.back().frame->complete_ns);
    CHECK(app.status().collected_frames == 1);
    changed.collection.mode = CollectionMode::manual;
    app.configure(changed);
    peer.pump_for(180);
    CHECK(app.status().replay_frames == 0 && !app.status().capture_recording);
    CHECK(app.start_capture_clip());
    until(app, "on-demand recording", [&] { peer.poll(); return app.status().replay_frames >= 3; });
    CHECK(app.status().capture_recording && app.finish_capture_clip().size() >= 3);
    peer.pump_for(180);
    CHECK(app.status().replay_frames == 0 && !app.status().capture_recording);
    CHECK(app.status().collected_frames == 1);
    changed.collection.enabled = false;
    app.configure(changed);
    CHECK(app.instant_replay().empty() && app.status().replay_frames == 0);
    app.stop();
}

void synchronization() {
    Settings s;
    s.model = "initial.pt";
    s.bind_ip = s.sender_ip = s.pi_ip = "127.0.0.1";
    auto pi_sink = bind_test_endpoints(s);
    receive_datagrams(*pi_sink, address(s.pi_ip, s.pi_port));
    s.preview = true;
    s.max_age_ms = 250;
    Peer peer(s.frame_port);
    std::atomic<bool> initial_allowed{false}, replacement_allowed{false};
    App app([&](const Settings& s, const BackendProgress&, const BackendCancel& cancel) {
        while ((s.model == "initial.pt" && !initial_allowed) ||
               (s.model == "replacement.pt" && !replacement_allowed)) {
            if (cancel())
                throw std::runtime_error("Cancelled");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (s.model == "broken.pt")
            throw std::runtime_error("Bad checkpoint");
        return std::make_unique<FakeBackend>(s.model == "replacement.pt" ? 320 : 160);
    });
    app.start(s);
    peer.pump_for(100);
    CHECK(peer.requests.empty()); // Model loading must not publish a guessed profile size.
    initial_allowed = true;
    peer.expect(app, 160, "after initial load");
    until(app, "a repeated initial resolution request", [&] {
        peer.poll();
        return peer.requests.size() >= 2;
    }); // First request can be lost.
    CHECK(peer.extended);
    CHECK(std::all_of(peer.requests.begin(), peer.requests.end(), [](auto size) { return size == 160; }));
    peer.frames = true;
    until(app, "a synchronized 160px preview", [&] {
        peer.poll();
        auto preview = app.preview();
        return app.stats().synchronized && app.stats().inferred && preview.frame &&
               preview.frame->header.width == 160 && preview.frame->header.format == 2;
    });

    until(app, "capture and output timing", [&] {
        peer.poll();
        const auto age = app.stats().prediction_age;
        return age.inference_ms > 0 && age.pipeline_ms >= age.inference_ms;
    });
    CHECK(!app.stats().armed && !app.stats().sent);

    // Collect live timing without preview or output, then exercise the full
    // benchmark and the asynchronous model reload after an individual Apply.
    s = app.settings();
    s.preview = false;
    app.configure(s);
    const auto before = app.stats().inferred;
    until(app, "disarmed benchmark timing samples", [&] {
        peer.poll();
        return app.stats().inferred >= before + 32;
    });
    CHECK(!app.preview().frame);
    app.benchmark(PerformanceGoal::fastest);
    until(app, "setup benchmark completion", [&] {
        peer.poll();
        return !app.stats().benchmarking;
    }, 10000);
    const auto report = app.stats().benchmark;
    CHECK(report.recommended_size == 160 && report.prediction.frames >= 16);
    CHECK(!app.stats().armed && !app.stats().sent);
    s = app.settings();
    apply_recommendation(s, report, Recommendation::resolution);
    app.configure(s);
    until(app, "recommended resolution reload", [&] {
        peer.poll();
        return !app.stats().model_loading;
    });
    CHECK(!app.settings().auto_size && app.stats().benchmark.recommended_size == 160);
    s = app.settings();
    s.preview = true;
    s.model = "replacement.pt";
    s.input_size = 512;
    app.configure(s);
    peer.requests.clear();
    peer.pump_for(300);
    CHECK(!peer.requests.empty());
    CHECK(std::all_of(peer.requests.begin(), peer.requests.end(), [](auto size) { return size == 160; }));
    replacement_allowed = true;
    peer.expect(app, 320, "after replacement"); // The loaded backend's size wins over the requested 512.
    until(app, "a 320px preview", [&] {
        peer.poll();
        auto preview = app.preview();
        return preview.frame && preview.frame->header.width == 320;
    });

    s = app.settings();
    s.model = "broken.pt";
    s.input_size = 960;
    app.configure(s);
    until(app, "the replacement error", [&] { peer.poll(); return !app.stats().model_error.empty(); });
    peer.requests.clear();
    peer.expect(app, 320, "after rollback");
    CHECK(app.settings().input_size == 320 && !app.stats().armed);

    peer.frames = false;
    peer.pump_for(180, false);
    peer.requests.clear();
    peer.pump_for(300, false);
    CHECK(peer.requests.empty()); // Stop negotiating with an expired sender lease.
    peer.expect(app, 320, "after renewing the sender lease");
    ++peer.session;
    peer.requests.clear();
    peer.expect(app, 320, "for the new sender session"); // Same endpoint, fresh sender session.

    // A sender can retain its session across a source-port change. The second
    // negotiation crosses the lease boundary and requires subsequent heartbeats.
    Peer rebound(s.frame_port);
    rebound.session = peer.session;
    rebound.expect(app, 320, "after the sender port changed");
    until(app, "repeated resolution on the rebound port", [&] {
        rebound.poll();
        return rebound.requests.size() >= 2;
    });
    rebound.frames = true;
    until(app, "video after the sender port changed", [&] {
        rebound.poll();
        auto preview = app.preview();
        return preview.frame && preview.frame->header.session == rebound.session &&
               preview.frame->header.width == 320;
    });

    app.stop();
    s = app.settings();
    app.start(s);
    rebound.requests.clear();
    rebound.expect(app, 320, "after restarting Receiver"); // The sender is still running.
    s = app.settings();
    s.color.mode = 1;
    s.input_size = 64;
    app.configure(s);
    rebound.expect(app, 64, "in HSV-only mode");
    CHECK(app.stats().error.empty() && !app.stats().armed);
    app.stop();
}
void bounded_video_drain() {
    Settings s;
    s.bind_ip = s.sender_ip = s.pi_ip = "127.0.0.1";
    auto pi_sink = bind_test_endpoints(s);
    s.preview = true;
    s.max_age_ms = 250;
    App app([](const Settings&, const BackendProgress&, const BackendCancel&) {
        return std::make_unique<FakeBackend>(160);
    });
    app.start(s);
    Peer peer(s.frame_port);
    peer.expect(app, 160, "before packet bursts");
    peer.malformed_burst();
    const auto first = peer.send_frame(160, true);
    until(app, "a reordered frame", [&] {
        peer.poll();
        const auto preview = app.preview();
        return preview.frame && preview.frame->header.sequence == first;
    });
    auto preview = app.preview();
    for (size_t offset = 0; offset < preview.frame->header.bytes; ++offset)
        CHECK(preview.frame->pixels[offset] == uint8_t((offset / 1352) % 256));
    CHECK(app.stats().network.invalid > 0);

    peer.send_frame(160, false, true);
    // Sustained bursts during fragment expiry and clock housekeeping.
    const auto until_ns = now_ns() + 300'000'000;
    while (now_ns() < until_ns) {
        peer.malformed_burst();
        peer.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(app.stats().network.expired > 0 && app.stats().synchronized);

    ++peer.session;
    peer.requests.clear();
    peer.expect(app, 160, "after the session change");
    peer.malformed_burst();
    const auto older = peer.send_frame(160, false, true);
    const auto newer = peer.send_frame(160, true);
    CHECK(newer > older);
    until(app, "the newest frame of the replacement session", [&] {
        peer.poll();
        const auto latest = app.preview();
        return latest.frame && latest.frame->header.session == peer.session &&
               latest.frame->header.sequence == newer;
    });
    app.stop();
}

void recover_from_bind_failure() {
    Settings settings;
    settings.bind_ip = settings.sender_ip = settings.pi_ip = "127.0.0.1";
    auto pi_sink = bind_test_endpoints(settings);
    App app([](const Settings&, const BackendProgress&, const BackendCancel&) {
        return std::make_unique<FakeBackend>(160);
    });
    {
        UdpSocket busy(settings.bind_ip, settings.frame_port);
        app.start(settings);
        until(app, "a reported video bind failure", [&] {
            const auto stats = app.stats();
            return !stats.running && stats.error.find("Cannot bind UDP") != std::string::npos;
        });
        CHECK(!app.stats().armed && !app.preview().frame);
    }
    app.start(settings);
    Peer peer(settings.frame_port);
    peer.expect(app, 160, "after the occupied port was released");
    CHECK(app.stats().running && app.stats().error.empty());
    app.stop();
}

void live_tuning() {
    test::TempDirectory fixtures;
    Settings s;
    const auto model = fixtures.path / "model.onnx";
    test::write(model, test::onnx({1, 3, 64, 64}));
    s.model = model.string();
    s.bind_ip = s.sender_ip = s.pi_ip = "127.0.0.1";
    s.max_age_ms = 250;
    s.sender_fps = 90;
    auto pi_sink = bind_test_endpoints(s);
    App app([](const Settings&, const BackendProgress&, const BackendCancel&) {
        return std::make_unique<FakeBackend>(64);
    });
    Peer peer(s.frame_port);
    peer.frames = true;
    peer.acknowledge_rate = true;
    app.start(s);
    until(app, "a saved cap and synchronized detections", [&] {
        peer.poll();
        const auto status = app.status();
        return peer.rate == 90 && status.synchronized && status.detection_frames > 1;
    });
    app.tune_live_stream();
    until(app, "a completed live tuning sweep", [&] {
        peer.poll();
        CHECK(!app.status().armed);
        return !app.status().stream_report.running;
    }, 18000);
    const auto report = app.status().stream_report;
    CHECK(report.samples.size() == 4 && report.recommended_cap.has_value());
    CHECK(report.samples.front().cap == 90 && report.samples.front().video_fps > 0);
    for (const auto& row : report.samples)
        CHECK(row.p95_ms.has_value() && row.detection_fps > 0);
    until(app, "restoring the saved cap", [&] { peer.poll(); return peer.rate == 90; });

    app.tune_live_stream();
    app.cancel_benchmark();
    CHECK(!app.status().benchmarking && !app.status().stream_report.recommended_cap);
    auto config = app.settings();
    config.sender_fps = *report.recommended_cap == 240 ? 120 : 240;
    app.configure(config);
    until(app, "applying a different cap", [&] { peer.poll(); return peer.rate == config.sender_fps; });

    // An ordinary v1 peer has already completed its FPS-only sweep.
    // Advertise live format support and change only the format at a fixed cap.
    peer.allow_formats = true;
    config.sender_format = 2;
    app.configure(config);
    until(app, "BGRA lease", [&] {
        peer.poll();
        return peer.format == 2 && peer.rate == config.sender_fps;
    });
    app.tune_live_stream();
    until(app, "first format change during tuning", [&] {
        peer.poll();
        CHECK(!app.status().armed);
        return peer.format == 1;
    }, 6500);
    app.cancel_benchmark();
    until(app, "format restoration on cancel", [&] {
        peer.poll();
        return peer.format == 2 && peer.rate == config.sender_fps;
    });
    peer.acknowledge_rate = false;
    app.tune_live_stream();
    until(app, "an unsupported Sender response", [&] {
        peer.poll();
        return !app.status().stream_report.running;
    });
    CHECK(app.status().stream_report.message.find("updated FrameSender") != std::string::npos);
    peer.frames = false;
    app.stop();
    until(app, "the rate release on stop", [&] { peer.poll(false); return peer.rate == 0 && peer.format == 0; });
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--live-tuning") {
            live_tuning();
            std::cout << "Live tuning, saved cap restoration and timeout passed\n";
            return 0;
        }
        protocol_vectors();
        synchronization();
        bounded_video_drain();
        recover_from_bind_failure();
        capture_and_report_stats();
        std::cout << test::checks << " sender synchronization checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
