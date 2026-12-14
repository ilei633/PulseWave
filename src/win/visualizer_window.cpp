#include "win/visualizer_window.hpp"

#include "core/media_session_logic.hpp"

#include <dwmapi.h>
#include <mmsystem.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace pulse::win {

using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t kWindowClassName[] = L"PulseWaveVisualizerClass";
constexpr UINT_PTR kTimerIdRender = 1;
constexpr UINT kWmTrayIcon = WM_APP + 101;

constexpr int kMenuShowHide = 1001;
constexpr int kMenuAlwaysOnTop = 1002;
constexpr int kMenuCompact = 1003;
constexpr int kMenuNextMode = 1004;
constexpr int kMenuNextTheme = 1005;
constexpr int kMenuExit = 1006;

constexpr float kNormalWidthDip = 580.0f;
constexpr float kNormalHeightDip = 320.0f;
constexpr float kCompactWidthDip = 430.0f;
constexpr float kCompactHeightDip = 152.0f;

constexpr float kTwoPi = 6.283185307179586f;

HICON create_waveform_icon() {
    constexpr int kSize = 32;
    std::vector<std::uint32_t> pixels(kSize * kSize, 0x00000000);

    auto set_px = [&](int x, int y, std::uint32_t argb) {
        if (x >= 0 && x < kSize && y >= 0 && y < kSize) {
            pixels[static_cast<std::size_t>(y) * kSize + x] = argb;
        }
    };

    // Rounded dark background circle
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const float dx = static_cast<float>(x) - 15.5f;
            const float dy = static_cast<float>(y) - 15.5f;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist <= 15.0f) {
                set_px(x, y, dist > 13.4f ? 0xFFFFCC00 : 0xFF14161E);
            }
        }
    }

    // 5 equalizer bars inside
    constexpr int bar_heights[5] = {8, 16, 20, 14, 9};
    constexpr int bar_x[5] = {7, 11, 15, 19, 23};
    for (int b = 0; b < 5; ++b) {
        const int half_h = bar_heights[b] / 2;
        for (int dy = -half_h; dy <= half_h; ++dy) {
            const std::uint32_t col = (b == 2) ? 0xFFFFCC00 : 0xFFFF8C2B;
            set_px(bar_x[b], 16 + dy, col);
            set_px(bar_x[b] + 1, 16 + dy, col);
        }
    }

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = kSize;
    bi.bV5Height = -kSize;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP color_bmp = CreateDIBSection(
        hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!color_bmp || !bits) {
        if (color_bmp) DeleteObject(color_bmp);
        return nullptr;
    }

    std::memcpy(bits, pixels.data(), pixels.size() * sizeof(std::uint32_t));
    HBITMAP mask_bmp = CreateBitmap(kSize, kSize, 1, 1, nullptr);

    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = mask_bmp;
    ii.hbmColor = color_bmp;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(color_bmp);
    if (mask_bmp) DeleteObject(mask_bmp);
    return icon;
}

const wchar_t* mode_label(VisualizerMode mode) noexcept {
    switch (mode) {
        case VisualizerMode::SpectrumBars:   return L"Спектр";
        case VisualizerMode::Waveform:       return L"Волна";
        case VisualizerMode::RadialOrb:      return L"Кольцо";
        case VisualizerMode::MirrorSpectrum: return L"Зеркало";
    }
    return L"Спектр";
}

bool rect_contains(const D2D1_RECT_F& r, float x, float y) noexcept {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

}  // namespace

VisualizerWindow::VisualizerWindow(WasapiCapture& capture, SmtcClient& smtc)
    : capture_(capture),
      smtc_(smtc),
      analyzer_(pulse::core::AnalyzerConfig{2048, 48, 128, 48000.0f, 34.0f, 16000.0f}),
      audio_drain_buf_(16384, 0.0f),
      ambient_bands_(48, 0.0f) {
    const auto themes = pulse::core::builtin_themes();
    if (!themes.empty()) {
        active_theme_ = themes[0];
    }

    LARGE_INTEGER freq{}, now{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    qpc_freq_ = static_cast<double>(std::max<LONGLONG>(1, freq.QuadPart));
    last_qpc_ = static_cast<double>(now.QuadPart);
}

VisualizerWindow::~VisualizerWindow() {
    if (tray_added_) {
        Shell_NotifyIconW(NIM_DELETE, &tray_data_);
        tray_added_ = false;
    }
    discard_device_resources();
    if (app_icon_) {
        DestroyIcon(app_icon_);
        app_icon_ = nullptr;
    }
    timeEndPeriod(1);
}

bool VisualizerWindow::create(HINSTANCE hinstance, int n_cmd_show) {
    hinstance_ = hinstance;
    timeBeginPeriod(1);

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_factory_.GetAddressOf()))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dwrite_factory_.GetAddressOf())))) {
        return false;
    }

    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 15.5f, L"ru-ru", &font_title_);
    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"ru-ru", &font_subtitle_);
    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 10.5f, L"ru-ru", &font_small_);
    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 10.5f, L"ru-ru", &font_small_center_);

    auto set_trim = [&](IDWriteTextFormat* fmt, DWRITE_TEXT_ALIGNMENT align) {
        if (!fmt) return;
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(dwrite_factory_->CreateEllipsisTrimmingSign(fmt, &ellipsis))) {
            DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            fmt->SetTrimming(&trimming, ellipsis.Get());
        }
    };
    set_trim(font_title_.Get(), DWRITE_TEXT_ALIGNMENT_LEADING);
    set_trim(font_subtitle_.Get(), DWRITE_TEXT_ALIGNMENT_LEADING);
    set_trim(font_small_.Get(), DWRITE_TEXT_ALIGNMENT_LEADING);
    set_trim(font_small_center_.Get(), DWRITE_TEXT_ALIGNMENT_CENTER);

    app_icon_ = create_waveform_icon();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = VisualizerWindow::wnd_proc_static;
    wc.hInstance = hinstance_;
    wc.hIcon = app_icon_;
    wc.hIconSm = app_icon_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClassName;
    RegisterClassExW(&wc);

    // Center on primary work area
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const UINT sys_dpi = GetDpiForSystem();
    dpi_ = sys_dpi > 0 ? sys_dpi : 96;
    const int init_w = dip_to_px(kNormalWidthDip);
    const int init_h = dip_to_px(kNormalHeightDip);
    const int pos_x = work.left + ((work.right - work.left) - init_w) / 2;
    const int pos_y = work.top + ((work.bottom - work.top) - init_h) / 2;

    hwnd_ = CreateWindowExW(
        WS_EX_APPWINDOW | WS_EX_LAYERED,
        kWindowClassName,
        L"PulseWave — Яндекс Музыка & Аудио Визуализатор",
        WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU,
        pos_x, pos_y, init_w, init_h,
        nullptr, nullptr, hinstance_, this);

    if (!hwnd_) {
        return false;
    }

    dpi_ = GetDpiForWindow(hwnd_);
    if (dpi_ == 0) dpi_ = 96;

    // Slight crisp translucency for modern glass feel while keeping text razor-sharp
    SetLayeredWindowAttributes(hwnd_, 0, 246, LWA_ALPHA);

    // Windows 11 DWM rounded corners + dark mode + subtle border
    constexpr DWORD kDwmUseDarkMode = 20;
    constexpr DWORD kDwmWindowCornerPref = 33;
    constexpr DWORD kDwmBorderColor = 34;
    constexpr DWORD kDwmRound = 2;
    const BOOL dark_true = TRUE;
    const DWORD corner_pref = kDwmRound;
    const COLORREF border_col = RGB(45, 50, 68);
    DwmSetWindowAttribute(hwnd_, kDwmUseDarkMode, &dark_true, sizeof(dark_true));
    DwmSetWindowAttribute(hwnd_, kDwmWindowCornerPref, &corner_pref, sizeof(corner_pref));
    DwmSetWindowAttribute(hwnd_, kDwmBorderColor, &border_col, sizeof(border_col));

    // Register system tray icon
    tray_data_.cbSize = sizeof(NOTIFYICONDATAW);
    tray_data_.hWnd = hwnd_;
    tray_data_.uID = 1;
    tray_data_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray_data_.uCallbackMessage = kWmTrayIcon;
    tray_data_.hIcon = app_icon_ ? app_icon_ : LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(tray_data_.szTip, L"PulseWave — Аудио Визуализатор");
    tray_added_ = (Shell_NotifyIconW(NIM_ADD, &tray_data_) == TRUE);

    update_layout();
    ShowWindow(hwnd_, n_cmd_show);
    UpdateWindow(hwnd_);
    SetTimer(hwnd_, kTimerIdRender, 16, nullptr);
    return true;
}

