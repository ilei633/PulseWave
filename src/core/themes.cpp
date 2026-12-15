#include "core/themes.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace pulse::core {

namespace {

constexpr ColorRgb hex_rgb(std::uint32_t rgb) noexcept {
    return {
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
    };
}

ColorRgb clamp_rgb(ColorRgb c) noexcept {
    return {
        std::clamp(c.r, 0.0f, 1.0f),
        std::clamp(c.g, 0.0f, 1.0f),
        std::clamp(c.b, 0.0f, 1.0f),
    };
}

}  // namespace

std::span<const VisualizerTheme> builtin_themes() noexcept {
    static const std::array<VisualizerTheme, 5> kThemes = {{
        {
            L"Яндекс",
            hex_rgb(0x131418),
            hex_rgb(0x1B1D24),
            hex_rgb(0x0E0F13),
            hex_rgb(0x252833),
            hex_rgb(0x2A2D38),
            hex_rgb(0xFFCC00),
            hex_rgb(0x9CA3AF),
            hex_rgb(0xFFE066),
            hex_rgb(0xF3F4F6),
            hex_rgb(0x9CA3AF),
            hex_rgb(0x6B7280),
            false,
        },
        {
            L"Графит",
            hex_rgb(0x131418),
            hex_rgb(0x1B1D24),
            hex_rgb(0x0E0F13),
            hex_rgb(0x252833),
            hex_rgb(0x2A2D38),
            hex_rgb(0xE5E7EB),
            hex_rgb(0x6B7280),
            hex_rgb(0xF9FAFB),
            hex_rgb(0xF3F4F6),
            hex_rgb(0x9CA3AF),
            hex_rgb(0x6B7280),
            false,
        },
        {
            L"Обложка",
            hex_rgb(0x131418),
            hex_rgb(0x1B1D24),
            hex_rgb(0x0E0F13),
            hex_rgb(0x252833),
            hex_rgb(0x2A2D38),
            hex_rgb(0xFFCC00),
            hex_rgb(0x9CA3AF),
            hex_rgb(0xFFE066),
            hex_rgb(0xF3F4F6),
            hex_rgb(0x9CA3AF),
            hex_rgb(0x6B7280),
            true,
        },
        {
            L"Лёд",
            hex_rgb(0x11141B),
            hex_rgb(0x181D27),
            hex_rgb(0x0C0F14),
            hex_rgb(0x232A38),
            hex_rgb(0x293244),
            hex_rgb(0x38BDF8),
            hex_rgb(0x64748B),
            hex_rgb(0xBAE6FD),
            hex_rgb(0xF1F5F9),
            hex_rgb(0x94A3B8),
            hex_rgb(0x64748B),
            false,
        },
        {
            L"Изумруд",
            hex_rgb(0x111614),
            hex_rgb(0x18201D),
            hex_rgb(0x0C100E),
            hex_rgb(0x222D29),
            hex_rgb(0x283731),
            hex_rgb(0x34D399),
            hex_rgb(0x64748B),
            hex_rgb(0xA7F3D0),
            hex_rgb(0xECFDF5),
            hex_rgb(0x94A3B8),
            hex_rgb(0x64748B),
            false,
        },
    }};
    return kThemes;
}

VisualizerTheme build_adaptive_theme(ColorRgb cover_accent) noexcept {
    const ColorRgb primary = clamp_rgb(cover_accent);
    const ColorRgb secondary = lerp_color(primary, hex_rgb(0x9CA3AF), 0.55f);
    const ColorRgb accent = lerp_color(primary, {1.0f, 1.0f, 1.0f}, 0.35f);

    return VisualizerTheme{
        L"Обложка",
        hex_rgb(0x131418),
        hex_rgb(0x1B1D24),
        hex_rgb(0x0E0F13),
        hex_rgb(0x252833),
        hex_rgb(0x2A2D38),
        primary,
        secondary,
        accent,
        hex_rgb(0xF3F4F6),
        hex_rgb(0x9CA3AF),
        hex_rgb(0x6B7280),
        true,
    };
}

ColorRgb extract_dominant_accent(std::span<const std::uint8_t> bgra_pixels,
                                 std::size_t width,
                                 std::size_t height,
                                 ColorRgb fallback) noexcept {
    const std::size_t total_pixels = width * height;
    if (width == 0 || height == 0 || bgra_pixels.size() < total_pixels * 4) {
        return fallback;
    }

    struct Bucket {
        double r = 0.0;
        double g = 0.0;
        double b = 0.0;
        double weight = 0.0;
    };
    std::array<Bucket, 12> buckets{};

    const std::size_t step = std::max<std::size_t>(1, total_pixels / 2048);
    for (std::size_t idx = 0; idx < total_pixels; idx += step) {
        const std::size_t off = idx * 4;
        const std::uint8_t a = bgra_pixels[off + 3];
        if (a < 128) {
            continue;
        }
        const float b = static_cast<float>(bgra_pixels[off + 0]) / 255.0f;
        const float g = static_cast<float>(bgra_pixels[off + 1]) / 255.0f;
        const float r = static_cast<float>(bgra_pixels[off + 2]) / 255.0f;

        const float cmax = std::max({r, g, b});
        const float cmin = std::min({r, g, b});
        const float delta = cmax - cmin;
        const float sat = (cmax > 1e-4f) ? (delta / cmax) : 0.0f;

        if (cmax < 0.14f || sat < 0.22f || (cmax > 0.94f && sat < 0.28f)) {
            continue;
        }

        float hue = 0.0f;
        if (delta > 1e-5f) {
            if (cmax == r) {
                hue = std::fmod((g - b) / delta, 6.0f);
            } else if (cmax == g) {
                hue = (b - r) / delta + 2.0f;
            } else {
                hue = (r - g) / delta + 4.0f;
            }
            if (hue < 0.0f) {
                hue += 6.0f;
            }
        }
        const auto bin = std::min<std::size_t>(11, static_cast<std::size_t>(hue * 2.0f));
        const double w = static_cast<double>(sat * sat * (0.4f + 0.6f * cmax));

        buckets[bin].r += static_cast<double>(r) * w;
        buckets[bin].g += static_cast<double>(g) * w;
        buckets[bin].b += static_cast<double>(b) * w;
        buckets[bin].weight += w;
    }

    const Bucket* best = nullptr;
    for (const auto& bucket : buckets) {
        if (bucket.weight > 0.0 && (best == nullptr || bucket.weight > best->weight)) {
            best = &bucket;
        }
    }

    if (best == nullptr || best->weight <= 1e-6) {
        return fallback;
    }

    ColorRgb result{
        static_cast<float>(best->r / best->weight),
        static_cast<float>(best->g / best->weight),
        static_cast<float>(best->b / best->weight),
    };

    const float max_c = std::max({result.r, result.g, result.b});
    if (max_c > 1e-4f && max_c < 0.72f) {
        const float boost = 0.85f / max_c;
        result.r *= boost;
        result.g *= boost;
        result.b *= boost;
    }

    return clamp_rgb(result);
}

ColorRgb lerp_color(ColorRgb a, ColorRgb b, float t) noexcept {
    const float k = std::clamp(t, 0.0f, 1.0f);
    return {
        a.r + (b.r - a.r) * k,
        a.g + (b.g - a.g) * k,
        a.b + (b.b - a.b) * k,
    };
}

}  // namespace pulse::core
