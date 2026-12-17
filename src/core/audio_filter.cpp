#include "core/audio_filter.hpp"

#include <algorithm>
#include <array>

namespace pulse::core {

namespace {

constexpr float kPeakActiveThreshold = 0.0012f;

wchar_t ascii_lower(wchar_t ch) noexcept {
    if (ch >= L'A' && ch <= L'Z') {
        return static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return ch;
}

std::wstring normalize_process_stem(std::wstring_view raw) {
    const std::size_t slash = raw.find_last_of(L"\\/");
    std::wstring_view base = (slash != std::wstring_view::npos) ? raw.substr(slash + 1) : raw;

    std::wstring out;
    out.reserve(base.size());
    for (wchar_t ch : base) {
        out.push_back(ascii_lower(ch));
    }
    if (out.size() > 4 && out.ends_with(L".exe")) {
        out.resize(out.size() - 4);
    }
    return out;
}

std::wstring normalize_lower(std::wstring_view raw) {
    std::wstring out;
    out.reserve(raw.size());
    for (wchar_t ch : raw) {
        out.push_back(ascii_lower(ch));
    }
    return out;
}

template <std::size_t N>
bool stem_in_table(std::wstring_view stem, const std::array<std::wstring_view, N>& table) noexcept {
    for (std::wstring_view entry : table) {
        if (stem == entry) {
            return true;
        }
    }
    return false;
}

constexpr std::array<std::wstring_view, 21> kCommsStems{
    L"discord",
    L"discordptb",
    L"discordcanary",
    L"vesktop",
    L"vencord",
    L"teams",
    L"ms-teams",
    L"zoom",
    L"skype",
    L"telegram",
    L"telegram-desktop",
    L"viber",
    L"ts3client_win64",
    L"ts3client_win32",
    L"mumble",
    L"ventrilo",
    L"obs64",
    L"obs32",
    L"obs",
    L"audacity",
    L"nvidia broadcast",
};

constexpr std::array<std::wstring_view, 11> kBrowserStems{
    L"chrome",
    L"msedge",
    L"browser",
    L"yandex",
    L"firefox",
    L"opera",
    L"opera_gx",
    L"brave",
    L"vivaldi",
    L"arc",
    L"librewolf",
};

constexpr std::array<std::wstring_view, 23> kMusicStems{
    L"yandexmusic",
    L"yandex music",
    L"yandex.music",
    L"yamusic",
    L"spotify",
    L"foobar2000",
    L"aimp",
    L"aimp3",
    L"winamp",
    L"vlc",
    L"mpc-hc64",
    L"mpc-be64",
    L"musicbee",
    L"itunes",
    L"applemusic",
    L"music.ui",
    L"wmplayer",
    L"tidal",
    L"deezer",
    L"rhythmbox",
    L"clementine",
    L"strawberry",
    L"elisa",
};

}  // namespace

bool is_comms_process(std::wstring_view process_name) noexcept {
    const std::wstring stem = normalize_process_stem(process_name);
    if (stem.empty()) return false;
    return stem_in_table(stem, kCommsStems);
}

bool is_browser_process(std::wstring_view process_name) noexcept {
    const std::wstring stem = normalize_process_stem(process_name);
    if (stem.empty()) return false;
    return stem_in_table(stem, kBrowserStems);
}

bool is_dedicated_music_process(std::wstring_view process_name) noexcept {
    const std::wstring stem = normalize_process_stem(process_name);
    if (stem.empty()) return false;
    if (stem_in_table(stem, kMusicStems)) return true;
    return stem.find(L"yandex") != std::wstring::npos && stem.find(L"music") != std::wstring::npos;
}

bool process_matches_media_app(std::wstring_view process_name, std::wstring_view smtc_app_id) noexcept {
    if (process_name.empty() || smtc_app_id.empty()) return false;
    const std::wstring stem = normalize_process_stem(process_name);
    const std::wstring app = normalize_lower(smtc_app_id);
    if (stem.empty() || app.empty()) return false;

    if (stem == app || normalize_process_stem(app) == stem) return true;
    if (stem.size() >= 4 && app.find(stem) != std::wstring::npos) return true;

    // Yandex Browser installs as browser.exe while SMTC often reports "Yandex..."
    if (stem == L"browser" && app.find(L"yandex") != std::wstring::npos &&
        app.find(L"music") == std::wstring::npos) {
        return true;
    }
    return false;
}

AudioFilterDecision evaluate_audio_filter(AudioFilterMode mode,
                                          bool has_session_telemetry,
                                          std::span<const AudioSessionActivity> sessions,
                                          const MediaFilterHint& media,
                                          bool os_process_isolated) noexcept {
    AudioFilterDecision out{};

    float best_music_pid_score = -1.0f;
    float best_comms_pid_score = -1.0f;

    float comms_peak = 0.0f;
    float system_peak = 0.0f;
    float valid_media_peak = 0.0f;
    float paused_browser_peak = 0.0f;

    for (const auto& s : sessions) {
        if (s.pid == 0 || s.is_system_sounds) {
            system_peak = std::max(system_peak, s.peak);
            continue;
        }

        if (is_comms_process(s.process_name)) {
            comms_peak = std::max(comms_peak, s.peak);
            const float comms_score = s.peak + (s.is_active ? 1.0f : 0.0f);
            if (comms_score > best_comms_pid_score) {
                best_comms_pid_score = comms_score;
                out.primary_comms_pid = s.pid;
            }
            continue;
        }

        const bool matches_smtc = process_matches_media_app(s.process_name, media.app_id);
        const bool paused_smtc_browser =
            media.has_session && !media.is_playing && is_browser_process(s.process_name) && matches_smtc;

        if (paused_smtc_browser) {
            paused_browser_peak = std::max(paused_browser_peak, s.peak);
        } else {
            valid_media_peak = std::max(valid_media_peak, s.peak);
        }

        const bool dedicated = is_dedicated_music_process(s.process_name);
        const bool browser = is_browser_process(s.process_name);
        if (matches_smtc || dedicated || (browser && s.peak >= kPeakActiveThreshold)) {
            float score = s.peak + (s.is_active ? 0.5f : 0.0f);
            if (matches_smtc) score += 4.0f;
            if (dedicated) score += 2.0f;
            if (score > best_music_pid_score) {
                best_music_pid_score = score;
                out.preferred_music_pid = s.pid;
            }
        }
    }

    if (mode == AudioFilterMode::AllSystem || !has_session_telemetry) {
        out.allow_audio = true;
        return out;
    }

    if (os_process_isolated && (out.preferred_music_pid != 0 || out.primary_comms_pid != 0)) {
        out.allow_audio = true;
        return out;
    }

    if (valid_media_peak >= kPeakActiveThreshold) {
        // Suppress rare case where music tail is barely audible while Discord voice yells much louder.
        if (comms_peak >= 0.05f && valid_media_peak < 0.015f && comms_peak > valid_media_peak * 4.5f) {
            out.allow_audio = false;
            out.suppressed_voice = true;
            return out;
        }
        out.allow_audio = true;
        return out;
    }

    out.allow_audio = false;
    out.suppressed_voice =
        (comms_peak >= kPeakActiveThreshold || system_peak >= kPeakActiveThreshold ||
         paused_browser_peak >= kPeakActiveThreshold);
    return out;
}

}  // namespace pulse::core
