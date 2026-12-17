#include "test_harness.hpp"

#include "core/audio_filter.hpp"

#include <vector>

PULSE_TEST("audio_filter_blocks_discord_and_mic_sidetone_when_no_music") {
    using namespace pulse::core;

    const std::vector<AudioSessionActivity> discord_only{
        {1042, L"Discord.exe", 0.34f, true, false},
        {0, L"", 0.0f, false, true},
    };
    const auto d1 = evaluate_audio_filter(AudioFilterMode::MusicOnly, true, discord_only, {});
    PULSE_EXPECT_TRUE(!d1.allow_audio);
    PULSE_EXPECT_TRUE(d1.suppressed_voice);
    PULSE_EXPECT_EQ(d1.primary_comms_pid, 1042u);
    PULSE_EXPECT_EQ(d1.preferred_music_pid, 0u);

    // Windows "Listen to this device" / system notifications run under pid=0 / system sounds.
    const std::vector<AudioSessionActivity> sys_or_mic_listen{
        {0, L"", 0.22f, true, false},
    };
    const auto d2 = evaluate_audio_filter(AudioFilterMode::MusicOnly, true, sys_or_mic_listen, {});
    PULSE_EXPECT_TRUE(!d2.allow_audio);
    PULSE_EXPECT_TRUE(d2.suppressed_voice);
}

PULSE_TEST("audio_filter_allows_yandex_music_and_selects_preferred_pid") {
    using namespace pulse::core;

    const std::vector<AudioSessionActivity> mixed{
        {2001, L"C:\\Users\\test\\AppData\\Local\\Discord\\Discord.exe", 0.12f, true, false},
        {3050, L"YandexMusic.exe", 0.42f, true, false},
    };
    const MediaFilterHint media{true, true, L"Yandex.Music"};

    const auto d = evaluate_audio_filter(AudioFilterMode::MusicOnly, true, mixed, media);
    PULSE_EXPECT_TRUE(d.allow_audio);
    PULSE_EXPECT_TRUE(!d.suppressed_voice);
    PULSE_EXPECT_EQ(d.preferred_music_pid, 3050u);
    PULSE_EXPECT_EQ(d.primary_comms_pid, 2001u);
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

    // Turning off the filter lets everything pass through.
    const auto all_sys = evaluate_audio_filter(AudioFilterMode::AllSystem, true, chrome_paused, media);
    PULSE_EXPECT_TRUE(all_sys.allow_audio);
}

PULSE_TEST("audio_filter_allows_browser_playback_when_playing_or_no_paused_smtc") {
    using namespace pulse::core;

    const std::vector<AudioSessionActivity> yandex_browser{
        {5100, L"browser.exe", 0.31f, true, false},
    };
    const MediaFilterHint playing_hint{true, true, L"YandexBrowser"};
    const auto d = evaluate_audio_filter(AudioFilterMode::MusicOnly, true, yandex_browser, playing_hint);
    PULSE_EXPECT_TRUE(d.allow_audio);
    PULSE_EXPECT_EQ(d.preferred_music_pid, 5100u);
}
