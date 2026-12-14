#include "core/audio_analyzer.hpp"

#include "core/fft.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace pulse::core {

namespace {
float smooth_alpha(float dt, float tau) noexcept {
    if (dt <= 0.0f || tau <= 0.0f) {
        return 1.0f;
    }
    return 1.0f - std::exp(-dt / tau);
}
}  // namespace

AudioAnalyzer::AudioAnalyzer(AnalyzerConfig cfg)
    : cfg_(cfg),
      history_(cfg.fft_size, 0.0f),
      fft_input_(cfg.fft_size, 0.0f),
      spectrum_(cfg.fft_size / 2 + 1, 0.0f),
      bands_(cfg.band_count, 0.0f),
      peaks_(cfg.band_count, 0.0f),
      peak_hold_(cfg.band_count, 0.0f),
      peak_vel_(cfg.band_count, 0.0f),
      waveform_(cfg.waveform_points, 0.0f) {
    if (!is_power_of_two(cfg_.fft_size) || cfg_.fft_size < 16) {
        throw std::invalid_argument("fft_size must be a power of two >= 16");
    }
    if (cfg_.band_count == 0) {
        throw std::invalid_argument("band_count must be > 0");
    }
}

void AudioAnalyzer::set_sample_rate(float sample_rate) noexcept {
    if (sample_rate > 1000.0f) {
        cfg_.sample_rate = sample_rate;
    }
}

void AudioAnalyzer::push_samples(std::span<const float> mono_samples) {
    if (mono_samples.empty()) {
        return;
    }
    const std::size_t n = history_.size();
    if (mono_samples.size() >= n) {
        const auto tail = mono_samples.subspan(mono_samples.size() - n);
        std::copy(tail.begin(), tail.end(), history_.begin());
        history_pos_ = 0;
        return;
    }
    for (float s : mono_samples) {
        history_[history_pos_] = std::clamp(s, -2.0f, 2.0f);
        history_pos_ = (history_pos_ + 1) % n;
    }
}

float AudioAnalyzer::sample_spectrum_band(float f_low, float f_high) const noexcept {
    const float bin_hz = cfg_.sample_rate / static_cast<float>(cfg_.fft_size);
    const float nyquist_bin = static_cast<float>(spectrum_.size() - 1);
    const float b0 = std::clamp(f_low / bin_hz, 0.5f, nyquist_bin);
    const float b1 = std::clamp(f_high / bin_hz, b0, nyquist_bin);

    if (b1 - b0 < 1.0f) {
        const float mid = 0.5f * (b0 + b1);
        const auto idx0 = static_cast<std::size_t>(std::floor(mid));
        const auto idx1 = std::min(idx0 + 1, spectrum_.size() - 1);
        const float frac = mid - static_cast<float>(idx0);
        return spectrum_[idx0] * (1.0f - frac) + spectrum_[idx1] * frac;
    }

    const auto start = static_cast<std::size_t>(std::floor(b0));
    const auto end = std::min(static_cast<std::size_t>(std::ceil(b1)), spectrum_.size() - 1);
    float peak = 0.0f;
    float sum_sq = 0.0f;
    std::size_t count = 0;
    for (std::size_t i = start; i <= end; ++i) {
        const float m = spectrum_[i];
        peak = std::max(peak, m);
        sum_sq += m * m;
        ++count;
    }
    const float rms = count > 0 ? std::sqrt(sum_sq / static_cast<float>(count)) : 0.0f;
    return 0.65f * peak + 0.35f * rms;
}

