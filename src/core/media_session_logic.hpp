#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace pulse::core {

struct MediaSessionCandidate {
    std::wstring app_id;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    bool is_playing = false;
    bool has_thumbnail = false;
};

struct FormattedTrack {
    std::wstring primary;
    std::wstring secondary;
    bool is_yandex_source = false;
};

bool is_yandex_music_app_id(std::wstring_view app_id) noexcept;

std::optional<std::size_t> select_preferred_session(
    std::span<const MediaSessionCandidate> sessions,
    std::optional<std::size_t> current_index = std::nullopt) noexcept;

FormattedTrack format_track_display(std::wstring_view title,
                                    std::wstring_view artist,
                                    std::wstring_view album,
                                    std::wstring_view app_id);

std::wstring format_duration(std::int64_t seconds);

}  // namespace pulse::core
