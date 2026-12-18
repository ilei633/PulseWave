#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pulse::core {

enum class LayoutMode {
    StudioCard = 0,
    MiniTile = 1,
    TaskbarStrip = 2,
};

enum class ControlId {
    None = 0,
    PinTop,
    ToggleDock,
    ToggleSettings,
    Minimize,
    Close,
    DeviceSwitch,
    SeekBar,
    PrevTrack,
    PlayPause,
    NextTrack,
    ModeSpectrum,
    ModeWave,
    ModeOrb,
    ModeMirror,
    ModeSparks,
    ModeAura,
    MuteToggle,
    VolumeBar,
    Theme0,
    Theme1,
    Theme2,
    Theme3,
    Theme4,
    SettingsTabAppearance,
    SettingsTabSystem,
    CycleWindowMode,
    CycleBgOpacity,
    ToggleCloseToTray,
    ToggleVoiceFilter,
    TogglePlayerVolume,
    ToggleGlobalHotkeys,
    ToggleClickThrough,
    ToggleAutostart,
    DeviceItem0 = 100,
};

struct UiRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;

    float right() const noexcept { return x + w; }
    float bottom() const noexcept { return y + h; }
    bool empty() const noexcept { return w <= 0.0f || h <= 0.0f; }
    bool contains(float px, float py) const noexcept {
        return !empty() && px >= x && px <= right() && py >= y && py <= bottom();
    }
};

struct UiControlBox {
    ControlId id = ControlId::None;
    UiRect rect{};
};

struct StudioLayout {
    LayoutMode mode = LayoutMode::StudioCard;
    float width = 460.0f;
    float height = 258.0f;
    float drawer_alpha = 1.0f;
    bool anchor_right = false;

    UiRect tile_card{};
    UiRect source_badge{};
    UiRect device_pill{};
    UiRect album_art{};
    UiRect title_rect{};
    UiRect artist_rect{};
    UiRect time_cur_rect{};
    UiRect seek_bar{};
    UiRect time_total_rect{};
    UiRect visualizer_canvas{};
    UiRect micro_spectrum{};
    UiRect mode_group_rect{};
    UiRect volume_bar{};
    UiRect volume_pct_rect{};

    UiRect settings_popover{};
    UiRect device_popover{};

    std::vector<UiControlBox> hit_boxes;
};

constexpr float kDefaultStudioWidth = 460.0f;
constexpr float kDefaultStudioHeight = 258.0f;
constexpr float kMiniTileCollapsedWidth = 84.0f;
constexpr float kMiniTileExpandedWidth = 340.0f;
constexpr float kMiniTileHeight = 94.0f;
constexpr float kStripWidth = 360.0f;
constexpr float kStripHeight = 44.0f;

StudioLayout compute_studio_layout(float window_w,
                                   float window_h,
                                   LayoutMode mode,
                                   bool settings_open,
                                   bool device_menu_open,
                                   std::size_t device_count,
                                   float expand_t = 0.0f,
                                   bool anchor_right = false,
                                   int settings_tab = 0) noexcept;

ControlId hit_test_layout(const StudioLayout& layout, float px, float py) noexcept;

float slider_ratio_from_x(UiRect bar, float px) noexcept;

std::int64_t seek_seconds_from_x(UiRect bar, float px, std::int64_t duration_seconds) noexcept;

float ease_out_cubic(float t) noexcept;

float step_smooth_value(float current, float target, float dt, float speed) noexcept;

bool should_collapse_to_mini_tile(float width, float height) noexcept;

}  // namespace pulse::core
