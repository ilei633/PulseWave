#pragma once

#include <complex>
#include <cstddef>
#include <span>

namespace pulse::core {

bool is_power_of_two(std::size_t n) noexcept;
void apply_hann_window(std::span<float> samples) noexcept;
void compute_fft_inplace(std::span<std::complex<float>> data);
void compute_magnitude_spectrum(std::span<const float> time_samples,
                                std::span<float> out_magnitudes);

}  // namespace pulse::core