int VisualizerWindow::run_message_loop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK VisualizerWindow::wnd_proc_static(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    VisualizerWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        self = static_cast<VisualizerWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<VisualizerWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->wnd_proc(msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT VisualizerWindow::wnd_proc(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TIMER:
            if (wp == kTimerIdRender) {
                on_tick();
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd_, &ps);
            on_render();
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_SIZE:
            if (render_target_) {
                const D2D1_SIZE_U sz{LOWORD(lp), HIWORD(lp)};
                render_target_->Resize(sz);
            }
            update_layout();
            return 0;

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wp);
            const auto* suggested = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(
                hwnd_, nullptr,
                suggested->left, suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            if (render_target_) {
                render_target_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
            }
            update_layout();
            return 0;
        }

        case WM_MOUSEMOVE: {
            const float x = px_to_dip(static_cast<int>(static_cast<short>(LOWORD(lp))));
            const float y = px_to_dip(static_cast<int>(static_cast<short>(HIWORD(lp))));
            const ButtonId next_hover = hit_test(x, y);
            if (next_hover != hovered_btn_) {
                hovered_btn_ = next_hover;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            if (hovered_btn_ != ButtonId::None || pressed_btn_ != ButtonId::None) {
                hovered_btn_ = ButtonId::None;
                pressed_btn_ = ButtonId::None;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && hovered_btn_ != ButtonId::None) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            const float x = px_to_dip(static_cast<int>(static_cast<short>(LOWORD(lp))));
            const float y = px_to_dip(static_cast<int>(static_cast<short>(HIWORD(lp))));
            const ButtonId hit = hit_test(x, y);
            if (hit != ButtonId::None) {
                pressed_btn_ = hit;
                SetCapture(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else {
                // Smooth window dragging from anywhere on the glass surface
                ReleaseCapture();
                SendMessageW(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (pressed_btn_ != ButtonId::None) {
                const float x = px_to_dip(static_cast<int>(static_cast<short>(LOWORD(lp))));
                const float y = px_to_dip(static_cast<int>(static_cast<short>(HIWORD(lp))));
                const ButtonId hit = hit_test(x, y);
                const ButtonId target = pressed_btn_;
                pressed_btn_ = ButtonId::None;
                ReleaseCapture();
                if (hit == target) {
                    handle_button_click(target);
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            break;
        }

        case WM_RBUTTONUP:
            show_tray_menu();
            return 0;

        case WM_KEYDOWN:
            switch (wp) {
                case '1': mode_ = VisualizerMode::SpectrumBars; break;
                case '2': mode_ = VisualizerMode::Waveform; break;
                case '3': mode_ = VisualizerMode::RadialOrb; break;
                case '4': mode_ = VisualizerMode::MirrorSpectrum; break;
                case 'T': cycle_theme(); break;
                case 'P': set_always_on_top(!always_on_top_); break;
                case 'C':
                    compact_mode_ = !compact_mode_;
                    apply_window_size(compact_mode_);
                    break;
                case VK_SPACE:
                    smtc_.send_command(SmtcClient::Command::TogglePlayPause);
                    break;
                case VK_LEFT:
                    smtc_.send_command(SmtcClient::Command::PreviousTrack);
                    break;
                case VK_RIGHT:
                    smtc_.send_command(SmtcClient::Command::NextTrack);
                    break;
                case VK_ESCAPE:
                    toggle_visibility();
                    break;
                default:
                    return 0;
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;

        case kWmTrayIcon:
            if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) {
                toggle_visibility();
            } else if (lp == WM_RBUTTONUP) {
                show_tray_menu();
            }
            return 0;

        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case kMenuShowHide:    toggle_visibility(); break;
                case kMenuAlwaysOnTop: set_always_on_top(!always_on_top_); break;
                case kMenuCompact:
                    compact_mode_ = !compact_mode_;
                    apply_window_size(compact_mode_);
                    break;
                case kMenuNextMode:    cycle_mode(); break;
                case kMenuNextTheme:   cycle_theme(); break;
                case kMenuExit:        DestroyWindow(hwnd_); break;
                default: break;
            }
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd_, kTimerIdRender);
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(hwnd_, msg, wp, lp);
}

HRESULT VisualizerWindow::ensure_device_resources() {
    if (render_target_) {
        return S_OK;
    }
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const D2D1_SIZE_U size{
        static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
        static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)),
    };

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
    props.dpiX = static_cast<float>(dpi_);
    props.dpiY = static_cast<float>(dpi_);

    const HRESULT hr = d2d_factory_->CreateHwndRenderTarget(
        props,
        D2D1::HwndRenderTargetProperties(hwnd_, size),
        &render_target_);

    if (SUCCEEDED(hr)) {
        render_target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        render_target_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &brush_);
        uploaded_thumb_rev_ = 0;
        cover_bitmap_.Reset();
    }
    return hr;
}

void VisualizerWindow::discard_device_resources() {
    cover_bitmap_.Reset();
    brush_.Reset();
    render_target_.Reset();
    uploaded_thumb_rev_ = 0;
}

void VisualizerWindow::on_tick() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const double cur_qpc = static_cast<double>(now.QuadPart);
    float dt = static_cast<float>((cur_qpc - last_qpc_) / qpc_freq_);
    last_qpc_ = cur_qpc;
    dt = std::clamp(dt, 0.004f, 0.05f);
    last_dt_ = dt;
    elapsed_time_ += dt;

    analyzer_.set_sample_rate(static_cast<float>(capture_.sample_rate()));
    while (true) {
        const std::size_t got = capture_.drain_samples(audio_drain_buf_);
        if (got == 0) {
            break;
        }
        analyzer_.push_samples(std::span<const float>(audio_drain_buf_.data(), got));
    }
    analyzer_.update(dt);

    // Gentle idle wave when no audio signal is playing
    for (std::size_t i = 0; i < ambient_bands_.size(); ++i) {
        const float phase = static_cast<float>(i) * 0.24f - elapsed_time_ * 2.1f;
        const float wave = 0.055f + 0.045f * std::sin(phase) * std::cos(phase * 0.5f + elapsed_time_ * 0.7f);
        ambient_bands_[i] = std::max(0.02f, wave);
    }

    if (!hidden_to_tray_) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void VisualizerWindow::update_layout() {
    buttons_.clear();
    const float w = compact_mode_ ? kCompactWidthDip : kNormalWidthDip;

    // Top-right utility buttons: [Mode] [Theme] [Pin] [Mini] [_] [X]
    const float top_y = compact_mode_ ? 10.0f : 12.0f;
    const float btn_h = compact_mode_ ? 22.0f : 24.0f;
    float x = w - 14.0f;

    auto push_right = [&](ButtonId id, float bw) {
        x -= bw;
        buttons_.push_back({id, D2D1::RectF(x, top_y, x + bw, top_y + btn_h)});
        x -= 6.0f;
    };

    push_right(ButtonId::Close, 24.0f);
    push_right(ButtonId::Minimize, 24.0f);
    push_right(ButtonId::CompactToggle, 42.0f);
    push_right(ButtonId::PinTop, 36.0f);
    push_right(ButtonId::ThemeSwitch, 28.0f);
    push_right(ButtonId::ModeSwitch, 62.0f);

    // Media transport buttons
    const float tr_y = compact_mode_ ? 50.0f : 48.0f;
    const float tr_h = 28.0f;
    const float tr_right = w - 16.0f;
    buttons_.push_back({ButtonId::NextTrack, D2D1::RectF(tr_right - 28.0f, tr_y, tr_right, tr_y + tr_h)});
    buttons_.push_back({ButtonId::PlayPause, D2D1::RectF(tr_right - 64.0f, tr_y - 2.0f, tr_right - 32.0f, tr_y + tr_h + 2.0f)});
    buttons_.push_back({ButtonId::PrevTrack, D2D1::RectF(tr_right - 96.0f, tr_y, tr_right - 68.0f, tr_y + tr_h)});
}

void VisualizerWindow::apply_window_size(bool compact) {
    RECT rc{};
    GetWindowRect(hwnd_, &rc);
    const int new_w = dip_to_px(compact ? kCompactWidthDip : kNormalWidthDip);
    const int new_h = dip_to_px(compact ? kCompactHeightDip : kNormalHeightDip);
    SetWindowPos(hwnd_, nullptr, rc.left, rc.top, new_w, new_h, SWP_NOZORDER | SWP_NOACTIVATE);
    update_layout();
}

void VisualizerWindow::set_always_on_top(bool enabled) {
    always_on_top_ = enabled;
    SetWindowPos(
        hwnd_,
        always_on_top_ ? HWND_TOPMOST : HWND_NOTOPMOST,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void VisualizerWindow::toggle_visibility() {
    if (hidden_to_tray_ || !IsWindowVisible(hwnd_)) {
        hidden_to_tray_ = false;
        ShowWindow(hwnd_, SW_RESTORE);
        SetForegroundWindow(hwnd_);
    } else {
        hidden_to_tray_ = true;
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void VisualizerWindow::cycle_mode() {
    const int next = (static_cast<int>(mode_) + 1) % 4;
    mode_ = static_cast<VisualizerMode>(next);
}

void VisualizerWindow::cycle_theme() {
    const auto themes = pulse::core::builtin_themes();
    if (!themes.empty()) {
        theme_index_ = (theme_index_ + 1) % themes.size();
    }
}

VisualizerWindow::ButtonId VisualizerWindow::hit_test(float dip_x, float dip_y) const noexcept {
    for (const auto& b : buttons_) {
        if (rect_contains(b.rect, dip_x, dip_y)) {
            return b.id;
        }
    }
    return ButtonId::None;
}

void VisualizerWindow::handle_button_click(ButtonId id) {
    switch (id) {
        case ButtonId::PrevTrack:     smtc_.send_command(SmtcClient::Command::PreviousTrack); break;
        case ButtonId::PlayPause:     smtc_.send_command(SmtcClient::Command::TogglePlayPause); break;
        case ButtonId::NextTrack:     smtc_.send_command(SmtcClient::Command::NextTrack); break;
        case ButtonId::ModeSwitch:    cycle_mode(); break;
        case ButtonId::ThemeSwitch:   cycle_theme(); break;
        case ButtonId::PinTop:        set_always_on_top(!always_on_top_); break;
        case ButtonId::CompactToggle:
            compact_mode_ = !compact_mode_;
            apply_window_size(compact_mode_);
            break;
        case ButtonId::Minimize:      toggle_visibility(); break;
        case ButtonId::Close:         DestroyWindow(hwnd_); break;
        case ButtonId::None:          break;
    }
}

void VisualizerWindow::show_tray_menu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, kMenuShowHide,
                hidden_to_tray_ ? L"Показать PulseWave" : L"Свернуть в трей");
    AppendMenuW(menu, MF_STRING | (always_on_top_ ? MF_CHECKED : 0),
                kMenuAlwaysOnTop, L"Поверх всех окон [P]");
    AppendMenuW(menu, MF_STRING | (compact_mode_ ? MF_CHECKED : 0),
                kMenuCompact, L"Компактный режим [C]");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuNextMode, L"Сменить режим визуализации [1-4]");
    AppendMenuW(menu, MF_STRING, kMenuNextTheme, L"Сменить цветовую тему [T]");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuExit, L"Выход");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
}

void VisualizerWindow::update_cover_bitmap(const MediaSnapshot& snap) {
    if (!render_target_ || snap.thumbnail_revision == uploaded_thumb_rev_) {
        return;
    }
    uploaded_thumb_rev_ = snap.thumbnail_revision;
    cover_bitmap_.Reset();

    if (snap.thumbnail_width == 0 || snap.thumbnail_height == 0 || snap.thumbnail_pbgra.empty()) {
        return;
    }

    const D2D1_SIZE_U sz{snap.thumbnail_width, snap.thumbnail_height};
    const D2D1_BITMAP_PROPERTIES props{
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(dpi_),
        static_cast<float>(dpi_),
    };
    render_target_->CreateBitmap(
        sz, snap.thumbnail_pbgra.data(), snap.thumbnail_width * 4, props, &cover_bitmap_);
}

void VisualizerWindow::update_smooth_theme(float dt, const MediaSnapshot& snap) {
    const auto themes = pulse::core::builtin_themes();
    if (themes.empty()) {
        return;
    }
    pulse::core::VisualizerTheme target = themes[theme_index_ % themes.size()];
    if (target.adaptive_from_cover && snap.has_dominant_accent) {
        target = pulse::core::build_adaptive_theme(snap.dominant_accent);
    }

    const float t = std::clamp(dt * 7.0f, 0.0f, 1.0f);
    active_theme_.name = target.name;
    active_theme_.adaptive_from_cover = target.adaptive_from_cover;
    active_theme_.background = pulse::core::lerp_color(active_theme_.background, target.background, t);
    active_theme_.surface = pulse::core::lerp_color(active_theme_.surface, target.surface, t);
    active_theme_.primary = pulse::core::lerp_color(active_theme_.primary, target.primary, t);
    active_theme_.secondary = pulse::core::lerp_color(active_theme_.secondary, target.secondary, t);
    active_theme_.accent = pulse::core::lerp_color(active_theme_.accent, target.accent, t);
    active_theme_.text_primary = pulse::core::lerp_color(active_theme_.text_primary, target.text_primary, t);
    active_theme_.text_muted = pulse::core::lerp_color(active_theme_.text_muted, target.text_muted, t);
}

D2D1_COLOR_F VisualizerWindow::to_d2d(pulse::core::ColorRgb c, float alpha) const noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, alpha);
}

float VisualizerWindow::px_to_dip(int px) const noexcept {
    return static_cast<float>(px) * 96.0f / static_cast<float>(dpi_);
}

int VisualizerWindow::dip_to_px(float dip) const noexcept {
    return static_cast<int>(std::lround(dip * static_cast<float>(dpi_) / 96.0f));
}

void VisualizerWindow::on_render() {
    if (FAILED(ensure_device_resources()) || !render_target_ || !brush_) {
        return;
    }

    const MediaSnapshot snap = smtc_.snapshot();
    update_cover_bitmap(snap);
    update_smooth_theme(last_dt_, snap);

    const float w = compact_mode_ ? kCompactWidthDip : kNormalWidthDip;
    const float h = compact_mode_ ? kCompactHeightDip : kNormalHeightDip;

    render_target_->BeginDraw();
    draw_background_and_glow(w, h);
    draw_header(w, h, snap);
    draw_buttons(snap);
    draw_visualizer_canvas(w, h);
    if (!compact_mode_) {
        draw_footer(w, h, snap);
    }
    const HRESULT hr = render_target_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discard_device_resources();
    }
}

