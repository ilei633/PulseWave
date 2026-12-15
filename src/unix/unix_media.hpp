#pragma once

#include "core/themes.hpp"

#include <cstdint>
#include <mutex>
#include <queue>
#include <string>
#include <thread>

namespace pulse::unix_plat {

struct MediaSnapshot {
    std::wstring app_id;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    bool has_session = false;
    bool is_playing = false;
    std::int64_t position_seconds = 0;
    std::int64_t duration_seconds = 0;
    std::uint64_t timeline_captured_ms = 0;
    pulse::core::ColorRgb dominant_accent{1.0f, 0.80f, 0.0f};
    bool has_dominant_accent = false;
};

class UnixMediaClient {
public:
    enum class CommandType {
        TogglePlayPause,
        NextTrack,
        PreviousTrack,
        SeekToSeconds,
    };

    struct QueuedCommand {
        CommandType type = CommandType::TogglePlayPause;
        std::int64_t value = 0;
    };

    UnixMediaClient() = default;
    ~UnixMediaClient();

    UnixMediaClient(const UnixMediaClient&) = delete;
    UnixMediaClient& operator=(const UnixMediaClient&) = delete;

    void start();
    void stop();

    MediaSnapshot snapshot() const;
    void send_command(CommandType cmd);
    void seek_to(std::int64_t seconds);

private:
    void worker_main();

    std::thread worker_;
    bool stop_requested_ = false;

    mutable std::mutex mutex_;
    MediaSnapshot state_;
    std::queue<QueuedCommand> commands_;
};

}  // namespace pulse::unix_plat
