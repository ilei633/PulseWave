#include "unix/unix_media.hpp"

#include "core/media_session_logic.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace pulse::unix_plat {

namespace {

std::uint64_t monotonic_ms() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

std::wstring utf8_to_wide(const std::string& utf8) {
    std::wstring out;
    out.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto c = static_cast<unsigned char>(utf8[i]);
        char32_t cp = 0;
        std::size_t extra = 0;
        if (c < 0x80) { cp = c; extra = 0; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) { cp = c & 0x1F; extra = 1; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) { cp = c & 0x0F; extra = 2; }
        else if ((c & 0xF8) == 0xF0 && i + 3 < utf8.size()) { cp = c & 0x07; extra = 3; }
        else { ++i; continue; }
        bool ok = true;
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto cc = static_cast<unsigned char>(utf8[i + k]);
            if ((cc & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        i += ok ? (extra + 1) : 1;
        if (ok) out.push_back(static_cast<wchar_t>(cp));
    }
    return out;
}

std::string run_cmd_capture(const char* cmd) {
    std::string result;
    FILE* pipe = popen(cmd, "r");
    if (!pipe) return result;
    std::array<char, 256> buf{};
    while (fgets(buf.data(), static_cast<int>(buf.size()), pipe) != nullptr) {
        result += buf.data();
    }
    pclose(pipe);
    return result;
}

void run_cmd_quiet(const std::string& cmd) {
    const int rc = std::system(cmd.c_str());
    (void)rc;
}

void trim_cr_lf(std::string& s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) {
        s.pop_back();
    }
}

}  // namespace

UnixMediaClient::~UnixMediaClient() {
    stop();
}

void UnixMediaClient::start() {
    if (worker_.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_requested_ = false;
    }
    worker_ = std::thread(&UnixMediaClient::worker_main, this);
}

void UnixMediaClient::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_requested_ = true;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
}

MediaSnapshot UnixMediaClient::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

void UnixMediaClient::send_command(CommandType cmd) {
    std::lock_guard<std::mutex> lock(mutex_);
    commands_.push({cmd, 0});
}

void UnixMediaClient::seek_to(std::int64_t seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    commands_.push({CommandType::SeekToSeconds, std::max<std::int64_t>(0, seconds)});
}

void UnixMediaClient::worker_main() {
    while (true) {
        std::vector<QueuedCommand> cmds;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_requested_) break;
            while (!commands_.empty()) {
                cmds.push_back(commands_.front());
                commands_.pop();
            }
        }

        for (const auto& cmd : cmds) {
#if defined(__linux__)
            switch (cmd.type) {
                case CommandType::TogglePlayPause: run_cmd_quiet("playerctl play-pause >/dev/null 2>&1"); break;
                case CommandType::NextTrack:       run_cmd_quiet("playerctl next >/dev/null 2>&1"); break;
                case CommandType::PreviousTrack:   run_cmd_quiet("playerctl previous >/dev/null 2>&1"); break;
                case CommandType::SeekToSeconds:
                    run_cmd_quiet("playerctl position " + std::to_string(cmd.value) + " >/dev/null 2>&1");
                    break;
            }
#elif defined(__APPLE__)
            switch (cmd.type) {
                case CommandType::TogglePlayPause:
                    run_cmd_quiet("osascript -e 'tell application \"Music\" to playpause' >/dev/null 2>&1");
                    break;
                case CommandType::NextTrack:
                    run_cmd_quiet("osascript -e 'tell application \"Music\" to next track' >/dev/null 2>&1");
                    break;
                case CommandType::PreviousTrack:
                    run_cmd_quiet("osascript -e 'tell application \"Music\" to previous track' >/dev/null 2>&1");
                    break;
                case CommandType::SeekToSeconds:
                    run_cmd_quiet("osascript -e 'tell application \"Music\" to set player position to " +
                                  std::to_string(cmd.value) + "' >/dev/null 2>&1");
                    break;
            }
#endif
        }

        MediaSnapshot next;
#if defined(__linux__)
        std::string raw = run_cmd_capture(
            "playerctl metadata --format '{{playerName}}|{{status}}|{{title}}|{{artist}}|{{album}}|{{position}}|{{mpris:length}}' 2>/dev/null");
        trim_cr_lf(raw);
        if (!raw.empty()) {
            std::vector<std::string> parts;
            std::stringstream ss(raw);
            std::string item;
            while (std::getline(ss, item, '|')) {
                parts.push_back(item);
            }
            if (parts.size() >= 7) {
                next.has_session = true;
                next.app_id = utf8_to_wide(parts[0]);
                next.is_playing = (parts[1] == "Playing");
                next.title = utf8_to_wide(parts[2]);
                next.artist = utf8_to_wide(parts[3]);
                next.album = utf8_to_wide(parts[4]);
                const std::int64_t pos_us = std::atoll(parts[5].c_str());
                const std::int64_t dur_us = std::atoll(parts[6].c_str());
                next.position_seconds = std::max<std::int64_t>(0, pos_us / 1000000);
                next.duration_seconds = std::max<std::int64_t>(0, dur_us / 1000000);
                next.timeline_captured_ms = monotonic_ms();
            }
        }
#elif defined(__APPLE__)
        std::string raw = run_cmd_capture(
            "osascript -e 'if application \"Music\" is running then tell application \"Music\" to if player state is not stopped then return (player state as string) & \"|\" & name of current track & \"|\" & artist of current track & \"|\" & album of current track & \"|\" & (round (player position)) & \"|\" & (round (duration of current track))' 2>/dev/null");
        trim_cr_lf(raw);
        if (!raw.empty()) {
            std::vector<std::string> parts;
            std::stringstream ss(raw);
            std::string item;
            while (std::getline(ss, item, '|')) {
                parts.push_back(item);
            }
            if (parts.size() >= 6) {
                next.has_session = true;
                next.app_id = L"Apple.Music";
                next.is_playing = (parts[0] == "playing");
                next.title = utf8_to_wide(parts[1]);
                next.artist = utf8_to_wide(parts[2]);
                next.album = utf8_to_wide(parts[3]);
                next.position_seconds = std::max<std::int64_t>(0, std::atoll(parts[4].c_str()));
                next.duration_seconds = std::max<std::int64_t>(0, std::atoll(parts[5].c_str()));
                next.timeline_captured_ms = monotonic_ms();
            }
        }
#endif

        {
            std::lock_guard<std::mutex> lock(mutex_);
            state_ = std::move(next);
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(350));
    }
}

}  // namespace pulse::unix_plat