void VisualizerWindow::draw_background_and_glow(float w, float h) {
    render_target_->Clear(to_d2d(active_theme_.background, 1.0f));

    const float beat = analyzer_.beat_pulse();
    const float bass = analyzer_.bass_energy();

    // Subtle radial bass aura behind the visualizer
    std::array<D2D1_GRADIENT_STOP, 2> stops{{
        {0.0f, to_d2d(active_theme_.primary, 0.16f + 0.18f * beat + 0.08f * bass)},
        {1.0f, to_d2d(active_theme_.background, 0.0f)},
    }};
    ComPtr<ID2D1GradientStopCollection> stop_col;
    if (SUCCEEDED(render_target_->CreateGradientStopCollection(
            stops.data(), static_cast<UINT32>(stops.size()), &stop_col))) {
        ComPtr<ID2D1RadialGradientBrush> radial;
        const float cx = w * 0.5f;
        const float cy = compact_mode_ ? h * 0.72f : h * 0.62f;
        const float rx = w * (0.48f + 0.10f * beat);
        const float ry = h * (0.46f + 0.12f * beat);
        if (SUCCEEDED(render_target_->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), rx, ry),
                stop_col.Get(), &radial))) {
            render_target_->FillRectangle(D2D1::RectF(0, 0, w, h), radial.Get());
        }
    }

    // Subtle glass border
    brush_->SetColor(to_d2d(active_theme_.primary, 0.18f + 0.25f * beat));
    render_target_->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), 12.0f, 12.0f),
        brush_.Get(), 1.0f);
}

