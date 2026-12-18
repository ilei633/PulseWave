#pragma once

#include <string>
#include <string_view>

namespace pulse::core {

struct AppConfig {
    int theme_index = 0;            // 0..4
    int visualizer_mode = 0;        // 0..5
    int layout_mode = 0;            // 0=StudioCard, 1=MiniTile, 2=TaskbarStrip
    float studio_width = 460.0f;
    float studio_height = 258.0f;
    bool has_position = false;
    int window_x = 0;
    int window_y = 0;
    bool always_on_top = false;
    bool close_to_tray = false;
    bool voice_filter_enabled = true;
    bool player_volume_only = true;
    bool global_hotkeys_enabled = true;
    bool click_through = false;
    float bg_opacity = 0.98f;       // 0.45f..1.0f
};

/// Serializes AppConfig into deterministic locale-independent UTF-8 key=value lines.
std::string serialize_config(const AppConfig& cfg);

/// Parses key=value config text safely, clamping invalid or out-of-range values to safe bounds.
AppConfig parse_config(std::string_view text) noexcept;

/// Computes smooth ping-pong horizontal scroll offset (>= 0) when content exceeds container width.
float compute_marquee_offset(float content_width,
                             float container_width,
                             float elapsed_seconds,
                             float speed_px_per_sec = 22.0f) noexcept;

}  // namespace pulse::core
