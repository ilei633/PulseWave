#include "core/media_session_logic.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cwctype>

namespace pulse::core {

namespace {

std::wstring to_lower_ascii(std::wstring_view text) {
    std::wstring out;
    out.reserve(text.size());
    for (wchar_t ch : text) {
        if (ch >= L'A' && ch <= L'Z') {
            out.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

}  // namespace

bool is_yandex_music_app_id(std::wstring_view app_id) noexcept {
    if (app_id.empty()) {
        return false;
    }
    const std::wstring lower = to_lower_ascii(app_id);
    const bool has_yandex = lower.find(L"yandex") != std::wstring::npos;
    const bool has_music = lower.find(L"music") != std::wstring::npos;
    return has_yandex && has_music;
}

std::optional<std::size_t> select_preferred_session(
    std::span<const MediaSessionCandidate> sessions,
    std::optional<std::size_t> current_index) noexcept {
    if (sessions.empty()) {
        return std::nullopt;
    }

    std::size_t best_idx = 0;
    int best_score = -1;

    for (std::size_t i = 0; i < sessions.size(); ++i) {
        const auto& s = sessions[i];
        int score = 0;
        if (s.is_playing) {
            score += 1000;
        }
        if (is_yandex_music_app_id(s.app_id)) {
            score += 200;
        }
        if (!s.title.empty()) {
            score += 30;
        }
        if (s.has_thumbnail) {
            score += 10;
        }
        if (current_index.has_value() && *current_index == i) {
            score += 5;
        }

        if (score > best_score) {
            best_score = score;
            best_idx = i;
        }
    }

    return best_idx;
}

FormattedTrack format_track_display(std::wstring_view title,
                                    std::wstring_view artist,
                                    std::wstring_view album,
                                    std::wstring_view app_id) {
    FormattedTrack result;
    result.is_yandex_source = is_yandex_music_app_id(app_id);

    if (title.empty()) {
        result.primary = L"Нет активного трека";
        result.secondary = L"Включите Яндекс Музыку или любой плеер";
        return result;
    }

    result.primary = std::wstring(title);
    if (!artist.empty()) {
        result.secondary = std::wstring(artist);
    } else if (!album.empty()) {
        result.secondary = std::wstring(album);
    } else if (result.is_yandex_source) {
        result.secondary = L"Яндекс Музыка";
    } else {
        result.secondary = L"Воспроизведение";
    }

    return result;
}

std::wstring format_duration(std::int64_t seconds) {
    if (seconds < 0) {
        seconds = 0;
    }
    const auto hrs = seconds / 3600;
    const auto mins = (seconds % 3600) / 60;
    const auto secs = seconds % 60;

    wchar_t buf[32]{};
    if (hrs > 0) {
        std::swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"%lld:%02lld:%02lld",
                      static_cast<long long>(hrs),
                      static_cast<long long>(mins),
                      static_cast<long long>(secs));
    } else {
        std::swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"%lld:%02lld",
                      static_cast<long long>(mins),
                      static_cast<long long>(secs));
    }
    return std::wstring(buf);
}

}  // namespace pulse::core