void VisualizerWindow::draw_header(float w, float h, const MediaSnapshot& snap) {
    (void)h;
    const float art_x = 16.0f;
    const float art_y = 14.0f;
    const float art_size = compact_mode_ ? 48.0f : 58.0f;
    const D2D1_RECT_F art_rect = D2D1::RectF(art_x, art_y, art_x + art_size, art_y + art_size);
    const D2D1_ROUNDED_RECT art_rrect = D2D1::RoundedRect(art_rect, 10.0f, 10.0f);

    const float beat = analyzer_.beat_pulse();
    brush_->SetColor(to_d2d(active_theme_.surface, 0.95f));
    render_target_->FillRoundedRectangle(art_rrect, brush_.Get());

    if (cover_bitmap_) {
        ComPtr<ID2D1RoundedRectangleGeometry> clip_geo;
        if (SUCCEEDED(d2d_factory_->CreateRoundedRectangleGeometry(art_rrect, &clip_geo))) {
            ComPtr<ID2D1Layer> layer;
            if (SUCCEEDED(render_target_->CreateLayer(&layer))) {
                render_target_->PushLayer(
                    D2D1::LayerParameters(art_rect, clip_geo.Get()), layer.Get());
                render_target_->DrawBitmap(cover_bitmap_.Get(), art_rect);
                render_target_->PopLayer();
            } else {
                render_target_->DrawBitmap(cover_bitmap_.Get(), art_rect);
            }
        }
    } else {
        // Fallback glowing mini equalizer inside cover box
        for (int i = 0; i < 5; ++i) {
            const float bh = 10.0f + 16.0f * (0.5f + 0.5f * std::sin(elapsed_time_ * 4.0f + i * 1.1f));
            const float bx = art_x + 11.0f + i * 7.5f;
            const float cy = art_y + art_size * 0.5f;
            brush_->SetColor(to_d2d(i % 2 == 0 ? active_theme_.primary : active_theme_.secondary, 0.88f));
            render_target_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(bx, cy - bh * 0.5f, bx + 4.0f, cy + bh * 0.5f), 2.0f, 2.0f),
                brush_.Get());
        }
    }

    // Bass-reactive frame around album art
    brush_->SetColor(to_d2d(active_theme_.primary, 0.35f + 0.60f * beat));
    render_target_->DrawRoundedRectangle(art_rrect, brush_.Get(), 1.2f + 1.0f * beat);

    // Track title & artist
    const auto formatted = pulse::core::format_track_display(
        snap.title, snap.artist, snap.album, snap.app_id);

    const float text_x = art_x + art_size + 14.0f;
    const float text_right = w - 120.0f;

    // Source badge in normal mode on top left beside cover
    if (!compact_mode_) {
        const wchar_t* badge = formatted.is_yandex_source
            ? L"Яндекс Музыка"
            : (snap.has_session ? L"Системный плеер" : L"WASAPI Live");
        const D2D1_RECT_F badge_rect = D2D1::RectF(text_x, 14.0f, text_x + 116.0f, 30.0f);
        brush_->SetColor(to_d2d(formatted.is_yandex_source ? active_theme_.primary : active_theme_.surface,
                                formatted.is_yandex_source ? 0.22f : 0.90f));
        render_target_->FillRoundedRectangle(D2D1::RoundedRect(badge_rect, 6.0f, 6.0f), brush_.Get());
        brush_->SetColor(to_d2d(formatted.is_yandex_source ? active_theme_.primary : active_theme_.text_muted, 0.95f));
        if (font_small_center_) {
            render_target_->DrawTextW(
                badge, static_cast<UINT32>(wcslen(badge)),
                font_small_center_.Get(), badge_rect, brush_.Get());
        }
    }

    const float title_top = compact_mode_ ? 36.0f : 33.0f;
    if (font_title_) {
        brush_->SetColor(to_d2d(active_theme_.text_primary, 0.98f));
        const D2D1_RECT_F title_rect = D2D1::RectF(text_x, title_top, text_right, title_top + 22.0f);
        render_target_->DrawTextW(
            formatted.primary.c_str(), static_cast<UINT32>(formatted.primary.size()),
            font_title_.Get(), title_rect, brush_.Get());
    }

    if (font_subtitle_) {
        brush_->SetColor(to_d2d(active_theme_.text_muted, 0.92f));
        const D2D1_RECT_F sub_rect = D2D1::RectF(text_x, title_top + 21.0f, text_right, title_top + 40.0f);
        render_target_->DrawTextW(
            formatted.secondary.c_str(), static_cast<UINT32>(formatted.secondary.size()),
            font_subtitle_.Get(), sub_rect, brush_.Get());
    }

    // Track progress bar in normal mode
    if (!compact_mode_ && snap.duration_seconds > 0) {
        const float prog_y = 84.0f;
        const float prog_x0 = 16.0f;
        const float prog_x1 = w - 102.0f;
        const float frac = std::clamp(
            static_cast<float>(snap.position_seconds) / static_cast<float>(snap.duration_seconds),
            0.0f, 1.0f);

        brush_->SetColor(to_d2d(active_theme_.surface, 0.95f));
        render_target_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(prog_x0, prog_y, prog_x1, prog_y + 4.0f), 2.0f, 2.0f),
            brush_.Get());

        const float fill_x = prog_x0 + (prog_x1 - prog_x0) * frac;
        if (fill_x > prog_x0 + 1.0f) {
            brush_->SetColor(to_d2d(active_theme_.primary, 0.95f));
            render_target_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(prog_x0, prog_y, fill_x, prog_y + 4.0f), 2.0f, 2.0f),
                brush_.Get());
        }

        const std::wstring time_str =
            pulse::core::format_duration(snap.position_seconds) + L" / " +
            pulse::core::format_duration(snap.duration_seconds);
        if (font_small_) {
            brush_->SetColor(to_d2d(active_theme_.text_muted, 0.90f));
            render_target_->DrawTextW(
                time_str.c_str(), static_cast<UINT32>(time_str.size()),
                font_small_.Get(), D2D1::RectF(prog_x1 + 8.0f, prog_y - 7.0f, w - 14.0f, prog_y + 11.0f),
                brush_.Get());
        }
    }
}

