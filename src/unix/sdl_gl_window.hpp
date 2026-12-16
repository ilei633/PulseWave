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
};

class SdlGlWindow {
public:
    SdlGlWindow(UnixAudioCapture& capture, UnixMediaClient& media);
    ~SdlGlWindow() = default;

    int run();

private:
    void handle_click(pulse::core::ControlId id);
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
    bool device_menu_open_ = false;
    bool dragging_seek_ = false;
    bool dragging_volume_ = false;
    float seek_preview_ratio_ = 0.0f;

    float window_alpha_ = 0.0f;
    float tile_expand_t_ = 0.0f;
    bool tile_hover_want_ = false;
    float tile_leave_timer_ = 0.0f;

    float studio_w_ = 520.0f;
    float studio_h_ = 296.0f;
    float restore_w_ = 520.0f;
    float restore_h_ = 296.0f;
    pulse::core::StudioLayout layout_{};
    std::vector<AudioDeviceInfo> cached_devices_;
    std::vector<float> drain_buf_;
    std::vector<float> ambient_bands_;
    float elapsed_ = 0.0f;
};

}  // namespace pulse::unix_plat
