#include "test_harness.hpp"

#include "core/ui_layout.hpp"

#include <algorithm>

namespace {

bool rects_overlap(pulse::core::UiRect a, pulse::core::UiRect b) noexcept {
    if (a.empty() || b.empty()) return false;
    return a.x < b.right() && a.right() > b.x && a.y < b.bottom() && a.bottom() > b.y;
}

const pulse::core::UiControlBox* find_control(const pulse::core::StudioLayout& layout,
                                              pulse::core::ControlId id) noexcept {
    for (const auto& c : layout.hit_boxes) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

}  // namespace

PULSE_TEST("studio_card_layout_has_no_overlaps_and_clean_bounds") {
    const auto layout = pulse::core::compute_studio_layout(
        pulse::core::kDefaultStudioWidth, pulse::core::kDefaultStudioHeight,
        pulse::core::LayoutMode::StudioCard, false, false, 2);

    PULSE_EXPECT_TRUE(layout.album_art.w >= 54.0f);
    PULSE_EXPECT_TRUE(layout.seek_bar.w >= 120.0f);
    PULSE_EXPECT_TRUE(layout.visualizer_canvas.w >= 400.0f);
    PULSE_EXPECT_TRUE(layout.visualizer_canvas.h >= 80.0f);
    PULSE_EXPECT_TRUE(!rects_overlap(layout.device_pill, find_control(layout, pulse::core::ControlId::PinTop)->rect));
    PULSE_EXPECT_TRUE(!rects_overlap(layout.seek_bar, find_control(layout, pulse::core::ControlId::PrevTrack)->rect));
    PULSE_EXPECT_TRUE(!rects_overlap(layout.mode_group_rect, layout.volume_bar));
    PULSE_EXPECT_TRUE(layout.volume_pct_rect.right() <= pulse::core::kDefaultStudioWidth);
    PULSE_EXPECT_TRUE(find_control(layout, pulse::core::ControlId::ModeSparks) != nullptr);
    PULSE_EXPECT_TRUE(find_control(layout, pulse::core::ControlId::ModeAura) != nullptr);
    PULSE_EXPECT_TRUE(!rects_overlap(
        find_control(layout, pulse::core::ControlId::ModeAura)->rect,
        find_control(layout, pulse::core::ControlId::MuteToggle)->rect));

    const auto* play_box = find_control(layout, pulse::core::ControlId::PlayPause);
    PULSE_EXPECT_TRUE(play_box != nullptr);
    PULSE_EXPECT_EQ(
        static_cast<int>(pulse::core::hit_test_layout(
            layout, play_box->rect.x + play_box->rect.w * 0.5f, play_box->rect.y + play_box->rect.h * 0.5f)),
        static_cast<int>(pulse::core::ControlId::PlayPause));
}

PULSE_TEST("mini_tile_collapsed_is_compact_square_with_cover_and_bottom_title") {
    const auto tile = pulse::core::compute_studio_layout(
        pulse::core::kMiniTileCollapsedWidth,
        pulse::core::kMiniTileHeight,
        pulse::core::LayoutMode::MiniTile,
        false, false, 1, 0.0f, false);

    PULSE_EXPECT_NEAR(tile.drawer_alpha, 0.0f, 1e-5);
    PULSE_EXPECT_TRUE(tile.width <= 90.0f && tile.height <= 100.0f);
    PULSE_EXPECT_TRUE(tile.album_art.w >= 60.0f);
    PULSE_EXPECT_NEAR(tile.album_art.w, tile.album_art.h, 1e-4);
    PULSE_EXPECT_TRUE(tile.title_rect.y >= tile.album_art.bottom());
    PULSE_EXPECT_TRUE(tile.title_rect.bottom() <= tile.height);
    PULSE_EXPECT_TRUE(tile.hit_boxes.empty());
}

PULSE_TEST("mini_tile_expanded_drawer_reveals_controls_without_overlap") {
    const auto exp_right = pulse::core::compute_studio_layout(
        pulse::core::kMiniTileExpandedWidth,
        pulse::core::kMiniTileHeight,
        pulse::core::LayoutMode::MiniTile,
        false, false, 1, 1.0f, false);

    PULSE_EXPECT_NEAR(exp_right.drawer_alpha, 1.0f, 1e-5);
    PULSE_EXPECT_TRUE(exp_right.album_art.x < 20.0f);
    PULSE_EXPECT_TRUE(exp_right.seek_bar.x > exp_right.tile_card.right());
    PULSE_EXPECT_TRUE(exp_right.volume_bar.w >= 48.0f);

    const auto* play = find_control(exp_right, pulse::core::ControlId::PlayPause);
    const auto* mute = find_control(exp_right, pulse::core::ControlId::MuteToggle);
    const auto* expand = find_control(exp_right, pulse::core::ControlId::ToggleDock);
    PULSE_EXPECT_TRUE(play != nullptr && mute != nullptr && expand != nullptr);
    PULSE_EXPECT_TRUE(!rects_overlap(play->rect, exp_right.volume_bar));
    PULSE_EXPECT_TRUE(!rects_overlap(exp_right.seek_bar, exp_right.artist_rect));
    PULSE_EXPECT_TRUE(!rects_overlap(exp_right.micro_spectrum, mute->rect));

    const auto exp_left = pulse::core::compute_studio_layout(
        pulse::core::kMiniTileExpandedWidth,
        pulse::core::kMiniTileHeight,
        pulse::core::LayoutMode::MiniTile,
        false, false, 1, 1.0f, true);

    PULSE_EXPECT_TRUE(exp_left.album_art.x > 250.0f);
    PULSE_EXPECT_TRUE(exp_left.seek_bar.right() < exp_left.tile_card.x);
    PULSE_EXPECT_TRUE(!rects_overlap(exp_left.seek_bar, exp_left.tile_card));
}

PULSE_TEST("animation_easing_and_resize_collapse_thresholds") {
    PULSE_EXPECT_NEAR(pulse::core::ease_out_cubic(0.0f), 0.0f, 1e-5);
    PULSE_EXPECT_NEAR(pulse::core::ease_out_cubic(1.0f), 1.0f, 1e-5);
    PULSE_EXPECT_TRUE(pulse::core::ease_out_cubic(0.5f) > 0.8f);

    const float stepped = pulse::core::step_smooth_value(0.0f, 1.0f, 0.016f, 12.0f);
    PULSE_EXPECT_TRUE(stepped > 0.05f && stepped < 1.0f);

    PULSE_EXPECT_TRUE(pulse::core::should_collapse_to_mini_tile(360.0f, 258.0f));
    PULSE_EXPECT_TRUE(pulse::core::should_collapse_to_mini_tile(460.0f, 185.0f));
    PULSE_EXPECT_TRUE(!pulse::core::should_collapse_to_mini_tile(460.0f, 258.0f));
}

PULSE_TEST("popover_captures_clicks_above_underlying_controls_and_slider_math") {
    const auto layout = pulse::core::compute_studio_layout(
        pulse::core::kDefaultStudioWidth, pulse::core::kDefaultStudioHeight,
        pulse::core::LayoutMode::StudioCard, true, false, 2);

    PULSE_EXPECT_TRUE(!layout.settings_popover.empty());
    const auto* theme2 = find_control(layout, pulse::core::ControlId::Theme2);
    PULSE_EXPECT_TRUE(theme2 != nullptr);
    PULSE_EXPECT_TRUE(layout.settings_popover.contains(theme2->rect.x + 4.0f, theme2->rect.y + 4.0f));
    PULSE_EXPECT_EQ(
        static_cast<int>(pulse::core::hit_test_layout(
            layout, theme2->rect.x + 4.0f, theme2->rect.y + 4.0f)),
        static_cast<int>(pulse::core::ControlId::Theme2));

    const auto* close_tray = find_control(layout, pulse::core::ControlId::ToggleCloseToTray);
    const auto* cyc_mode = find_control(layout, pulse::core::ControlId::CycleWindowMode);
    const auto* cyc_op = find_control(layout, pulse::core::ControlId::CycleBgOpacity);
    PULSE_EXPECT_TRUE(close_tray == nullptr);
    PULSE_EXPECT_TRUE(cyc_mode != nullptr && cyc_op != nullptr);
    PULSE_EXPECT_TRUE(layout.settings_popover.contains(cyc_mode->rect.x + 4.0f, cyc_mode->rect.y + 4.0f));
    PULSE_EXPECT_TRUE(!rects_overlap(cyc_mode->rect, cyc_op->rect));

    const auto sys_layout = pulse::core::compute_studio_layout(
        pulse::core::kDefaultStudioWidth, pulse::core::kDefaultStudioHeight,
        pulse::core::LayoutMode::StudioCard, true, false, 2, 0.0f, false, 1);
    const auto* voice_filter = find_control(sys_layout, pulse::core::ControlId::ToggleVoiceFilter);
    const auto* player_vol = find_control(sys_layout, pulse::core::ControlId::TogglePlayerVolume);
    const auto* click_thr = find_control(sys_layout, pulse::core::ControlId::ToggleClickThrough);
    const auto* autostart = find_control(sys_layout, pulse::core::ControlId::ToggleAutostart);
    const auto* close_tray_sys = find_control(sys_layout, pulse::core::ControlId::ToggleCloseToTray);
    PULSE_EXPECT_TRUE(voice_filter != nullptr && player_vol != nullptr && click_thr != nullptr &&
                      autostart != nullptr && close_tray_sys != nullptr);
    PULSE_EXPECT_TRUE(close_tray_sys->rect.bottom() <= sys_layout.settings_popover.bottom());
    PULSE_EXPECT_TRUE(!rects_overlap(voice_filter->rect, player_vol->rect));

    const auto strip = pulse::core::compute_studio_layout(
        pulse::core::kStripWidth, pulse::core::kStripHeight,
        pulse::core::LayoutMode::TaskbarStrip, false, false, 0);
    PULSE_EXPECT_TRUE(strip.album_art.w >= 24.0f);
    PULSE_EXPECT_TRUE(strip.title_rect.w >= 110.0f);
    PULSE_EXPECT_TRUE(!rects_overlap(strip.title_rect, strip.micro_spectrum));
    PULSE_EXPECT_TRUE(!rects_overlap(strip.micro_spectrum, find_control(strip, pulse::core::ControlId::PrevTrack)->rect));

    const pulse::core::UiRect bar{100.0f, 20.0f, 200.0f, 14.0f};
    PULSE_EXPECT_NEAR(pulse::core::slider_ratio_from_x(bar, 50.0f), 0.0f, 1e-5);
    PULSE_EXPECT_NEAR(pulse::core::slider_ratio_from_x(bar, 200.0f), 0.5f, 1e-5);
    PULSE_EXPECT_NEAR(pulse::core::slider_ratio_from_x(bar, 350.0f), 1.0f, 1e-5);
    PULSE_EXPECT_EQ(pulse::core::seek_seconds_from_x(bar, 200.0f, 200), static_cast<std::int64_t>(100));
    PULSE_EXPECT_EQ(pulse::core::seek_seconds_from_x(bar, 200.0f, 0), static_cast<std::int64_t>(0));
}
