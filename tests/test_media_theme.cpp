#include "test_harness.hpp"

#include "core/media_session_logic.hpp"
#include "core/themes.hpp"

#include <cstdint>
#include <vector>

PULSE_TEST("media_session_prefers_yandex_and_playing_sessions") {
    PULSE_EXPECT_TRUE(pulse::core::is_yandex_music_app_id(L"Yandex.Music.Desktop"));
    PULSE_EXPECT_TRUE(pulse::core::is_yandex_music_app_id(L"ru.yandex.music"));
    PULSE_EXPECT_TRUE(!pulse::core::is_yandex_music_app_id(L"chrome.exe"));

    std::vector<pulse::core::MediaSessionCandidate> empty;
    PULSE_EXPECT_TRUE(!pulse::core::select_preferred_session(empty).has_value());

    std::vector<pulse::core::MediaSessionCandidate> sessions{
        {L"chrome.exe", L"Random Video", L"YouTube", L"", false, true},
        {L"Yandex.Music.exe", L"На заре", L"Альянс", L"Альянс 87", true, true},
        {L"msedge.exe", L"Podcast", L"Host", L"", true, false},
    };
    const auto picked = pulse::core::select_preferred_session(sessions);
    PULSE_EXPECT_TRUE(picked.has_value());
    PULSE_EXPECT_EQ(*picked, static_cast<std::size_t>(1));

    // When Yandex is paused and Edge is playing, prefer actively playing session
    sessions[1].is_playing = false;
    const auto picked_playing = pulse::core::select_preferred_session(sessions);
    PULSE_EXPECT_TRUE(picked_playing.has_value());
    PULSE_EXPECT_EQ(*picked_playing, static_cast<std::size_t>(2));
}

PULSE_TEST("media_formatting_and_duration_clamping") {
    const auto empty_fmt = pulse::core::format_track_display(L"", L"", L"", L"");
    PULSE_EXPECT_TRUE(!empty_fmt.primary.empty());
    PULSE_EXPECT_TRUE(!empty_fmt.secondary.empty());
    PULSE_EXPECT_TRUE(!empty_fmt.is_yandex_source);

    const auto yandex_fmt = pulse::core::format_track_display(
        L"Группа крови", L"Кино", L"Группа крови", L"Yandex.Music");
    PULSE_EXPECT_TRUE(yandex_fmt.primary == L"Группа крови");
    PULSE_EXPECT_TRUE(yandex_fmt.secondary == L"Кино");
    PULSE_EXPECT_TRUE(yandex_fmt.is_yandex_source);

    PULSE_EXPECT_TRUE(pulse::core::format_duration(-5) == L"0:00");
    PULSE_EXPECT_TRUE(pulse::core::format_duration(65) == L"1:05");
    PULSE_EXPECT_TRUE(pulse::core::format_duration(3661) == L"1:01:01");
}

PULSE_TEST("themes_and_dominant_cover_color_extraction") {
    const auto themes = pulse::core::builtin_themes();
    PULSE_EXPECT_TRUE(themes.size() >= 4);

    // 4x4 BGRA image: 12 dark gray background pixels + 4 vivid cyan pixels (B=240, G=200, R=20)
    std::vector<std::uint8_t> pixels(16 * 4, 0);
    for (std::size_t i = 0; i < 12; ++i) {
        pixels[i * 4 + 0] = 20;
        pixels[i * 4 + 1] = 20;
        pixels[i * 4 + 2] = 20;
        pixels[i * 4 + 3] = 255;
    }
    for (std::size_t i = 12; i < 16; ++i) {
        pixels[i * 4 + 0] = 240;  // B
        pixels[i * 4 + 1] = 200;  // G
        pixels[i * 4 + 2] = 20;   // R
        pixels[i * 4 + 3] = 255;  // A
    }

    const auto accent = pulse::core::extract_dominant_accent(pixels, 4, 4);
    PULSE_EXPECT_TRUE(accent.b > accent.r * 2.0f);
    PULSE_EXPECT_TRUE(accent.g > accent.r * 2.0f);

    const auto adaptive = pulse::core::build_adaptive_theme(accent);
    PULSE_EXPECT_TRUE(adaptive.adaptive_from_cover);
    PULSE_EXPECT_TRUE(adaptive.primary.b > 0.4f);

    const auto mid = pulse::core::lerp_color({0.0f, 0.0f, 0.0f}, {1.0f, 0.5f, 0.25f}, 0.5f);
    PULSE_EXPECT_NEAR(mid.r, 0.5f, 1e-5);
    PULSE_EXPECT_NEAR(mid.g, 0.25f, 1e-5);
    PULSE_EXPECT_NEAR(mid.b, 0.125f, 1e-5);
}
