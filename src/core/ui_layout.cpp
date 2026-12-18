#include "core/ui_layout.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace pulse::core {

float ease_out_cubic(float t) noexcept {
    const float c = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - c;
    return 1.0f - inv * inv * inv;
}

float step_smooth_value(float current, float target, float dt, float speed) noexcept {
    if (dt <= 0.0f || speed <= 0.0f) {
        return target;
    }
    const float alpha = 1.0f - std::exp(-speed * dt);
    const float next = current + (target - current) * alpha;
    if (std::fabs(target - next) < 1e-3f) {
        return target;
    }
    return next;
}

bool should_collapse_to_mini_tile(float width, float height) noexcept {
    return width < 380.0f || height < 205.0f;
}

StudioLayout compute_studio_layout(float window_w,
                                   float window_h,
                                   LayoutMode mode,
                                   bool settings_open,
                                   bool device_menu_open,
                                   std::size_t device_count,
                                   float expand_t,
                                   bool anchor_right,
                                   int settings_tab) noexcept {
    StudioLayout out;
    out.mode = mode;
    out.anchor_right = anchor_right;

    if (mode == LayoutMode::TaskbarStrip) {
        const float w = kStripWidth;
        const float h = kStripHeight;
        out.width = w;
        out.height = h;
        out.drawer_alpha = 1.0f;
        out.album_art = {8.0f, 8.0f, 28.0f, 28.0f};
        out.title_rect = {44.0f, 12.0f, 130.0f, 20.0f};
        out.micro_spectrum = {180.0f, 13.0f, 34.0f, 18.0f};
        out.hit_boxes.push_back({ControlId::PrevTrack, {220.0f, 10.0f, 24.0f, 24.0f}});
        out.hit_boxes.push_back({ControlId::PlayPause, {246.0f, 9.0f, 26.0f, 26.0f}});
        out.hit_boxes.push_back({ControlId::NextTrack, {274.0f, 10.0f, 24.0f, 24.0f}});
        out.hit_boxes.push_back({ControlId::ToggleDock, {302.0f, 10.0f, 24.0f, 24.0f}});
        out.hit_boxes.push_back({ControlId::Close, {328.0f, 10.0f, 24.0f, 24.0f}});
        return out;
    }

    if (mode == LayoutMode::MiniTile) {
        const float t = std::clamp(expand_t, 0.0f, 1.0f);
        const float w = std::max(kMiniTileCollapsedWidth, window_w);
        const float h = kMiniTileHeight;
        out.width = w;
        out.height = h;
        out.drawer_alpha = std::clamp((t - 0.22f) / 0.78f, 0.0f, 1.0f);

        const float tile_x = anchor_right ? (w - kMiniTileCollapsedWidth) : 0.0f;
        out.tile_card = {tile_x, 0.0f, kMiniTileCollapsedWidth, h};
        out.album_art = {tile_x + 10.0f, 8.0f + 7.0f * out.drawer_alpha, 64.0f, 64.0f};

        if (out.drawer_alpha <= 0.01f) {
            out.title_rect = {tile_x + 6.0f, out.album_art.bottom() + 2.0f, 72.0f, 16.0f};
            return out;
        }

        const float x0 = anchor_right ? 12.0f : (tile_x + kMiniTileCollapsedWidth + 10.0f);
        const float x1 = anchor_right ? (tile_x - 10.0f) : (w - 12.0f);
        const float dw = std::max(80.0f, x1 - x0);

        // Top drawer row: title + artist on left, 3 compact 24x24 icons on right
        float rx = x1;
        auto push_top_btn = [&](ControlId id) {
            rx -= 24.0f;
            out.hit_boxes.push_back({id, {rx, 8.0f, 24.0f, 24.0f}});
            rx -= 2.0f;
        };
        push_top_btn(ControlId::Close);
        push_top_btn(ControlId::ToggleDock);
        push_top_btn(ControlId::PinTop);

        const float text_w = std::max(40.0f, rx - x0 - 6.0f);
        out.title_rect = {x0, 9.0f, text_w, 17.0f};
        out.artist_rect = {x0, 27.0f, text_w, 15.0f};

        // Middle row: interactive Seekbar
        constexpr float kTimeW = 34.0f;
        out.time_cur_rect = {x0, 44.0f, kTimeW, 13.0f};
        out.time_total_rect = {x1 - kTimeW, 44.0f, kTimeW, 13.0f};
        out.seek_bar = {
            out.time_cur_rect.right() + 4.0f,
            44.0f,
            std::max(28.0f, out.time_total_rect.x - 4.0f - (out.time_cur_rect.right() + 4.0f)),
            13.0f,
        };
        out.hit_boxes.push_back({ControlId::SeekBar, out.seek_bar});

        // Bottom row: Transport + Micro spectrum + Volume
        const float bot_y = 61.0f;
        out.hit_boxes.push_back({ControlId::PrevTrack, {x0, bot_y + 2.0f, 24.0f, 24.0f}});
        out.hit_boxes.push_back({ControlId::PlayPause, {x0 + 26.0f, bot_y, 28.0f, 28.0f}});
        out.hit_boxes.push_back({ControlId::NextTrack, {x0 + 56.0f, bot_y + 2.0f, 24.0f, 24.0f}});

        out.volume_pct_rect = {x1 - 30.0f, bot_y + 2.0f, 30.0f, 24.0f};
        const float vol_w = std::min(58.0f, std::max(48.0f, dw * 0.22f));
        out.volume_bar = {out.volume_pct_rect.x - 4.0f - vol_w, bot_y + 7.0f, vol_w, 14.0f};
        out.hit_boxes.push_back({ControlId::VolumeBar, out.volume_bar});
        out.hit_boxes.push_back({ControlId::MuteToggle, {out.volume_bar.x - 2.0f - 22.0f, bot_y + 3.0f, 22.0f, 22.0f}});

        const float spec_x = x0 + 84.0f;
        const float spec_right = out.volume_bar.x - 28.0f;
        out.micro_spectrum = {spec_x, bot_y + 5.0f, std::max(0.0f, spec_right - spec_x), 18.0f};
        return out;
    }

    // Studio Card mode (resizable; default 460x258)
    const float w = std::max(330.0f, window_w);
    const float h = std::max(175.0f, window_h);
    out.width = w;
    out.height = h;
    out.drawer_alpha = 1.0f;

    constexpr float kPad = 14.0f;

    if (settings_open) {
        constexpr float kPopW = 256.0f;
        constexpr float kPopH = 214.0f;
        const float px = std::max(kPad, w - kPad - kPopW);
        const float py = 36.0f;
        out.settings_popover = {px, py, kPopW, kPopH};

        const float inner_x = px + 12.0f;
        const float inner_w = kPopW - 24.0f;
        const float tab_w = (inner_w - 6.0f) * 0.5f;
        out.hit_boxes.push_back({ControlId::SettingsTabAppearance, {inner_x, py + 8.0f, tab_w, 22.0f}});
        out.hit_boxes.push_back({ControlId::SettingsTabSystem, {inner_x + tab_w + 6.0f, py + 8.0f, tab_w, 22.0f}});

        if (settings_tab == 0) {
            const float chip_w = (inner_w - 12.0f) / 3.0f;
            const float chip_h = 21.0f;
            const std::array<ControlId, 5> theme_ids{
                ControlId::Theme0, ControlId::Theme1, ControlId::Theme2,
                ControlId::Theme3, ControlId::Theme4,
            };
            for (std::size_t i = 0; i < theme_ids.size(); ++i) {
                const float row = static_cast<float>(i / 3);
                const float col = static_cast<float>(i % 3);
                out.hit_boxes.push_back({
                    theme_ids[i],
                    {inner_x + col * (chip_w + 6.0f), py + 52.0f + row * (chip_h + 5.0f), chip_w, chip_h},
                });
            }

            const float row_y0 = py + 122.0f;
            out.hit_boxes.push_back({ControlId::CycleWindowMode, {inner_x, row_y0, inner_w, 24.0f}});
            out.hit_boxes.push_back({ControlId::CycleBgOpacity, {inner_x, row_y0 + 26.0f, inner_w, 24.0f}});
            out.hit_boxes.push_back({ControlId::PinTop, {inner_x, row_y0 + 52.0f, inner_w, 24.0f}});
        } else {
            const float row_y0 = py + 38.0f;
            constexpr float kStep = 27.0f;
            out.hit_boxes.push_back({ControlId::ToggleVoiceFilter, {inner_x, row_y0, inner_w, 24.0f}});
            out.hit_boxes.push_back({ControlId::TogglePlayerVolume, {inner_x, row_y0 + kStep, inner_w, 24.0f}});
            out.hit_boxes.push_back({ControlId::ToggleGlobalHotkeys, {inner_x, row_y0 + kStep * 2.0f, inner_w, 24.0f}});
            out.hit_boxes.push_back({ControlId::ToggleClickThrough, {inner_x, row_y0 + kStep * 3.0f, inner_w, 24.0f}});
            out.hit_boxes.push_back({ControlId::ToggleAutostart, {inner_x, row_y0 + kStep * 4.0f, inner_w, 24.0f}});
            out.hit_boxes.push_back({ControlId::ToggleCloseToTray, {inner_x, row_y0 + kStep * 5.0f, inner_w, 24.0f}});
        }
    } else if (device_menu_open && device_count > 0) {
        const std::size_t rows = std::min<std::size_t>(device_count, 6);
        const float pop_w = std::min(260.0f, w - kPad * 2.0f);
        const float pop_h = 10.0f + static_cast<float>(rows) * 26.0f;
        const float px = 122.0f;
        const float py = 38.0f;
        out.device_popover = {px, py, pop_w, pop_h};
        for (std::size_t i = 0; i < rows; ++i) {
            out.hit_boxes.push_back({
                static_cast<ControlId>(static_cast<int>(ControlId::DeviceItem0) + static_cast<int>(i)),
                {px + 5.0f, py + 5.0f + static_cast<float>(i) * 26.0f, pop_w - 10.0f, 24.0f},
            });
        }
    }

    float rx = w - kPad;
    auto push_top_icon = [&](ControlId id) {
        rx -= 26.0f;
        out.hit_boxes.push_back({id, {rx, 10.0f, 26.0f, 26.0f}});
        rx -= 2.0f;
    };
    push_top_icon(ControlId::Close);
    push_top_icon(ControlId::Minimize);
    push_top_icon(ControlId::ToggleSettings);
    push_top_icon(ControlId::ToggleDock);
    push_top_icon(ControlId::PinTop);

    out.source_badge = {kPad, 11.0f, 102.0f, 24.0f};
    const float dev_x = out.source_badge.right() + 6.0f;
    const float dev_max_w = std::max(54.0f, rx - dev_x - 8.0f);
    out.device_pill = {dev_x, 11.0f, std::min(170.0f, dev_max_w), 24.0f};
    out.hit_boxes.push_back({ControlId::DeviceSwitch, out.device_pill});

    out.album_art = {kPad, 43.0f, 58.0f, 58.0f};

    float tx = w - kPad;
    tx -= 26.0f;
    out.hit_boxes.push_back({ControlId::NextTrack, {tx, 59.0f, 26.0f, 26.0f}});
    tx -= 4.0f + 34.0f;
    out.hit_boxes.push_back({ControlId::PlayPause, {tx, 55.0f, 34.0f, 34.0f}});
    tx -= 4.0f + 26.0f;
    out.hit_boxes.push_back({ControlId::PrevTrack, {tx, 59.0f, 26.0f, 26.0f}});

    const float meta_x = out.album_art.right() + 12.0f;
    const float meta_right = tx - 12.0f;
    const float meta_w = std::max(72.0f, meta_right - meta_x);
    out.title_rect = {meta_x, 44.0f, meta_w, 19.0f};
    out.artist_rect = {meta_x, 64.0f, meta_w, 17.0f};

    constexpr float kTimeW = 34.0f;
    out.time_cur_rect = {meta_x, 84.0f, kTimeW, 15.0f};
    out.time_total_rect = {meta_right - kTimeW, 84.0f, kTimeW, 15.0f};
    out.seek_bar = {
        out.time_cur_rect.right() + 6.0f,
        84.0f,
        std::max(28.0f, out.time_total_rect.x - 6.0f - (out.time_cur_rect.right() + 6.0f)),
        15.0f,
    };
    out.hit_boxes.push_back({ControlId::SeekBar, out.seek_bar});

    const float foot_y = h - 38.0f;
    out.volume_pct_rect = {w - kPad - 32.0f, foot_y, 32.0f, 26.0f};
    const float vol_bar_w = std::min(72.0f, std::max(40.0f, w * 0.13f));
    out.volume_bar = {out.volume_pct_rect.x - 6.0f - vol_bar_w, foot_y + 6.0f, vol_bar_w, 14.0f};
    out.hit_boxes.push_back({ControlId::VolumeBar, out.volume_bar});
    const float mute_x = out.volume_bar.x - 4.0f - 24.0f;
    out.hit_boxes.push_back({ControlId::MuteToggle, {mute_x, foot_y + 1.0f, 24.0f, 24.0f}});

    constexpr float kTabGap = 2.0f;
    constexpr float kSegPad = 2.0f;
    const float max_seg_w = std::max(140.0f, mute_x - 8.0f - kPad);
    const float tab_w = std::min(46.0f, std::max(22.0f, (max_seg_w - kSegPad * 2.0f - kTabGap * 5.0f) / 6.0f));
    const float seg_w = kSegPad * 2.0f + tab_w * 6.0f + kTabGap * 5.0f;
    out.mode_group_rect = {kPad, foot_y, seg_w, 26.0f};

    const std::array<ControlId, 6> mode_ids{
        ControlId::ModeSpectrum,
        ControlId::ModeWave,
        ControlId::ModeOrb,
        ControlId::ModeMirror,
        ControlId::ModeSparks,
        ControlId::ModeAura,
    };
    for (std::size_t i = 0; i < mode_ids.size(); ++i) {
        out.hit_boxes.push_back({
            mode_ids[i],
            {kPad + kSegPad + static_cast<float>(i) * (tab_w + kTabGap), foot_y + kSegPad, tab_w, 22.0f},
        });
    }

    const float canvas_top = 112.0f;
    const float canvas_bottom = foot_y - 10.0f;
    out.visualizer_canvas = {kPad, canvas_top, w - kPad * 2.0f, std::max(36.0f, canvas_bottom - canvas_top)};

    return out;
}

ControlId hit_test_layout(const StudioLayout& layout, float px, float py) noexcept {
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
