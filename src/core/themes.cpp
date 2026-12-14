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

ColorRgb shift_hue_accent(ColorRgb c, float degrees) noexcept {
    const float cmax = std::max({c.r, c.g, c.b});
    const float cmin = std::min({c.r, c.g, c.b});
    const float delta = cmax - cmin;
    if (delta < 1e-4f) {
        return c;
    }

    float hue = 0.0f;
    if (cmax == c.r) {
        hue = std::fmod((c.g - c.b) / delta, 6.0f);
    } else if (cmax == c.g) {
        hue = (c.b - c.r) / delta + 2.0f;
    } else {
        hue = (c.r - c.g) / delta + 4.0f;
    }
    hue *= 60.0f;
    if (hue < 0.0f) {
        hue += 360.0f;
    }
    hue = std::fmod(hue + degrees + 360.0f, 360.0f);

    const float sat = cmax > 1e-4f ? delta / cmax : 0.0f;
    const float val = std::max(cmax, 0.72f);

    const float hh = hue / 60.0f;
    const float x = val * sat * (1.0f - std::fabs(std::fmod(hh, 2.0f) - 1.0f));
    const float ch = val * sat;
    const float m = val - ch;

    ColorRgb out{};
    if (hh < 1.0f) {
        out = {ch, x, 0.0f};
    } else if (hh < 2.0f) {
        out = {x, ch, 0.0f};
    } else if (hh < 3.0f) {
        out = {0.0f, ch, x};
    } else if (hh < 4.0f) {
        out = {0.0f, x, ch};
    } else if (hh < 5.0f) {
        out = {x, 0.0f, ch};
    } else {
        out = {ch, 0.0f, x};
    }
    return clamp_rgb({out.r + m, out.g + m, out.b + m});
}

}  // namespace

std::span<const VisualizerTheme> builtin_themes() noexcept {
    static const std::array<VisualizerTheme, 5> kThemes = {{
        {
            L"Яндекс Золото",
            hex_rgb(0x0E0F14),
            hex_rgb(0x181A22),
            hex_rgb(0xFFCC00),
            hex_rgb(0xFF6B2B),
            hex_rgb(0xFFE77A),
            hex_rgb(0xF6F7FB),
            hex_rgb(0x9BA1B4),
            false,
        },
        {
            L"Неон Кибер",
            hex_rgb(0x090D16),
            hex_rgb(0x12192A),
            hex_rgb(0x00E5FF),
            hex_rgb(0x8C52FF),
            hex_rgb(0x9EF8FF),
            hex_rgb(0xF2F7FF),
            hex_rgb(0x8B9BB8),
            false,
        },
        {
            L"Закат",
            hex_rgb(0x130B18),
            hex_rgb(0x1F1326),
            hex_rgb(0xFF3D77),
            hex_rgb(0xFF9F43),
            hex_rgb(0xFFB8CE),
            hex_rgb(0xFFF3F7),
            hex_rgb(0xB497AA),
            false,
        },
        {
            L"Изумруд",
            hex_rgb(0x08110E),
            hex_rgb(0x101E19),
            hex_rgb(0x00E676),
            hex_rgb(0x00B8D4),
            hex_rgb(0xB9F6CA),
            hex_rgb(0xEEFFF6),
            hex_rgb(0x87AA9B),
            false,
        },
        {
            L"Цвет обложки",
            hex_rgb(0x0D0E13),
            hex_rgb(0x171922),
            hex_rgb(0xFFCC00),
            hex_rgb(0xFF6B2B),
            hex_rgb(0xFFE77A),
            hex_rgb(0xF6F7FB),
            hex_rgb(0x9BA1B4),
            true,
        },
    }};
    return kThemes;
}

VisualizerTheme build_adaptive_theme(ColorRgb cover_accent) noexcept {
    const ColorRgb primary = clamp_rgb(cover_accent);
    const ColorRgb secondary = shift_hue_accent(primary, 42.0f);
    const ColorRgb accent = lerp_color(primary, {1.0f, 1.0f, 1.0f}, 0.35f);

    return VisualizerTheme{
        L"Цвет обложки",
        lerp_color(hex_rgb(0x0C0D12), primary, 0.06f),
        lerp_color(hex_rgb(0x161822), primary, 0.10f),
        primary,
        secondary,
        accent,
        hex_rgb(0xF7F8FC),
        hex_rgb(0x9FA6BA),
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
        const auto bin = std::min<std::size_t>(
            11, static_cast<std::size_t>(hue * 2.0f));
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
