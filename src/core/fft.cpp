#include "core/fft.hpp"

#include <cmath>
#include <stdexcept>
#include <utility>
#include <vector>

namespace pulse::core {

namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;
constexpr float kHannCoherentGain = 0.5f;
}  // namespace

bool is_power_of_two(std::size_t n) noexcept {
    return n != 0 && (n & (n - 1)) == 0;
}

void apply_hann_window(std::span<float> samples) noexcept {
    const std::size_t n = samples.size();
    if (n <= 1) {
        return;
    }
    const double denom = static_cast<double>(n - 1);
    for (std::size_t i = 0; i < n; ++i) {
        const float w = 0.5f * static_cast<float>(1.0 - std::cos(kTwoPi * static_cast<double>(i) / denom));
        samples[i] *= w;
    }
}

void compute_fft_inplace(std::span<std::complex<float>> data) {
    const std::size_t n = data.size();
    if (!is_power_of_two(n)) {
        throw std::invalid_argument("FFT size must be a power of two");
    }
    if (n <= 1) {
        return;
    }

    // Bit-reversal permutation
    std::size_t j = 0;
    for (std::size_t i = 1; i < n; ++i) {
        std::size_t bit = n >> 1;
        while ((j & bit) != 0) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) {
            std::swap(data[i], data[j]);
        }
    }

    // Iterative Cooley-Tukey radix-2 butterfly
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double angle = -kTwoPi / static_cast<double>(len);
        const std::complex<float> wlen(
            static_cast<float>(std::cos(angle)),
            static_cast<float>(std::sin(angle)));

        for (std::size_t i = 0; i < n; i += len) {
            std::complex<float> w(1.0f, 0.0f);
            const std::size_t half = len >> 1;
            for (std::size_t k = 0; k < half; ++k) {
                const std::complex<float> u = data[i + k];
                const std::complex<float> v = data[i + k + half] * w;
                data[i + k] = u + v;
                data[i + k + half] = u - v;
                w *= wlen;
            }
        }
    }
}

void compute_magnitude_spectrum(std::span<const float> time_samples,
                                std::span<float> out_magnitudes) {
    const std::size_t n = time_samples.size();
    if (!is_power_of_two(n)) {
        throw std::invalid_argument("FFT input size must be a power of two");
    }
    const std::size_t bins = n / 2 + 1;
    if (out_magnitudes.size() < bins) {
        throw std::invalid_argument("Output magnitude buffer is too small");
    }

    std::vector<std::complex<float>> buf(n);
    const double denom = (n > 1) ? static_cast<double>(n - 1) : 1.0;
    for (std::size_t i = 0; i < n; ++i) {
        const float w = (n > 1)
            ? 0.5f * static_cast<float>(1.0 - std::cos(kTwoPi * static_cast<double>(i) / denom))
            : 1.0f;
        buf[i] = std::complex<float>(time_samples[i] * w, 0.0f);
    }

    compute_fft_inplace(buf);

    const float scale_dc = 1.0f / (static_cast<float>(n) * kHannCoherentGain);
    const float scale_ac = 2.0f * scale_dc;

    out_magnitudes[0] = std::abs(buf[0]) * scale_dc;
    for (std::size_t k = 1; k + 1 < bins; ++k) {
        out_magnitudes[k] = std::abs(buf[k]) * scale_ac;
    }
    if (bins > 1) {
        out_magnitudes[bins - 1] = std::abs(buf[bins - 1]) * scale_dc;
    }
}

}  // namespace pulse::core