void VisualizerWindow::draw_buttons(const MediaSnapshot& snap) {
    for (const auto& b : buttons_) {
        const bool hovered = (b.id == hovered_btn_);
        const bool pressed = (b.id == pressed_btn_);
        const float bg_alpha = pressed ? 0.95f : (hovered ? 0.85f : 0.55f);

        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            b.rect,
            (b.id == ButtonId::PlayPause) ? 14.0f : 7.0f,
            (b.id == ButtonId::PlayPause) ? 14.0f : 7.0f);

        if (b.id == ButtonId::PlayPause) {
            brush_->SetColor(to_d2d(active_theme_.primary, hovered ? 1.0f : 0.90f));
            render_target_->FillRoundedRectangle(rr, brush_.Get());
        } else if (b.id == ButtonId::PinTop && always_on_top_) {
            brush_->SetColor(to_d2d(active_theme_.primary, 0.30f));
            render_target_->FillRoundedRectangle(rr, brush_.Get());
        } else if (b.id == ButtonId::CompactToggle && compact_mode_) {
            brush_->SetColor(to_d2d(active_theme_.primary, 0.30f));
            render_target_->FillRoundedRectangle(rr, brush_.Get());
        } else {
            brush_->SetColor(to_d2d(active_theme_.surface, bg_alpha));
            render_target_->FillRoundedRectangle(rr, brush_.Get());
        }

        const float cx = 0.5f * (b.rect.left + b.rect.right);
        const float cy = 0.5f * (b.rect.top + b.rect.bottom);

        switch (b.id) {
            case ButtonId::PlayPause: {
                brush_->SetColor(to_d2d(active_theme_.background, 1.0f));
                if (snap.is_playing) {
                    render_target_->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(cx - 5.0f, cy - 6.0f, cx - 1.5f, cy + 6.0f), 1.0f, 1.0f),
                        brush_.Get());
                    render_target_->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(cx + 1.5f, cy - 6.0f, cx + 5.0f, cy + 6.0f), 1.0f, 1.0f),
                        brush_.Get());
                } else {
                    ComPtr<ID2D1PathGeometry> path;
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&path)) &&
                        SUCCEEDED(path->Open(&sink))) {
                        sink->BeginFigure(D2D1::Point2F(cx - 4.0f, cy - 6.5f), D2D1_FIGURE_BEGIN_FILLED);
                        sink->AddLine(D2D1::Point2F(cx + 6.5f, cy));
                        sink->AddLine(D2D1::Point2F(cx - 4.0f, cy + 6.5f));
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        render_target_->FillGeometry(path.Get(), brush_.Get());
                    }
                }
                break;
            }
            case ButtonId::PrevTrack: {
                brush_->SetColor(to_d2d(active_theme_.text_primary, hovered ? 1.0f : 0.85f));
                render_target_->FillRectangle(D2D1::RectF(cx - 5.5f, cy - 5.0f, cx - 3.5f, cy + 5.0f), brush_.Get());
                ComPtr<ID2D1PathGeometry> path;
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&path)) &&
                    SUCCEEDED(path->Open(&sink))) {
                    sink->BeginFigure(D2D1::Point2F(cx + 5.0f, cy - 5.0f), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(D2D1::Point2F(cx - 2.5f, cy));
                    sink->AddLine(D2D1::Point2F(cx + 5.0f, cy + 5.0f));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                    render_target_->FillGeometry(path.Get(), brush_.Get());
                }
                break;
            }
            case ButtonId::NextTrack: {
                brush_->SetColor(to_d2d(active_theme_.text_primary, hovered ? 1.0f : 0.85f));
                render_target_->FillRectangle(D2D1::RectF(cx + 3.5f, cy - 5.0f, cx + 5.5f, cy + 5.0f), brush_.Get());
                ComPtr<ID2D1PathGeometry> path;
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&path)) &&
                    SUCCEEDED(path->Open(&sink))) {
                    sink->BeginFigure(D2D1::Point2F(cx - 5.0f, cy - 5.0f), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(D2D1::Point2F(cx + 2.5f, cy));
                    sink->AddLine(D2D1::Point2F(cx - 5.0f, cy + 5.0f));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                    render_target_->FillGeometry(path.Get(), brush_.Get());
                }
                break;
            }
            case ButtonId::ModeSwitch: {
                brush_->SetColor(to_d2d(active_theme_.text_primary, 0.95f));
                const wchar_t* label = mode_label(mode_);
                if (font_small_center_) {
                    render_target_->DrawTextW(
                        label, static_cast<UINT32>(wcslen(label)),
                        font_small_center_.Get(), b.rect, brush_.Get());
                }
                break;
            }
            case ButtonId::ThemeSwitch: {
                brush_->SetColor(to_d2d(active_theme_.primary, 0.95f));
                render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 3.0f, cy), 4.5f, 4.5f), brush_.Get());
                brush_->SetColor(to_d2d(active_theme_.secondary, 0.95f));
                render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 3.5f, cy), 4.5f, 4.5f), brush_.Get());
                break;
            }
            case ButtonId::PinTop: {
                brush_->SetColor(to_d2d(always_on_top_ ? active_theme_.primary : active_theme_.text_muted, 0.95f));
                const wchar_t* label = L"TOP";
                if (font_small_center_) {
                    render_target_->DrawTextW(label, 3, font_small_center_.Get(), b.rect, brush_.Get());
                }
                break;
            }
            case ButtonId::CompactToggle: {
                brush_->SetColor(to_d2d(compact_mode_ ? active_theme_.primary : active_theme_.text_muted, 0.95f));
                const wchar_t* label = compact_mode_ ? L"FULL" : L"MINI";
                if (font_small_center_) {
                    render_target_->DrawTextW(label, 4, font_small_center_.Get(), b.rect, brush_.Get());
                }
                break;
            }
            case ButtonId::Minimize:
                brush_->SetColor(to_d2d(active_theme_.text_muted, hovered ? 1.0f : 0.85f));
                render_target_->DrawLine(
                    D2D1::Point2F(cx - 4.5f, cy + 3.0f),
                    D2D1::Point2F(cx + 4.5f, cy + 3.0f),
                    brush_.Get(), 1.6f);
                break;
            case ButtonId::Close:
                brush_->SetColor(hovered ? D2D1::ColorF(1.0f, 0.42f, 0.46f, 1.0f)
                                         : to_d2d(active_theme_.text_muted, 0.85f));
                render_target_->DrawLine(D2D1::Point2F(cx - 4.0f, cy - 4.0f), D2D1::Point2F(cx + 4.0f, cy + 4.0f), brush_.Get(), 1.6f);
                render_target_->DrawLine(D2D1::Point2F(cx + 4.0f, cy - 4.0f), D2D1::Point2F(cx - 4.0f, cy + 4.0f), brush_.Get(), 1.6f);
                break;
            case ButtonId::None:
                break;
        }
    }
}

