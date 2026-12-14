#include "test_harness.hpp"

#include "core/audio_analyzer.hpp"
#include "core/fft.hpp"
#include "core/ring_buffer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numeric>
#include <vector>

namespace {
constexpr double kPi = 3.14159265358979323846;
}

PULSE_TEST("ring_buffer_push_pop_and_wraparound") {
    pulse::core::SpscRingBuffer<float, 8> rb;
    PULSE_EXPECT_EQ(rb.available_read(), static_cast<std::size_t>(0));
    PULSE_EXPECT_EQ(rb.available_write(), static_cast<std::size_t>(8));

    std::array<float, 5> in1{1.0f, 2.0f, 3.0f, 4.0f, 5.0f};
    PULSE_EXPECT_EQ(rb.push(in1), static_cast<std::size_t>(5));
    PULSE_EXPECT_EQ(rb.available_read(), static_cast<std::size_t>(5));
    PULSE_EXPECT_EQ(rb.available_write(), static_cast<std::size_t>(3));

    std::array<float, 3> out1{};
    PULSE_EXPECT_EQ(rb.pop(out1), static_cast<std::size_t>(3));
    PULSE_EXPECT_NEAR(out1[0], 1.0f, 1e-6);
    PULSE_EXPECT_NEAR(out1[1], 2.0f, 1e-6);
    PULSE_EXPECT_NEAR(out1[2], 3.0f, 1e-6);

    // Push 6 items across wrap-around boundary (capacity 8, 2 items remaining -> 6 fit)
    std::array<float, 7> in2{10.0f, 11.0f, 12.0f, 13.0f, 14.0f, 15.0f, 16.0f};
    PULSE_EXPECT_EQ(rb.push(in2), static_cast<std::size_t>(6));
    PULSE_EXPECT_EQ(rb.available_read(), static_cast<std::size_t>(8));
    PULSE_EXPECT_EQ(rb.available_write(), static_cast<std::size_t>(0));

    std::array<float, 8> out2{};
    PULSE_EXPECT_EQ(rb.pop(out2), static_cast<std::size_t>(8));
    PULSE_EXPECT_NEAR(out2[0], 4.0f, 1e-6);
    PULSE_EXPECT_NEAR(out2[1], 5.0f, 1e-6);
    PULSE_EXPECT_NEAR(out2[2], 10.0f, 1e-6);
    PULSE_EXPECT_NEAR(out2[7], 15.0f, 1e-6);
}

PULSE_TEST("fft_power_of_two_and_sine_peak_detection") {
    PULSE_EXPECT_TRUE(pulse::core::is_power_of_two(2048));
    PULSE_EXPECT_TRUE(!pulse::core::is_power_of_two(0));
    PULSE_EXPECT_TRUE(!pulse::core::is_power_of_two(1000));

    constexpr std::size_t kN = 1024;
    constexpr std::size_t kTargetBin = 32;
    std::vector<float> signal(kN);
    for (std::size_t i = 0; i < kN; ++i) {
        signal[i] = std::sin(static_cast<float>(2.0 * kPi * kTargetBin * i / kN));
    }

    std::vector<float> mag(kN / 2 + 1, 0.0f);
    pulse::core::compute_magnitude_spectrum(signal, mag);

    auto max_it = std::max_element(mag.begin(), mag.end());
    const auto max_bin = static_cast<std::size_t>(std::distance(mag.begin(), max_it));
    PULSE_EXPECT_EQ(max_bin, kTargetBin);
    PULSE_EXPECT_NEAR(*max_it, 1.0f, 0.08);
    PULSE_EXPECT_TRUE(mag[10] < 0.02f);
}

PULSE_TEST("audio_analyzer_separates_bass_and_treble_and_detects_beat") {
    pulse::core::AnalyzerConfig cfg;
    cfg.fft_size = 1024;
    cfg.band_count = 24;
    cfg.waveform_points = 64;
    cfg.sample_rate = 48000.0f;
    pulse::core::AudioAnalyzer analyzer(cfg);

    // Silence initially -> inactive
    analyzer.update(0.016f);
    PULSE_EXPECT_TRUE(!analyzer.is_active());
    PULSE_EXPECT_NEAR(analyzer.rms_level(), 0.0f, 1e-5);

    // Feed a strong 100 Hz bass sine wave
    std::vector<float> bass(2048);
    for (std::size_t i = 0; i < bass.size(); ++i) {
        bass[i] = 0.8f * std::sin(static_cast<float>(2.0 * kPi * 100.0 * i / 48000.0));
    }
    analyzer.push_samples(bass);
    analyzer.update(0.016f);

    PULSE_EXPECT_TRUE(analyzer.is_active());
    PULSE_EXPECT_TRUE(analyzer.bass_energy() > 0.25f);
    PULSE_EXPECT_TRUE(analyzer.beat_pulse() > 0.2f);

    const auto bands_bass = analyzer.bands();
    float low_avg = std::accumulate(bands_bass.begin(), bands_bass.begin() + 8, 0.0f) / 8.0f;
    float high_avg = std::accumulate(bands_bass.begin() + 16, bands_bass.end(), 0.0f) / 8.0f;
    PULSE_EXPECT_TRUE(low_avg > high_avg * 3.0f);

    // Let peaks and signal decay on silence, then feed 8000 Hz treble
    std::vector<float> silence(2048, 0.0f);
    for (int i = 0; i < 40; ++i) {
        analyzer.push_samples(silence);
        analyzer.update(0.033f);
    }
    std::vector<float> treble(2048);
    for (std::size_t i = 0; i < treble.size(); ++i) {
        treble[i] = 0.8f * std::sin(static_cast<float>(2.0 * kPi * 8000.0 * i / 48000.0));
    }
    analyzer.push_samples(treble);
    analyzer.update(0.016f);

    const auto bands_treble = analyzer.bands();
    float low_avg2 = std::accumulate(bands_treble.begin(), bands_treble.begin() + 8, 0.0f) / 8.0f;
    float high_avg2 = std::accumulate(bands_treble.begin() + 16, bands_treble.end(), 0.0f) / 8.0f;
    PULSE_EXPECT_TRUE(high_avg2 > low_avg2 * 3.0f);
}

PULSE_TEST("audio_analyzer_keeps_moderate_volume_music_visible") {
    pulse::core::AnalyzerConfig cfg;
    cfg.fft_size = 2048;
    cfg.band_count = 48;
    cfg.waveform_points = 128;
    cfg.sample_rate = 48000.0f;
    pulse::core::AudioAnalyzer analyzer(cfg);

    // Typical quiet/medium desktop playback amplitude (~0.06 linear per tone)
    std::vector<float> quiet_mix(4096);
    for (std::size_t i = 0; i < quiet_mix.size(); ++i) {
        const double t = static_cast<double>(i) / 48000.0;
        quiet_mix[i] = static_cast<float>(
            0.06 * std::sin(2.0 * kPi * 110.0 * t) +
            0.05 * std::sin(2.0 * kPi * 1000.0 * t));
    }

    for (int f = 0; f < 6; ++f) {
        analyzer.push_samples(quiet_mix);
        analyzer.update(0.016f);
    }

    const auto b = analyzer.bands();
    const float max_band = *std::max_element(b.begin(), b.end());
    PULSE_EXPECT_TRUE(analyzer.is_active());
    PULSE_EXPECT_TRUE(max_band > 0.35f);
}
