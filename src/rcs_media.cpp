#include "receiver/rcs_media.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#else
#include <spawn.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#endif
namespace receiver {
namespace {
// Pass a local path as a separate argument. Never interpret it as shell input.
std::vector<uint8_t> capture(std::vector<std::string> args, size_t limit) {
    std::vector<uint8_t> out;
    out.reserve(limit);
    const auto failure = std::runtime_error(
        "Cannot run " + args.front() +
        ". Install FFmpeg and FFprobe on PATH and select a readable local image or video.");
#ifdef _WIN32
    struct Handle {
        HANDLE h = nullptr;
        ~Handle() {
            if (h)
                CloseHandle(h);
        }
    } reader, writer, process;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    if (!CreatePipe(&reader.h, &writer.h, &sa, 0) || !SetHandleInformation(reader.h, HANDLE_FLAG_INHERIT, 0))
        throw failure;
    std::wstring command;
    for (const auto& arg : args) {
        if (arg.find('"') != std::string::npos)
            throw failure;
        if (!command.empty())
            command += L" ";
        command += L"\"" + std::filesystem::path(arg).wstring() + L"\"";
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = writer.h;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                        &si, &pi))
        throw failure;
    process.h = pi.hProcess;
    CloseHandle(pi.hThread);
    CloseHandle(writer.h);
    writer.h = nullptr;
#else
    int pipes[2];
    if (pipe2(pipes, O_CLOEXEC))
        throw failure;
    std::vector<char*> argv;
    for (auto& a : args)
        argv.push_back(a.data());
    argv.push_back(nullptr);
    pid_t pid;
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (!err) {
        err = posix_spawn_file_actions_adddup2(&actions, pipes[1], STDOUT_FILENO);
        if (!err)
            err = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(pipes[1]);
    if (err) {
        close(pipes[0]);
        throw failure;
    }
#endif
    uint8_t buffer[65536];
    bool overflow = false;
    while (true) {
#ifdef _WIN32
        DWORD n = 0;
        if (!ReadFile(reader.h, buffer, sizeof(buffer), &n, nullptr) || !n)
            break;
#else
        auto n = read(pipes[0], buffer, sizeof(buffer));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
#endif
        if (out.size() + n > limit) {
            overflow = true;
            break;
        }
        out.insert(out.end(), buffer, buffer + n);
    }
#ifdef _WIN32
    CloseHandle(reader.h);
    reader.h = nullptr;
    WaitForSingleObject(process.h, INFINITE);
    DWORD status = 1;
    GetExitCodeProcess(process.h, &status);
#else
    close(pipes[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR)
            throw failure;
#endif
    if (overflow)
        throw std::runtime_error("Media exceeds import limit. Select a shorter recording.");
    if (status || out.empty())
        throw failure;
    return out;
}
} // namespace
RcsMedia inspect_media(const std::string& path) {
    RcsMedia m;
    m.path = std::filesystem::absolute(path).string();
    if (!std::filesystem::is_regular_file(m.path))
        throw std::runtime_error("Missing reference media");
    auto data = capture({"ffprobe", "-v", "error", "-protocol_whitelist", "file", "-select_streams", "v:0",
                         "-show_entries", "stream=width,height:frame=best_effort_timestamp_time", "-of",
                         "json", m.path},
                        16 * 1024 * 1024);
    auto info = nlohmann::json::parse(data);
    const auto& stream = info.at("streams").at(0);
    m.width = stream.at("width");
    m.height = stream.at("height");
    if (m.width < 1 || m.height < 1 || m.width > 16384 || m.height > 16384)
        throw std::runtime_error("Unsupported media dimensions");
    for (const auto& f : info.at("frames")) {
        double t = std::stod(f.value("best_effort_timestamp_time", "0")) * 1000;
        if (!std::isfinite(t) || (!m.timestamps.empty() && t <= m.timestamps.back()))
            throw std::runtime_error("Missing or unordered frame times");
        m.timestamps.push_back(t);
    }
    if (m.timestamps.empty() || m.timestamps.back() - m.timestamps.front() > 86400000)
        throw std::runtime_error("Invalid clip length");
    return m;
}
RcsClip decode_clip(RcsMedia m, int first, int last) {
    if (first < 0 || last < first || size_t(last) >= m.timestamps.size())
        throw std::runtime_error("Clip bounds outside media");
    const int count = last - first + 1;
    if (count > 3600)
        throw std::runtime_error("Select up to 3600 frames");
    // Retain original pixel coordinates while limiting decoded preview memory.
    const double scale = std::min({1., 4096. / std::max(m.width, m.height),
                                   std::sqrt(256. * 1024 * 1024 / (3. * m.width * m.height * count))});
    RcsClip c;
    c.width = std::max(1, int(m.width * scale));
    c.height = std::max(1, int(m.height * scale));
    c.first = first;
    c.last = last;
    const auto filter = "trim=start_frame=" + std::to_string(first) +
                        ":end_frame=" + std::to_string(last + 1) + ",scale=" + std::to_string(c.width) + ":" +
                        std::to_string(c.height);
    size_t bytes = count * c.frame_bytes();
    c.rgb = capture({"ffmpeg",   "-nostdin",      "-v",   "error",     "-protocol_whitelist",
                     "file",     "-noautorotate", "-i",   m.path,      "-map",
                     "0:v:0",    "-vf",           filter, "-fps_mode", "passthrough",
                     "-pix_fmt", "rgb24",         "-f",   "rawvideo",  "pipe:1"},
                    bytes);
    if (c.rgb.size() != bytes)
        throw std::runtime_error("Could not decode all selected frames");
    c.source = std::move(m);
    return c;
}
int RcsClip::frame_at(double ms) const {
    auto begin = source.timestamps.begin();
    auto it = std::upper_bound(begin + first, begin + last + 1, ms + source.timestamps[first] + .0001);
    return std::max(first, int(it - begin) - 1);
}
} // namespace receiver
