#include "core/app_config.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace pulse::core {

namespace {

std::string_view trim_ws(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) {
        sv.remove_suffix(1);
    }
    return sv;
}

bool parse_int(std::string_view sv, int& out) noexcept {
    sv = trim_ws(sv);
    if (sv.empty()) return false;
    int v = 0;
    const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), v);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size()) return false;
    out = v;
    return true;
}

bool parse_float(std::string_view sv, float& out) noexcept {
    sv = trim_ws(sv);
    if (sv.empty()) return false;
    float v = 0.0f;
    const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), v);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size() || !std::isfinite(v)) {
        return false;
    }
    out = v;
    return true;
}

bool parse_bool(std::string_view sv, bool& out) noexcept {
    sv = trim_ws(sv);
    if (sv == "1" || sv == "true" || sv == "yes") {
        out = true;
        return true;
    }
    if (sv == "0" || sv == "false" || sv == "no") {
        out = false;
        return true;
    }
    return false;
}

void append_kv_int(std::string& out, std::string_view key, int val) {
    char buf[32]{};
    const auto res = std::to_chars(buf, buf + sizeof(buf), val);
    out.append(key);
    out.push_back('=');
    out.append(buf, res.ptr);
    out.push_back('\n');
}

void append_kv_float(std::string& out, std::string_view key, float val) {
    char buf[32]{};
    const auto res = std::to_chars(buf, buf + sizeof(buf), val, std::chars_format::fixed, 3);
    out.append(key);
    out.push_back('=');
    out.append(buf, res.ptr);
    out.push_back('\n');
}

void append_kv_bool(std::string& out, std::string_view key, bool val) {
    out.append(key);
    out.push_back('=');
    out.push_back(val ? '1' : '0');
    out.push_back('\n');
}

}  // namespace

std::string serialize_config(const AppConfig& cfg) {
    std::string out;
    out.reserve(384);
    append_kv_int(out, "theme_index", cfg.theme_index);
    append_kv_int(out, "visualizer_mode", cfg.visualizer_mode);
    append_kv_int(out, "layout_mode", cfg.layout_mode);
    append_kv_float(out, "studio_width", cfg.studio_width);
    append_kv_float(out, "studio_height", cfg.studio_height);
    append_kv_bool(out, "has_position", cfg.has_position);
    append_kv_int(out, "window_x", cfg.window_x);
    append_kv_int(out, "window_y", cfg.window_y);
    append_kv_bool(out, "always_on_top", cfg.always_on_top);
    append_kv_bool(out, "close_to_tray", cfg.close_to_tray);
    append_kv_bool(out, "voice_filter_enabled", cfg.voice_filter_enabled);
    append_kv_bool(out, "player_volume_only", cfg.player_volume_only);
    append_kv_bool(out, "global_hotkeys_enabled", cfg.global_hotkeys_enabled);
    append_kv_bool(out, "click_through", cfg.click_through);
    append_kv_float(out, "bg_opacity", cfg.bg_opacity);
    return out;
}

AppConfig parse_config(std::string_view text) noexcept {
    AppConfig cfg{};
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string_view line = trim_ws(
            nl == std::string_view::npos ? text.substr(pos) : text.substr(pos, nl - pos));
        pos = (nl == std::string_view::npos) ? text.size() : (nl + 1);

        if (line.empty() || line.front() == '#' || line.front() == ';') {
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::string_view key = trim_ws(line.substr(0, eq));
        const std::string_view val = trim_ws(line.substr(eq + 1));

        if (key == "theme_index") parse_int(val, cfg.theme_index);
        else if (key == "visualizer_mode") parse_int(val, cfg.visualizer_mode);
        else if (key == "layout_mode") parse_int(val, cfg.layout_mode);
        else if (key == "studio_width") parse_float(val, cfg.studio_width);
        else if (key == "studio_height") parse_float(val, cfg.studio_height);
        else if (key == "has_position") parse_bool(val, cfg.has_position);
        else if (key == "window_x") parse_int(val, cfg.window_x);
        else if (key == "window_y") parse_int(val, cfg.window_y);
        else if (key == "always_on_top") parse_bool(val, cfg.always_on_top);
        else if (key == "close_to_tray") parse_bool(val, cfg.close_to_tray);
        else if (key == "voice_filter_enabled") parse_bool(val, cfg.voice_filter_enabled);
        else if (key == "player_volume_only") parse_bool(val, cfg.player_volume_only);
        else if (key == "global_hotkeys_enabled") parse_bool(val, cfg.global_hotkeys_enabled);
        else if (key == "click_through") parse_bool(val, cfg.click_through);
        else if (key == "bg_opacity") parse_float(val, cfg.bg_opacity);
    }

    cfg.theme_index = std::clamp(cfg.theme_index, 0, 4);
    cfg.visualizer_mode = std::clamp(cfg.visualizer_mode, 0, 5);
    cfg.layout_mode = std::clamp(cfg.layout_mode, 0, 2);
    cfg.studio_width = std::clamp(cfg.studio_width, 330.0f, 1100.0f);
    cfg.studio_height = std::clamp(cfg.studio_height, 175.0f, 640.0f);
    cfg.bg_opacity = std::clamp(cfg.bg_opacity, 0.45f, 1.0f);
    return cfg;
}

float compute_marquee_offset(float content_width,
                             float container_width,
                             float elapsed_seconds,
                             float speed_px_per_sec) noexcept {
    if (content_width <= container_width + 1.0f || container_width <= 0.0f || speed_px_per_sec <= 0.0f) {
        return 0.0f;
    }
    const float max_shift = content_width - container_width;
    constexpr float kPauseStart = 1.8f;
    constexpr float kPauseEnd = 1.2f;
    const float travel = max_shift / speed_px_per_sec;
    const float cycle = kPauseStart + travel + kPauseEnd + travel;
    if (cycle <= 0.0f) {
        return 0.0f;
    }

    const float t = std::fmod(std::max(0.0f, elapsed_seconds), cycle);
    if (t < kPauseStart) {
        return 0.0f;
    }
    if (t < kPauseStart + travel) {
        const float p = (t - kPauseStart) / travel;
        const float smooth = p * p * (3.0f - 2.0f * p);
        return max_shift * smooth;
    }
    if (t < kPauseStart + travel + kPauseEnd) {
        return max_shift;
    }
    const float p = (t - (kPauseStart + travel + kPauseEnd)) / travel;
    const float smooth = p * p * (3.0f - 2.0f * p);
    return max_shift * (1.0f - smooth);
}

}  // namespace pulse::core
