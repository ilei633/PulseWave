#include "test_harness.hpp"

#include "core/app_config.hpp"

#include <cmath>

PULSE_TEST("app_config_roundtrip_preserves_fields_and_clamps_corrupt_values") {
    using namespace pulse::core;

    AppConfig in{};
    in.theme_index = 3;
    in.visualizer_mode = 5;
    in.layout_mode = 2;
    in.studio_width = 512.0f;
    in.studio_height = 280.0f;
    in.has_position = true;
    in.window_x = 120;
    in.window_y = 64;
    in.always_on_top = true;
    in.close_to_tray = true;
    in.voice_filter_enabled = false;
    in.player_volume_only = true;
    in.global_hotkeys_enabled = false;
    in.bg_opacity = 0.72f;

    const std::string text = serialize_config(in);
    const AppConfig out = parse_config(text);

    PULSE_EXPECT_EQ(out.theme_index, 3);
    PULSE_EXPECT_EQ(out.visualizer_mode, 5);
    PULSE_EXPECT_EQ(out.layout_mode, 2);
    PULSE_EXPECT_NEAR(out.studio_width, 512.0f, 1e-2);
    PULSE_EXPECT_NEAR(out.studio_height, 280.0f, 1e-2);
    PULSE_EXPECT_TRUE(out.has_position);
    PULSE_EXPECT_EQ(out.window_x, 120);
    PULSE_EXPECT_EQ(out.window_y, 64);
    PULSE_EXPECT_TRUE(out.always_on_top);
    PULSE_EXPECT_TRUE(out.close_to_tray);
    PULSE_EXPECT_TRUE(!out.voice_filter_enabled);
    PULSE_EXPECT_TRUE(out.player_volume_only);
    PULSE_EXPECT_TRUE(!out.global_hotkeys_enabled);
    PULSE_EXPECT_NEAR(out.bg_opacity, 0.72f, 1e-2);

    const AppConfig clamped = parse_config(
        "# comment\n"
        "theme_index=999\n"
        "visualizer_mode=-5\n"
        "layout_mode=7\n"
        "studio_width=50\n"
        "bg_opacity=0.05\n"
        "window_x=not_a_number\n");
    PULSE_EXPECT_EQ(clamped.theme_index, 4);
    PULSE_EXPECT_EQ(clamped.visualizer_mode, 0);
    PULSE_EXPECT_EQ(clamped.layout_mode, 2);
    PULSE_EXPECT_TRUE(clamped.studio_width >= 330.0f);
    PULSE_EXPECT_TRUE(clamped.bg_opacity >= 0.45f);
}

PULSE_TEST("marquee_offset_holds_scrolls_and_stays_in_bounds") {
    using namespace pulse::core;

    PULSE_EXPECT_NEAR(compute_marquee_offset(100.0f, 140.0f, 5.0f), 0.0f, 1e-5);
    PULSE_EXPECT_NEAR(compute_marquee_offset(200.0f, 100.0f, 0.5f), 0.0f, 1e-5);

    const float mid = compute_marquee_offset(210.0f, 100.0f, 4.0f, 22.0f);
    PULSE_EXPECT_TRUE(mid > 5.0f && mid < 110.0f);

    const float end = compute_marquee_offset(210.0f, 100.0f, 7.2f, 22.0f);
    PULSE_EXPECT_NEAR(end, 110.0f, 1e-3);

    const float back = compute_marquee_offset(210.0f, 100.0f, 10.5f, 22.0f);
    PULSE_EXPECT_TRUE(back >= 0.0f && back < 110.0f);
}
