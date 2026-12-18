#pragma once

#include "core/audio_analyzer.hpp"
#include "core/themes.hpp"
#include "core/ui_layout.hpp"
#include "unix/unix_audio.hpp"
#include "unix/unix_media.hpp"

#include <cstdint>
#include <vector>

namespace pulse::unix_plat {

enum class VisualizerMode {
    SpectrumBars = 0,
    Waveform = 1,
    RadialOrb = 2,
    MirrorSpectrum = 3,
    Sparks = 4,
    Aura = 5,
};

struct UnixSparkParticle {
    float x = 0.5f;
    float y = 0.9f;
    float vx = 0.0f;
    float vy = -0.35f;
    float life = 0.0f;
    float max_life = 1.0f;
    float radius = 2.5f;
    float color_t = 0.0f;
};

class SdlGlWindow {
public:
    SdlGlWindow(UnixAudioCapture& capture, UnixMediaClient& media);
    ~SdlGlWindow() = default;

    int run();

private:
    void load_settings();
    void save_settings() const;
    void handle_click(pulse::core::ControlId id);
    void cycle_bg_opacity();
    void update_sparks(float dt);
    void update_smooth_theme(float dt, const MediaSnapshot& snap);

    UnixAudioCapture& capture_;
    UnixMediaClient& media_;
    pulse::core::AudioAnalyzer analyzer_;

    VisualizerMode mode_ = VisualizerMode::SpectrumBars;
    pulse::core::LayoutMode layout_mode_ = pulse::core::LayoutMode::StudioCard;
    std::size_t theme_index_ = 0;
    pulse::core::VisualizerTheme active_theme_{};
    bool always_on_top_ = false;
    bool settings_open_ = false;
    int settings_tab_ = 0;
    bool device_menu_open_ = false;
    bool dragging_seek_ = false;
    bool dragging_volume_ = false;
    float seek_preview_ratio_ = 0.0f;
    float bg_opacity_ = 0.98f;
    bool startup_has_pos_ = false;
    int startup_x_ = 0;
    int startup_y_ = 0;

    float window_alpha_ = 0.0f;
    float tile_expand_t_ = 0.0f;
    bool tile_hover_want_ = false;
    float tile_leave_timer_ = 0.0f;

    float studio_w_ = 460.0f;
    float studio_h_ = 258.0f;
    float restore_w_ = 460.0f;
    float restore_h_ = 258.0f;
    pulse::core::StudioLayout layout_{};
    std::vector<AudioDeviceInfo> cached_devices_;
    std::vector<float> drain_buf_;
    std::vector<float> ambient_bands_;
    std::vector<UnixSparkParticle> sparks_;
    std::uint32_t spark_rng_ = 0x9E3779B9u;
    float elapsed_ = 0.0f;
};

}  // namespace pulse::unix_plat
