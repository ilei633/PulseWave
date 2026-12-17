#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace pulse::core {

enum class AudioFilterMode {
    MusicOnly = 0,
    AllSystem = 1,
};

struct AudioSessionActivity {
    std::uint32_t pid = 0;
    std::wstring process_name;
    float peak = 0.0f;
    bool is_active = false;
    bool is_system_sounds = false;
};

struct MediaFilterHint {
    bool has_session = false;
    bool is_playing = false;
    std::wstring app_id;
};

struct AudioFilterDecision {
    bool allow_audio = true;
    bool suppressed_voice = false;
    std::uint32_t preferred_music_pid = 0;
    std::uint32_t primary_comms_pid = 0;
};

/// Returns true for voice chat, VoIP, or microphone monitoring processes.
bool is_comms_process(std::wstring_view process_name) noexcept;

/// Returns true for desktop web browsers commonly hosting web music players.
bool is_browser_process(std::wstring_view process_name) noexcept;

/// Returns true for dedicated music or media player executables.
bool is_dedicated_music_process(std::wstring_view process_name) noexcept;

/// Returns true if an OS process name matches an SMTC application identifier.
bool process_matches_media_app(std::wstring_view process_name, std::wstring_view smtc_app_id) noexcept;

/// Evaluates whether loopback samples should drive the visualizer or be gated to silence.
AudioFilterDecision evaluate_audio_filter(AudioFilterMode mode,
                                          bool has_session_telemetry,
                                          std::span<const AudioSessionActivity> sessions,
                                          const MediaFilterHint& media,
                                          bool os_process_isolated = false,
                                          bool loopback_has_signal = false) noexcept;

}  // namespace pulse::core