void VisualizerWindow::draw_visualizer_canvas(float w, float h) {
    const float top = compact_mode_ ? 82.0f : 98.0f;
    const float bottom = compact_mode_ ? (h - 12.0f) : (h - 36.0f);
    const D2D1_RECT_F area = D2D1::RectF(16.0f, top, w - 16.0f, bottom);

    // Subtle recessed dark-glass panel
    brush_->SetColor(to_d2d(active_theme_.surface, 0.60f));
    render_target_->FillRoundedRectangle(D2D1::RoundedRect(area, 12.0f, 12.0f), brush_.Get());

    const D2D1_RECT_F inner = D2D1::RectF(area.left + 10.0f, area.top + 10.0f, area.right - 10.0f, area.bottom - 10.0f);
    switch (mode_) {
        case VisualizerMode::SpectrumBars:   draw_spectrum_bars(inner); break;
        case VisualizerMode::Waveform:       draw_waveform(inner); break;
        case VisualizerMode::RadialOrb:      draw_radial_orb(inner); break;
        case VisualizerMode::MirrorSpectrum: draw_mirror_spectrum(inner); break;
    }
}

void VisualizerWindow::draw_spectrum_bars(const D2D1_RECT_F& area) {
    const bool live = analyzer_.is_active();
    const auto bands = live ? analyzer_.bands() : std::span<const float>(ambient_bands_);
    const auto peaks = analyzer_.peaks();
    if (bands.empty()) return;

    const float aw = area.right - area.left;
    const float ah = area.bottom - area.top;
    const std::size_t n = bands.size();
    const float slot_w = aw / static_cast<float>(n);
    const float bar_w = std::max(2.5f, slot_w * 0.64f);
    const float gap = (slot_w - bar_w) * 0.5f;

    for (std::size_t i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(std::max<std::size_t>(1, n - 1));
        const float val = std::clamp(bands[i], 0.02f, 1.0f);
        const float bh = std::max(3.0f, val * (ah - 6.0f));
        const float bx0 = area.left + static_cast<float>(i) * slot_w + gap;
        const float bx1 = bx0 + bar_w;
        const float by1 = area.bottom;
        const float by0 = by1 - bh;

        const pulse::core::ColorRgb col = pulse::core::lerp_color(active_theme_.primary, active_theme_.secondary, t);

        // Soft glow halo
        brush_->SetColor(to_d2d(col, 0.18f + 0.16f * val));
        render_target_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(bx0 - 1.5f, by0 - 2.0f, bx1 + 1.5f, by1), 3.0f, 3.0f),
            brush_.Get());

        // Main vivid bar
        brush_->SetColor(to_d2d(col, live ? 0.94f : 0.45f));
        render_target_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(bx0, by0, bx1, by1), bar_w * 0.45f, bar_w * 0.45f),
            brush_.Get());

        // Floating peak cap
        if (live && i < peaks.size()) {
            const float p = std::clamp(peaks[i], val, 1.0f);
            const float py = area.bottom - std::max(4.0f, p * (ah - 6.0f)) - 3.0f;
            brush_->SetColor(to_d2d(active_theme_.accent, 0.92f));
            render_target_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(bx0, py, bx1, py + 2.2f), 1.0f, 1.0f),
                brush_.Get());
        }
    }
}

