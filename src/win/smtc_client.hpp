#pragma once

#include "core/audio_filter.hpp"
#include "core/themes.hpp"

#include <cstdint>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace pulse::win {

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

    std::uint64_t thumbnail_revision = 0;
    std::uint32_t thumbnail_width = 0;
    std::uint32_t thumbnail_height = 0;
    std::vector<std::uint8_t> thumbnail_pbgra;
    pulse::core::ColorRgb dominant_accent{1.0f, 0.80f, 0.0f};
    bool has_dominant_accent = false;
};

class SmtcClient {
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

    SmtcClient() = default;
    ~SmtcClient();

    SmtcClient(const SmtcClient&) = delete;
    SmtcClient& operator=(const SmtcClient&) = delete;

    void start();
    void stop();

    MediaSnapshot snapshot() const;
    pulse::core::MediaFilterHint filter_hint() const;
    void send_command(CommandType cmd);
    void seek_to(std::int64_t seconds);

private:
    void worker_main();

    std::thread worker_;
    void* wake_event_ = nullptr;
    bool stop_requested_ = false;

    mutable std::mutex mutex_;
    MediaSnapshot state_;
    std::queue<QueuedCommand> commands_;
};

}  // namespace pulse::win