void AudioAnalyzer::update(float dt_seconds) {
    const float dt = std::clamp(dt_seconds, 0.001f, 0.1f);
    const std::size_t n = history_.size();

    // Unwrap circular history chronologically into fft_input_
    double sum_sq = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const float s = history_[(history_pos_ + i) % n];
        fft_input_[i] = s;
        sum_sq += static_cast<double>(s) * static_cast<double>(s);
    }
    const float raw_rms = static_cast<float>(std::sqrt(sum_sq / static_cast<double>(n)));

    if (raw_rms > 1.5e-4f) {
        silence_timer_ = 0.0f;
        active_ = true;
    } else {
        silence_timer_ += dt;
        if (silence_timer_ > 0.8f) {
            active_ = false;
        }
    }

    const float rms_target = std::clamp(std::sqrt(raw_rms * 2.2f), 0.0f, 1.0f);
    const float rms_alpha = smooth_alpha(dt, rms_target > rms_level_ ? 0.025f : 0.14f);
    rms_level_ += (rms_target - rms_level_) * rms_alpha;

    // Downsample recent window for oscilloscope waveform
    const std::size_t wave_n = waveform_.size();
    if (wave_n > 0) {
        const std::size_t span_len = std::min<std::size_t>(n, 1024);
        const std::size_t start_offset = n - span_len;
        for (std::size_t i = 0; i < wave_n; ++i) {
            const std::size_t sample_offset = start_offset + (i * (span_len - 1)) / std::max<std::size_t>(wave_n - 1, 1);
            const float s = history_[(history_pos_ + sample_offset) % n];
            waveform_[i] = std::clamp(s, -1.0f, 1.0f);
        }
    }

    compute_magnitude_spectrum(fft_input_, spectrum_);

    const float min_f = std::max(10.0f, cfg_.min_freq);
    const float max_f = std::min(cfg_.sample_rate * 0.48f, std::max(min_f + 100.0f, cfg_.max_freq));
    const float ratio = max_f / min_f;

    const float attack_a = smooth_alpha(dt, 0.016f);
    const float decay_a = smooth_alpha(dt, 0.11f);

    float bass_acc = 0.0f;
    float bass_max = 0.0f;
    std::size_t bass_bands = 0;

    for (std::size_t b = 0; b < cfg_.band_count; ++b) {
        const float t0 = static_cast<float>(b) / static_cast<float>(cfg_.band_count);
        const float t1 = static_cast<float>(b + 1) / static_cast<float>(cfg_.band_count);
        const float f0 = min_f * std::pow(ratio, t0);
        const float f1 = min_f * std::pow(ratio, t1);

        const float raw_mag = sample_spectrum_band(f0, f1);
        const float tilt = 1.0f + 0.20f * t0;
        const float compressed = std::log1p(raw_mag * 28.0f * tilt) / std::log1p(28.0f);
        const float target = std::clamp(std::pow(compressed, 0.78f), 0.0f, 1.0f);

        const float a = (target > bands_[b]) ? attack_a : decay_a;
        bands_[b] += (target - bands_[b]) * a;

        if (bands_[b] >= peaks_[b]) {
            peaks_[b] = bands_[b];
            peak_hold_[b] = 0.22f;
            peak_vel_[b] = 0.0f;
        } else {
            if (peak_hold_[b] > 0.0f) {
                peak_hold_[b] -= dt;
            } else {
                peak_vel_[b] += 2.2f * dt;
                peaks_[b] = std::max(bands_[b], peaks_[b] - peak_vel_[b] * dt);
            }
        }

        if (f0 < 160.0f) {
            bass_acc += bands_[b];
            bass_max = std::max(bass_max, bands_[b]);
            ++bass_bands;
        }
    }

    const float bass_now = (bass_bands > 0)
        ? (0.55f * bass_max + 0.45f * (bass_acc / static_cast<float>(bass_bands)))
        : 0.0f;
    bass_energy_ += (bass_now - bass_energy_) * smooth_alpha(dt, bass_now > bass_energy_ ? 0.02f : 0.10f);

    const float flux = bass_now - bass_baseline_;
    if (bass_now > 0.08f && bass_now > bass_baseline_ * 1.18f) {
        const float impulse = std::clamp(0.40f + flux * 2.4f, 0.0f, 1.0f);
        beat_pulse_ = std::max(beat_pulse_, impulse);
    } else {
        beat_pulse_ *= std::exp(-dt / 0.14f);
    }
    bass_baseline_ += (bass_now - bass_baseline_) * smooth_alpha(dt, 0.55f);
}

std::span<const float> AudioAnalyzer::bands() const noexcept { return bands_; }
std::span<const float> AudioAnalyzer::peaks() const noexcept { return peaks_; }
std::span<const float> AudioAnalyzer::waveform() const noexcept { return waveform_; }
float AudioAnalyzer::rms_level() const noexcept { return rms_level_; }
float AudioAnalyzer::bass_energy() const noexcept { return bass_energy_; }
float AudioAnalyzer::beat_pulse() const noexcept { return beat_pulse_; }
bool AudioAnalyzer::is_active() const noexcept { return active_; }

}  // namespace pulse::core