void VisualizerWindow::draw_waveform(const D2D1_RECT_F& area) {
    const auto wave = analyzer_.waveform();
    if (wave.size() < 2) return;

    const bool live = analyzer_.is_active();
    const float aw = area.right - area.left;
    const float ah = area.bottom - area.top;
    const float cy = 0.5f * (area.top + area.bottom);
    const float amp = ah * 0.44f;

    // Center subtle baseline
    brush_->SetColor(to_d2d(active_theme_.text_muted, 0.18f));
    render_target_->DrawLine(D2D1::Point2F(area.left, cy), D2D1::Point2F(area.right, cy), brush_.Get(), 1.0f);

    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(d2d_factory_->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) {
        return;
    }

    float wave_peak = 0.22f;
    if (live) {
        for (float s : wave) {
            wave_peak = std::max(wave_peak, std::fabs(s));
        }
    }
    const float wave_gain = 0.90f / wave_peak;

    auto sample_y = [&](std::size_t idx) -> float {
        if (live) {
            return cy - std::clamp(wave[idx] * wave_gain, -1.0f, 1.0f) * amp;
        }
        const float t = static_cast<float>(idx) / static_cast<float>(wave.size() - 1);
        const float s = std::sin(t * 14.0f - elapsed_time_ * 2.5f) * 0.14f * std::sin(t * 3.14159f);
        return cy - s * amp;
    };

    sink->BeginFigure(D2D1::Point2F(area.left, sample_y(0)), D2D1_FIGURE_BEGIN_HOLLOW);
    for (std::size_t i = 1; i < wave.size(); ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(wave.size() - 1);
        const float x = area.left + t * aw;
        sink->AddLine(D2D1::Point2F(x, sample_y(i)));
    }
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();

    brush_->SetColor(to_d2d(active_theme_.secondary, live ? 0.25f : 0.14f));
    render_target_->DrawGeometry(path.Get(), brush_.Get(), 7.0f);

    brush_->SetColor(to_d2d(active_theme_.primary, live ? 0.55f : 0.30f));
    render_target_->DrawGeometry(path.Get(), brush_.Get(), 3.6f);

    brush_->SetColor(to_d2d(active_theme_.accent, live ? 0.98f : 0.65f));
    render_target_->DrawGeometry(path.Get(), brush_.Get(), 1.8f);
}

