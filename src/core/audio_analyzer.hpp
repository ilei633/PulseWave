#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace pulse::core {

struct AnalyzerConfig {
    std::size_t fft_size = 2048;
    std::size_t band_count = 48;
    std::size_t waveform_points = 128;
    float sample_rate = 48000.0f;
    float min_freq = 32.0f;
    float max_freq = 16000.0f;
};

class AudioAnalyzer {
public:
    explicit AudioAnalyzer(AnalyzerConfig cfg = {});

    void set_sample_rate(float sample_rate) noexcept;
    void push_samples(std::span<const float> mono_samples);
    void update(float dt_seconds);

    std::span<const float> bands() const noexcept;
    std::span<const float> peaks() const noexcept;
    std::span<const float> waveform() const noexcept;

    float rms_level() const noexcept;
    float bass_energy() const noexcept;
    float beat_pulse() const noexcept;
    bool is_active() const noexcept;

private:
    float sample_spectrum_band(float f_low, float f_high) const noexcept;

    AnalyzerConfig cfg_;
    std::vector<float> history_;
    std::size_t history_pos_ = 0;

    std::vector<float> fft_input_;
    std::vector<float> spectrum_;
    std::vector<float> bands_;
    std::vector<float> peaks_;
    std::vector<float> peak_hold_;
    std::vector<float> peak_vel_;
    std::vector<float> waveform_;

    float rms_level_ = 0.0f;
    float bass_energy_ = 0.0f;
    float bass_baseline_ = 0.0f;
    float beat_pulse_ = 0.0f;
    float silence_timer_ = 1.0f;
    bool active_ = false;
};

}  // namespace pulse::core
