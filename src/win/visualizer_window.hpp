#pragma once

#include "core/app_config.hpp"
#include "core/audio_analyzer.hpp"
#include "core/themes.hpp"
#include "core/ui_layout.hpp"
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

#include <cstdint>
#include <vector>

namespace pulse::win {

enum class VisualizerMode {
    SpectrumBars = 0,
    Waveform = 1,
    RadialOrb = 2,
    MirrorSpectrum = 3,
    Sparks = 4,
    Aura = 5,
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
    static LRESULT CALLBACK wnd_proc_static(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT wnd_proc(UINT msg, WPARAM wp, LPARAM lp);

    HRESULT ensure_device_resources();
    void discard_device_resources();
    bool ensure_layer_surface(int width_px, int height_px);
    void destroy_layer_surface();

    void on_tick();
    void on_render();
    void rebuild_layout();
    void switch_layout_mode(pulse::core::LayoutMode next_mode);
    void update_tile_anchor_from_screen();
    void apply_window_opacity();
    void set_always_on_top(bool enabled);
    void set_click_through(bool enabled);
    void update_global_hotkeys();
    void load_settings();
    void save_settings() const;
    bool is_autostart_enabled() const;
    void set_autostart_enabled(bool enabled);
    void cycle_window_mode();
    void cycle_bg_opacity();
    void toggle_visibility();
    void cycle_mode();
    void cycle_theme();

    void handle_control_click(pulse::core::ControlId id, float dip_x);
    void show_tray_menu();
    void update_cover_bitmap(const MediaSnapshot& snap);
    void update_smooth_theme(float dt, const MediaSnapshot& snap);
    std::int64_t effective_position_seconds(const MediaSnapshot& snap) const noexcept;

    void draw_shell(float w, float h);
    void draw_top_chrome(const MediaSnapshot& snap);
    void draw_player_row(const MediaSnapshot& snap);
    void draw_visualizer_canvas();
    void draw_spectrum_bars(const D2D1_RECT_F& area);
    void draw_waveform(const D2D1_RECT_F& area);
    void draw_radial_orb(const D2D1_RECT_F& area);
    void draw_mirror_spectrum(const D2D1_RECT_F& area);
    void draw_sparks(const D2D1_RECT_F& area);
    void draw_aura(const D2D1_RECT_F& area);
    void draw_footer_controls();
    void draw_mini_tile(const MediaSnapshot& snap);
    void draw_taskbar_strip(const MediaSnapshot& snap);
    void draw_settings_popover();
    void draw_device_popover();
    void draw_marquee_text(IDWriteTextFormat* fmt, const std::wstring& text,
                           const pulse::core::UiRect& rect, const D2D1_COLOR_F& color,
                           bool center_short = false);
    void draw_control_icon(pulse::core::ControlId id, const pulse::core::UiRect& r,
                           bool hovered, bool is_playing, float alpha = 1.0f);

    D2D1_COLOR_F to_d2d(pulse::core::ColorRgb c, float alpha = 1.0f) const noexcept;
    D2D1_RECT_F to_rect(const pulse::core::UiRect& r) const noexcept;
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
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> render_target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    HDC layer_dc_ = nullptr;
    HBITMAP layer_bmp_ = nullptr;
    HGDIOBJ layer_old_bmp_ = nullptr;
    int layer_w_px_ = 0;
    int layer_h_px_ = 0;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> font_title_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> font_artist_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> font_caption_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> font_caption_center_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> font_mono_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> font_mono_right_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> cover_bitmap_;
    std::uint64_t uploaded_thumb_rev_ = 0;

    VisualizerMode mode_ = VisualizerMode::SpectrumBars;
    pulse::core::LayoutMode layout_mode_ = pulse::core::LayoutMode::StudioCard;
    std::size_t theme_index_ = 0;
    pulse::core::VisualizerTheme active_theme_{};
    bool always_on_top_ = false;
    bool close_to_tray_ = false;
    bool hidden_to_tray_ = false;
    bool settings_open_ = false;
    int settings_tab_ = 0;
    bool device_menu_open_ = false;
    bool global_hotkeys_enabled_ = true;
    bool click_through_ = false;
    bool autostart_cached_ = false;
    float bg_opacity_ = 0.98f;
    bool saved_has_pos_ = false;
    int saved_win_x_ = 0;
    int saved_win_y_ = 0;

    float studio_width_dip_ = 460.0f;
    float studio_height_dip_ = 258.0f;
    float restore_studio_w_dip_ = 460.0f;
    float restore_studio_h_dip_ = 258.0f;
    bool resizing_now_ = false;

    // Animations
    float window_alpha_ = 0.0f;
    BYTE applied_alpha_byte_ = 0;
    float popover_alpha_ = 0.0f;
    float tile_expand_t_ = 0.0f;
    bool tile_hover_want_ = false;
    float tile_leave_timer_ = 0.0f;
    bool tile_anchor_right_ = false;
    int tile_anchor_x_px_ = 0;

    pulse::core::StudioLayout layout_{};
    std::vector<AudioDeviceInfo> cached_devices_;

    pulse::core::ControlId hovered_id_ = pulse::core::ControlId::None;
    pulse::core::ControlId pressed_id_ = pulse::core::ControlId::None;
    bool dragging_seek_ = false;
    bool dragging_volume_ = false;
    bool dragging_window_ = false;
    POINT drag_start_cursor_{};
    POINT drag_start_win_pos_{};
    float seek_preview_ratio_ = 0.0f;
    std::int64_t optimistic_seek_sec_ = -1;
    std::uint64_t optimistic_seek_ms_ = 0;

    struct SparkParticle {
        float x = 0.5f;
        float y = 0.95f;
        float vx = 0.0f;
        float vy = -0.3f;
        float life = 0.0f;
        float max_life = 1.0f;
        float radius = 2.0f;
        float color_t = 0.0f;
    };

    std::vector<float> audio_drain_buf_;
    std::vector<float> ambient_bands_;
    std::vector<SparkParticle> sparks_;
    std::uint32_t spark_rng_ = 0x51A9F3u;
    std::wstring last_marquee_track_;
    float marquee_time_ = 0.0f;
    double last_qpc_ = 0.0;
    double qpc_freq_ = 1.0;
    float last_dt_ = 0.016f;
    float elapsed_time_ = 0.0f;
};

}  // namespace pulse::win