void VisualizerWindow::draw_radial_orb(const D2D1_RECT_F& area) {
    const bool live = analyzer_.is_active();
    const auto bands = live ? analyzer_.bands() : std::span<const float>(ambient_bands_);
    if (bands.empty()) return;

    const float aw = area.right - area.left;
    const float ah = area.bottom - area.top;
    const float cx = 0.5f * (area.left + area.right);
    const float cy = 0.5f * (area.top + area.bottom);
    const float max_r = std::min(aw, ah) * 0.47f;
    const float base_r = max_r * (0.42f + 0.08f * analyzer_.beat_pulse());

    // Inner pulsing core
    brush_->SetColor(to_d2d(active_theme_.primary, 0.20f + 0.28f * analyzer_.beat_pulse()));
    render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), base_r * 0.92f, base_r * 0.92f), brush_.Get());

    brush_->SetColor(to_d2d(active_theme_.accent, 0.60f + 0.35f * analyzer_.beat_pulse()));
    render_target_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), base_r, base_r), brush_.Get(), 1.6f);

    const std::size_t n = bands.size();
    const float rot = elapsed_time_ * 0.25f;
    for (std::size_t i = 0; i < n; ++i) {
        const float frac = static_cast<float>(i) / static_cast<float>(n);
        const float angle = rot + frac * kTwoPi;
        const float val = std::clamp(bands[i], 0.02f, 1.0f);
        const float r0 = base_r + 3.0f;
        const float r1 = r0 + val * (max_r - base_r);

        const float cos_a = std::cos(angle);
        const float sin_a = std::sin(angle);
        const pulse::core::ColorRgb col = pulse::core::lerp_color(active_theme_.primary, active_theme_.secondary, frac);

        brush_->SetColor(to_d2d(col, live ? 0.94f : 0.48f));
        render_target_->DrawLine(
            D2D1::Point2F(cx + cos_a * r0, cy + sin_a * r0),
            D2D1::Point2F(cx + cos_a * r1, cy + sin_a * r1),
            brush_.Get(), compact_mode_ ? 2.2f : 3.2f);
    }
}

void VisualizerWindow::draw_mirror_spectrum(const D2D1_RECT_F& area) {
    const bool live = analyzer_.is_active();
    const auto bands = live ? analyzer_.bands() : std::span<const float>(ambient_bands_);
    if (bands.empty()) return;

    const float aw = area.right - area.left;
    const float ah = area.bottom - area.top;
    const float cy = 0.5f * (area.top + area.bottom);
    const std::size_t n = bands.size();
    const float slot_w = aw / static_cast<float>(n);
    const float bar_w = std::max(2.5f, slot_w * 0.62f);
    const float gap = (slot_w - bar_w) * 0.5f;

    brush_->SetColor(to_d2d(active_theme_.accent, 0.25f));
    render_target_->DrawLine(D2D1::Point2F(area.left, cy), D2D1::Point2F(area.right, cy), brush_.Get(), 1.0f);

    for (std::size_t i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(std::max<std::size_t>(1, n - 1));
        const float val = std::clamp(bands[i], 0.03f, 1.0f);
        const float half_h = std::max(2.0f, val * ah * 0.47f);
        const float bx0 = area.left + static_cast<float>(i) * slot_w + gap;
        const float bx1 = bx0 + bar_w;

        const pulse::core::ColorRgb col = pulse::core::lerp_color(active_theme_.secondary, active_theme_.primary, t);
        brush_->SetColor(to_d2d(col, live ? 0.92f : 0.46f));
        render_target_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(bx0, cy - half_h, bx1, cy + half_h), bar_w * 0.45f, bar_w * 0.45f),
            brush_.Get());
    }
}

void VisualizerWindow::draw_footer(float w, float h, const MediaSnapshot& snap) {
    (void)snap;
    const float y0 = h - 30.0f;
    const float y1 = h - 8.0f;

    const bool active = analyzer_.is_active();
    const bool capturing = capture_.is_capturing();
    brush_->SetColor(active ? to_d2d(active_theme_.primary, 0.98f)
                            : (capturing ? D2D1::ColorF(0.35f, 0.85f, 0.55f, 0.9f)
                                         : D2D1::ColorF(0.95f, 0.40f, 0.40f, 0.9f)));
    render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(22.0f, 0.5f * (y0 + y1)), 3.8f, 3.8f), brush_.Get());

    const std::wstring dev = capture_.device_name();
    const std::wstring status = active
        ? (dev + L" · " + std::to_wstring(capture_.sample_rate() / 1000) + L" кГц · " + active_theme_.name)
        : (capturing ? (L"Ожидание звука (" + dev + L") · " + active_theme_.name)
                     : L"Поиск аудиоустройства...");

    if (font_small_) {
        brush_->SetColor(to_d2d(active_theme_.text_muted, 0.88f));
        render_target_->DrawTextW(
            status.c_str(), static_cast<UINT32>(status.size()),
            font_small_.Get(), D2D1::RectF(32.0f, y0, w - 180.0f, y1), brush_.Get());

        const wchar_t* hint = L"[1-4] Режим · [T] Тема · [Space] Пауза";
        D2D1_RECT_F hint_rc = D2D1::RectF(w - 235.0f, y0, w - 16.0f, y1);
        font_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        render_target_->DrawTextW(hint, static_cast<UINT32>(wcslen(hint)), font_small_.Get(), hint_rc, brush_.Get());
        font_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }
}

}  // namespace pulse::win
