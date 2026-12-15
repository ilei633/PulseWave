#include "core/ui_layout.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace pulse::core {

StudioLayout compute_studio_layout(float window_w,
                                   float window_h,
                                   LayoutMode mode,
                                   bool settings_open,
                                   bool device_menu_open,
                                   std::size_t device_count) noexcept {
    StudioLayout out;
    out.mode = mode;

    if (mode == LayoutMode::SlimDock) {
        const float w = std::max(440.0f, window_w);
        const float h = std::max(64.0f, window_h);
        out.width = w;
        out.height = h;

        const float pad = 14.0f;
        const float art_s = 44.0f;
        out.album_art = {pad, (h - art_s) * 0.5f, art_s, art_s};

        // Right-side controls: [Prev] [Play] [Next] [Mute] [Expand]
        float rx = w - pad;
        auto push_btn = [&](ControlId id, float bw, float bh) {
            rx -= bw;
            out.hit_boxes.push_back({id, {rx, (h - bh) * 0.5f, bw, bh}});
            rx -= 4.0f;
        };
        push_btn(ControlId::ToggleDock, 28.0f, 28.0f);
        push_btn(ControlId::MuteToggle, 28.0f, 28.0f);
        push_btn(ControlId::NextTrack, 28.0f, 28.0f);
        push_btn(ControlId::PlayPause, 32.0f, 32.0f);
        push_btn(ControlId::PrevTrack, 28.0f, 28.0f);

        const float spec_w = 84.0f;
        const float spec_h = 28.0f;
        out.micro_spectrum = {rx - spec_w - 8.0f, (h - spec_h) * 0.5f, spec_w, spec_h};

        const float text_x = out.album_art.right() + 12.0f;
        const float text_w = std::max(60.0f, out.micro_spectrum.x - text_x - 10.0f);
        out.title_rect = {text_x, (h - art_s) * 0.5f + 2.0f, text_w, 20.0f};
        out.artist_rect = {text_x, out.title_rect.bottom() + 2.0f, text_w, 18.0f};
        return out;
    }

    // Studio Card mode (resizable, default 520x296)
    const float w = std::max(460.0f, window_w);
    const float h = std::max(250.0f, window_h);
    out.width = w;
    out.height = h;

    constexpr float kPad = 16.0f;

    // 1. Overlays (added first so hit_test_layout prefers visible popovers)
    if (settings_open) {
        constexpr float kPopW = 266.0f;
        constexpr float kPopH = 228.0f;
        const float px = std::max(kPad, w - kPad - kPopW);
        const float py = 44.0f;
        out.settings_popover = {px, py, kPopW, kPopH};

        // 5 theme chips across 2 rows inside popover
        const float inner_x = px + 14.0f;
        const float inner_w = kPopW - 28.0f;
        const float chip_w = (inner_w - 12.0f) / 3.0f;
        const float chip_h = 24.0f;
        const std::array<ControlId, 5> theme_ids{
            ControlId::Theme0, ControlId::Theme1, ControlId::Theme2,
            ControlId::Theme3, ControlId::Theme4,
        };
        for (std::size_t i = 0; i < theme_ids.size(); ++i) {
            const float row = static_cast<float>(i / 3);
            const float col = static_cast<float>(i % 3);
            out.hit_boxes.push_back({
                theme_ids[i],
                {inner_x + col * (chip_w + 6.0f), py + 32.0f + row * (chip_h + 6.0f), chip_w, chip_h},
            });
        }

        // 3 toggle rows inside popover
        const float toggle_y0 = py + 116.0f;
        out.hit_boxes.push_back({ControlId::PinTop, {inner_x, toggle_y0, inner_w, 26.0f}});
        out.hit_boxes.push_back({ControlId::ToggleDock, {inner_x, toggle_y0 + 30.0f, inner_w, 26.0f}});
        out.hit_boxes.push_back({ControlId::ToggleCloseToTray, {inner_x, toggle_y0 + 60.0f, inner_w, 26.0f}});
    } else if (device_menu_open && device_count > 0) {
        const std::size_t rows = std::min<std::size_t>(device_count, 6);
        const float pop_w = std::min(280.0f, w - kPad * 2.0f);
        const float pop_h = 12.0f + static_cast<float>(rows) * 28.0f;
        const float px = 128.0f;
        const float py = 42.0f;
        out.device_popover = {px, py, pop_w, pop_h};
        for (std::size_t i = 0; i < rows; ++i) {
            out.hit_boxes.push_back({
                static_cast<ControlId>(static_cast<int>(ControlId::DeviceItem0) + static_cast<int>(i)),
                {px + 6.0f, py + 6.0f + static_cast<float>(i) * 28.0f, pop_w - 12.0f, 26.0f},
            });
        }
    }

    // 2. Top chrome bar (y = 12..40)
    float rx = w - kPad;
    auto push_top_icon = [&](ControlId id) {
        rx -= 28.0f;
        out.hit_boxes.push_back({id, {rx, 12.0f, 28.0f, 28.0f}});
        rx -= 2.0f;
    };
    push_top_icon(ControlId::Close);
    push_top_icon(ControlId::Minimize);
    push_top_icon(ControlId::ToggleSettings);
    push_top_icon(ControlId::ToggleDock);
    push_top_icon(ControlId::PinTop);

    out.source_badge = {kPad, 13.0f, 108.0f, 26.0f};
    const float dev_x = out.source_badge.right() + 8.0f;
    const float dev_max_w = std::max(80.0f, rx - dev_x - 10.0f);
    out.device_pill = {dev_x, 13.0f, std::min(190.0f, dev_max_w), 26.0f};
    out.hit_boxes.push_back({ControlId::DeviceSwitch, out.device_pill});

    // 3. Player Row (y = 50..114)
    out.album_art = {kPad, 50.0f, 64.0f, 64.0f};

    float tx = w - kPad;
    tx -= 28.0f;
    out.hit_boxes.push_back({ControlId::NextTrack, {tx, 68.0f, 28.0f, 28.0f}});
    tx -= 4.0f + 36.0f;
    out.hit_boxes.push_back({ControlId::PlayPause, {tx, 64.0f, 36.0f, 36.0f}});
    tx -= 4.0f + 28.0f;
    out.hit_boxes.push_back({ControlId::PrevTrack, {tx, 68.0f, 28.0f, 28.0f}});

    const float meta_x = out.album_art.right() + 14.0f;
    const float meta_right = tx - 14.0f;
    const float meta_w = std::max(120.0f, meta_right - meta_x);
    out.title_rect = {meta_x, 51.0f, meta_w, 20.0f};
    out.artist_rect = {meta_x, 73.0f, meta_w, 18.0f};

    constexpr float kTimeW = 36.0f;
    out.time_cur_rect = {meta_x, 95.0f, kTimeW, 16.0f};
    out.time_total_rect = {meta_right - kTimeW, 95.0f, kTimeW, 16.0f};
    out.seek_bar = {
        out.time_cur_rect.right() + 6.0f,
        95.0f,
        std::max(40.0f, out.time_total_rect.x - 6.0f - (out.time_cur_rect.right() + 6.0f)),
        16.0f,
    };
    out.hit_boxes.push_back({ControlId::SeekBar, out.seek_bar});

    // 4. Footer Bar (y = h - 42 .. h - 14)
    const float foot_y = h - 42.0f;
    constexpr float kTabW = 60.0f;
    constexpr float kTabGap = 2.0f;
    constexpr float kSegPad = 2.0f;
    const float seg_w = kSegPad * 2.0f + kTabW * 4.0f + kTabGap * 3.0f;
    out.mode_group_rect = {kPad, foot_y, seg_w, 28.0f};

    const std::array<ControlId, 4> mode_ids{
        ControlId::ModeSpectrum,
        ControlId::ModeWave,
        ControlId::ModeOrb,
        ControlId::ModeMirror,
    };
    for (std::size_t i = 0; i < mode_ids.size(); ++i) {
        out.hit_boxes.push_back({
            mode_ids[i],
            {kPad + kSegPad + static_cast<float>(i) * (kTabW + kTabGap), foot_y + kSegPad, kTabW, 24.0f},
        });
    }

    // Volume cluster on bottom-right
    out.volume_pct_rect = {w - kPad - 34.0f, foot_y, 34.0f, 28.0f};
    const float vol_bar_w = std::min(84.0f, std::max(54.0f, w * 0.14f));
    out.volume_bar = {out.volume_pct_rect.x - 6.0f - vol_bar_w, foot_y + 7.0f, vol_bar_w, 14.0f};
    out.hit_boxes.push_back({ControlId::VolumeBar, out.volume_bar});
    out.hit_boxes.push_back({ControlId::MuteToggle, {out.volume_bar.x - 6.0f - 26.0f, foot_y + 1.0f, 26.0f, 26.0f}});

    // 5. Visualizer Canvas (y = 126 .. foot_y - 12)
    const float canvas_top = 126.0f;
    const float canvas_bottom = foot_y - 12.0f;
    out.visualizer_canvas = {kPad, canvas_top, w - kPad * 2.0f, std::max(48.0f, canvas_bottom - canvas_top)};

    return out;
}

