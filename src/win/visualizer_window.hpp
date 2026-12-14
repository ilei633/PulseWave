#pragma once

#include "core/audio_analyzer.hpp"
#include "core/themes.hpp"
#include "win/smtc_client.hpp"
#include "win/wasapi_capture.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <vector>

namespace pulse::win {

enum class VisualizerMode {
    SpectrumBars = 0,
    Waveform = 1,
    RadialOrb = 2,
    MirrorSpectrum = 3,
};

class VisualizerWindow {
public:
    VisualizerWindow(WasapiCapture& capture, SmtcClient& smtc);
    ~VisualizerWindow();

    VisualizerWindow(const VisualizerWindow&) = delete;
    VisualizerWindow& operator=(const VisualizerWindow&) = delete;

    bool create(HINSTANCE hinstance, int n_cmd_show);
    int run_message_loop();

private:
    enum class ButtonId {
        None = 0,
        PrevTrack,
        PlayPause,
        NextTrack,
        ModeSwitch,
        ThemeSwitch,
        PinTop,
        CompactToggle,
        Minimize,
        Close,
    };

    struct UiButton {
        ButtonId id = ButtonId::None;
        D2D1_RECT_F rect{};
    };

    static LRESULT CALLBACK wnd_proc_static(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT wnd_proc(UINT msg, WPARAM wp, LPARAM lp);

    HRESULT ensure_device_resources();
    void discard_device_resources();

    void on_tick();
    void on_render();
    void update_layout();
    void apply_window_size(bool compact);
    void set_always_on_top(bool enabled);
    void toggle_visibility();
    void cycle_mode();
    void cycle_theme();

    ButtonId hit_test(float dip_x, float dip_y) const noexcept;
    void handle_button_click(ButtonId id);
    void show_tray_menu();
    void update_cover_bitmap(const MediaSnapshot& snap);
    void update_smooth_theme(float dt, const MediaSnapshot& snap);

    void draw_background_and_glow(float w, float h);
    void draw_header(float w, float h, const MediaSnapshot& snap);
    void draw_visualizer_canvas(float w, float h);
    void draw_spectrum_bars(const D2D1_RECT_F& area);
    void draw_waveform(const D2D1_RECT_F& area);
    void draw_radial_orb(const D2D1_RECT_F& area);
    void draw_mirror_spectrum(const D2D1_RECT_F& area);
    void draw_footer(float w, float h, const MediaSnapshot& snap);
    void draw_buttons(const MediaSnapshot& snap);

    D2D1_COLOR_F to_d2d(pulse::core::ColorRgb c, float alpha = 1.0f) const noexcept;
    float px_to_dip(int px) const noexcept;
    int dip_to_px(float dip) const noexcept;

    WasapiCapture& capture_;
    SmtcClient& smtc_;
    pulse::core::AudioAnalyzer analyzer_;

    HINSTANCE hinstance_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON app_icon_ = nullptr;
    NOTIFYICONDATAW tray_data_{};
    bool tray_added_ = false;
    UINT dpi_ = 96;

    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_factory_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_factory_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> render_target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> font_title_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> font_subtitle_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> font_small_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> font_small_center_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> cover_bitmap_;
    std::uint64_t uploaded_thumb_rev_ = 0;

    VisualizerMode mode_ = VisualizerMode::SpectrumBars;
    std::size_t theme_index_ = 0;
    pulse::core::VisualizerTheme active_theme_{};
    bool always_on_top_ = false;
    bool compact_mode_ = false;
    bool hidden_to_tray_ = false;

    ButtonId hovered_btn_ = ButtonId::None;
    ButtonId pressed_btn_ = ButtonId::None;
    std::vector<UiButton> buttons_;

    std::vector<float> audio_drain_buf_;
    std::vector<float> ambient_bands_;
    double last_qpc_ = 0.0;
    double qpc_freq_ = 1.0;
    float last_dt_ = 0.016f;
    float elapsed_time_ = 0.0f;
};

}  // namespace pulse::win
