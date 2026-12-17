#include "test_harness.hpp"

#include "core/audio_filter.hpp"

#include <vector>

PULSE_TEST("audio_filter_blocks_discord_games_unknown_and_mic_when_no_music") {
    using namespace pulse::core;

    const std::vector<AudioSessionActivity> mixed_no_music{
        {1616, L"Discord.exe", 0.34f, true, false},
        {10052, L"", 0.12f, true, false}, // Protected/elevated process with empty exe
        {9001, L"RobloxPlayerBeta.exe", 0.25f, true, false},
        {0, L"", 0.0f, false, true},
    };
    const auto d1 = evaluate_audio_filter(AudioFilterMode::MusicOnly, true, mixed_no_music, {});
    PULSE_EXPECT_TRUE(!d1.allow_audio);
    PULSE_EXPECT_TRUE(d1.suppressed_voice);
    PULSE_EXPECT_EQ(d1.primary_comms_pid, 1616u);
    PULSE_EXPECT_EQ(d1.preferred_music_pid, 0u);

    // Even if Discord's per-session meter lags at 0 while active and loopback sees speech:
    const std::vector<AudioSessionActivity> discord_active_zero_peak{
        {1616, L"Discord.exe", 0.0f, true, false},
        {284, L"PulseWave.exe", 0.0f, true, false},
    };
    const auto d2 = evaluate_audio_filter(
        AudioFilterMode::MusicOnly, true, discord_active_zero_peak, {}, false, true);
    PULSE_EXPECT_TRUE(!d2.allow_audio);
    PULSE_EXPECT_TRUE(d2.suppressed_voice);
}

PULSE_TEST("audio_filter_allows_yandex_music_cyrillic_exe_and_selects_preferred_pid") {
    using namespace pulse::core;

    const std::vector<AudioSessionActivity> mixed{
        {1616, L"C:\\Users\\test\\AppData\\Local\\Discord\\Discord.exe", 0.12f, true, false},
        {8408, L"C:\\Users\\test\\AppData\\Local\\Programs\\YandexMusic\\\u042f\u043d\u0434\u0435\u043a\u0441 \u041c\u0443\u0437\u044b\u043a\u0430.exe", 0.42f, true, false},
    };
    const MediaFilterHint media{true, true, L"Yandex.Music"};

    const auto d = evaluate_audio_filter(AudioFilterMode::MusicOnly, true, mixed, media);
    PULSE_EXPECT_TRUE(d.allow_audio);
    PULSE_EXPECT_TRUE(!d.suppressed_voice);
    PULSE_EXPECT_EQ(d.preferred_music_pid, 8408u);
    PULSE_EXPECT_EQ(d.primary_comms_pid, 1616u);
}

PULSE_TEST("audio_filter_blocks_browser_voice_when_smtc_music_is_paused") {
    using namespace pulse::core;

    const std::vector<AudioSessionActivity> chrome_paused{
        {4010, L"chrome.exe", 0.28f, true, false},
    };
    const MediaFilterHint media{true, false, L"chrome.exe"};

    const auto blocked = evaluate_audio_filter(AudioFilterMode::MusicOnly, true, chrome_paused, media);
    PULSE_EXPECT_TRUE(!blocked.allow_audio);
    PULSE_EXPECT_TRUE(blocked.suppressed_voice);

    const auto all_sys = evaluate_audio_filter(AudioFilterMode::AllSystem, true, chrome_paused, media);
    PULSE_EXPECT_TRUE(all_sys.allow_audio);
}

PULSE_TEST("audio_filter_allows_browser_playback_when_playing_or_all_system") {
    using namespace pulse::core;

    const std::vector<AudioSessionActivity> yandex_browser{
        {5100, L"browser.exe", 0.31f, true, false},
    };
    const MediaFilterHint playing_hint{true, true, L"YandexBrowser"};
    const auto d = evaluate_audio_filter(AudioFilterMode::MusicOnly, true, yandex_browser, playing_hint);
    PULSE_EXPECT_TRUE(d.allow_audio);
    PULSE_EXPECT_EQ(d.preferred_music_pid, 5100u);
}

PULSE_TEST("audio_filter_allows_unlisted_simple_player_when_smtc_is_playing_with_discord_open") {
    using namespace pulse::core;

    // Friend sits in Discord voice channel (state=1, peak=0) and plays music in a custom/simple player
    const std::vector<AudioSessionActivity> simple_player_and_discord{
        {1616, L"Discord.exe", 0.0f, true, false},
        {7777, L"SimpleCustomPlayer.exe", 0.24f, true, false},
    };
    const MediaFilterHint smtc_playing{true, true, L"SimpleCustomPlayer"};
    const auto d1 = evaluate_audio_filter(AudioFilterMode::MusicOnly, true, simple_player_and_discord, smtc_playing);
    PULSE_EXPECT_TRUE(d1.allow_audio);

    // Even if driver reports 0 peak on sessions, active SMTC with silent Discord allows playback
    const std::vector<AudioSessionActivity> zero_meter_and_discord{
        {1616, L"Discord.exe", 0.0f, true, false},
    };
    const auto d2 = evaluate_audio_filter(AudioFilterMode::MusicOnly, true, zero_meter_and_discord, smtc_playing);
    PULSE_EXPECT_TRUE(d2.allow_audio);

    // Dedicated simple players (Win11 MediaPlayer / MPC-HC / PotPlayer) work even without SMTC
    const std::vector<AudioSessionActivity> potplayer_only{
        {1616, L"Discord.exe", 0.0f, true, false},
        {8888, L"PotPlayerMini64.exe", 0.19f, true, false},
    };
    const auto d3 = evaluate_audio_filter(AudioFilterMode::MusicOnly, true, potplayer_only, {});
    PULSE_EXPECT_TRUE(d3.allow_audio);
}
