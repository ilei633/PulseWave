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
        520.0f, 296.0f, pulse::core::LayoutMode::StudioCard, false, false, 2);

    PULSE_EXPECT_TRUE(layout.album_art.w >= 60.0f);
    PULSE_EXPECT_TRUE(layout.seek_bar.w >= 140.0f);
    PULSE_EXPECT_TRUE(layout.visualizer_canvas.w >= 460.0f);
    PULSE_EXPECT_TRUE(layout.visualizer_canvas.h >= 90.0f);
    PULSE_EXPECT_TRUE(!rects_overlap(layout.device_pill, find_control(layout, pulse::core::ControlId::PinTop)->rect));
    PULSE_EXPECT_TRUE(!rects_overlap(layout.seek_bar, find_control(layout, pulse::core::ControlId::PrevTrack)->rect));
    PULSE_EXPECT_TRUE(!rects_overlap(layout.mode_group_rect, layout.volume_bar));
    PULSE_EXPECT_TRUE(layout.volume_pct_rect.right() <= 510.0f);

    const auto* play_box = find_control(layout, pulse::core::ControlId::PlayPause);
    PULSE_EXPECT_TRUE(play_box != nullptr);
    PULSE_EXPECT_EQ(
        static_cast<int>(pulse::core::hit_test_layout(
            layout, play_box->rect.x + play_box->rect.w * 0.5f, play_box->rect.y + play_box->rect.h * 0.5f)),
        static_cast<int>(pulse::core::ControlId::PlayPause));
}

PULSE_TEST("slim_dock_layout_fits_compact_strip_and_micro_spectrum") {
    const auto dock = pulse::core::compute_studio_layout(
        520.0f, 68.0f, pulse::core::LayoutMode::SlimDock, false, false, 1);

    PULSE_EXPECT_TRUE(dock.album_art.bottom() <= 68.0f);
    PULSE_EXPECT_TRUE(dock.micro_spectrum.w >= 64.0f);
    PULSE_EXPECT_TRUE(!rects_overlap(dock.title_rect, dock.micro_spectrum));
    const auto* prev = find_control(dock, pulse::core::ControlId::PrevTrack);
    PULSE_EXPECT_TRUE(prev != nullptr);
    PULSE_EXPECT_TRUE(!rects_overlap(dock.micro_spectrum, prev->rect));
}

PULSE_TEST("popover_captures_clicks_above_underlying_controls_and_slider_math") {
    const auto layout = pulse::core::compute_studio_layout(
        520.0f, 296.0f, pulse::core::LayoutMode::StudioCard, true, false, 2);

    PULSE_EXPECT_TRUE(!layout.settings_popover.empty());
    const auto* theme2 = find_control(layout, pulse::core::ControlId::Theme2);
    PULSE_EXPECT_TRUE(theme2 != nullptr);
    PULSE_EXPECT_TRUE(layout.settings_popover.contains(theme2->rect.x + 4.0f, theme2->rect.y + 4.0f));
    PULSE_EXPECT_EQ(
        static_cast<int>(pulse::core::hit_test_layout(
            layout, theme2->rect.x + 4.0f, theme2->rect.y + 4.0f)),
        static_cast<int>(pulse::core::ControlId::Theme2));

    const pulse::core::UiRect bar{100.0f, 20.0f, 200.0f, 14.0f};
    PULSE_EXPECT_NEAR(pulse::core::slider_ratio_from_x(bar, 50.0f), 0.0f, 1e-5);
    PULSE_EXPECT_NEAR(pulse::core::slider_ratio_from_x(bar, 200.0f), 0.5f, 1e-5);
    PULSE_EXPECT_NEAR(pulse::core::slider_ratio_from_x(bar, 350.0f), 1.0f, 1e-5);
    PULSE_EXPECT_EQ(pulse::core::seek_seconds_from_x(bar, 200.0f, 200), static_cast<std::int64_t>(100));
    PULSE_EXPECT_EQ(pulse::core::seek_seconds_from_x(bar, 200.0f, 0), static_cast<std::int64_t>(0));
}
