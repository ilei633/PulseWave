#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace pulse::core {

struct ColorRgb {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

struct VisualizerTheme {
    std::wstring name;
    ColorRgb background;
    ColorRgb surface;
    ColorRgb canvas;
    ColorRgb control;
    ColorRgb border;
    ColorRgb primary;
    ColorRgb secondary;
    ColorRgb accent;
    ColorRgb text_primary;
    ColorRgb text_secondary;
    ColorRgb text_muted;
    bool adaptive_from_cover = false;
};

std::span<const VisualizerTheme> builtin_themes() noexcept;

VisualizerTheme build_adaptive_theme(ColorRgb cover_accent) noexcept;

ColorRgb extract_dominant_accent(std::span<const std::uint8_t> bgra_pixels,
                                 std::size_t width,
                                 std::size_t height,
                                 ColorRgb fallback = {1.0f, 0.80f, 0.0f}) noexcept;

ColorRgb lerp_color(ColorRgb a, ColorRgb b, float t) noexcept;

}  // namespace pulse::core