ControlId hit_test_layout(const StudioLayout& layout, float px, float py) noexcept {
    // Popover swallows clicks inside its bounds before checking underlying controls
    if (!layout.settings_popover.empty() && layout.settings_popover.contains(px, py)) {
        for (const auto& box : layout.hit_boxes) {
            if (layout.settings_popover.contains(box.rect.x + 1.0f, box.rect.y + 1.0f) &&
                box.rect.contains(px, py)) {
                return box.id;
            }
        }
        return ControlId::None;
    }

    if (!layout.device_popover.empty() && layout.device_popover.contains(px, py)) {
        for (const auto& box : layout.hit_boxes) {
            if (layout.device_popover.contains(box.rect.x + 1.0f, box.rect.y + 1.0f) &&
                box.rect.contains(px, py)) {
                return box.id;
            }
        }
        return ControlId::None;
    }

    for (const auto& box : layout.hit_boxes) {
        if (box.rect.contains(px, py)) {
            return box.id;
        }
    }
    return ControlId::None;
}

float slider_ratio_from_x(UiRect bar, float px) noexcept {
    if (bar.w <= 1e-4f) {
        return 0.0f;
    }
    return std::clamp((px - bar.x) / bar.w, 0.0f, 1.0f);
}

std::int64_t seek_seconds_from_x(UiRect bar, float px, std::int64_t duration_seconds) noexcept {
    if (duration_seconds <= 0) {
        return 0;
    }
    const float ratio = slider_ratio_from_x(bar, px);
    return std::clamp(
        static_cast<std::int64_t>(std::llround(static_cast<double>(duration_seconds) * ratio)),
        std::int64_t{0},
        duration_seconds);
}

}  // namespace pulse::core
