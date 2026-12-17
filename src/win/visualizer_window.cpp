#include "win/visualizer_window.hpp"

#include "core/media_session_logic.hpp"

#include <dwmapi.h>
#include <mmsystem.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace pulse::win {

using Microsoft::WRL::ComPtr;
using pulse::core::ControlId;
using pulse::core::LayoutMode;
using pulse::core::UiRect;

namespace {

constexpr wchar_t kWindowClassName[] = L"PulseWaveStudioClass";
constexpr UINT_PTR kTimerIdRender = 1;
constexpr UINT kWmTrayIcon = WM_APP + 101;

constexpr int kMenuShowHide = 1001;
constexpr int kMenuAlwaysOnTop = 1002;
constexpr int kMenuDock = 1003;
constexpr int kMenuNextMode = 1004;
constexpr int kMenuNextTheme = 1005;
constexpr int kMenuExit = 1006;
constexpr int kMenuVoiceFilter = 1007;

constexpr float kMinDragStudioW = 330.0f;
constexpr float kMinDragStudioH = 175.0f;
constexpr float kMaxStudioWidthDip = 1100.0f;
constexpr float kMaxStudioHeightDip = 640.0f;
constexpr float kTwoPi = 6.283185307179586f;

HICON create_studio_icon() {
    constexpr int kSize = 32;
    std::vector<std::uint32_t> pixels(kSize * kSize, 0x00000000);
    auto set_px = [&](int x, int y, std::uint32_t argb) {
        if (x >= 0 && x < kSize && y >= 0 && y < kSize) {
            pixels[static_cast<std::size_t>(y) * kSize + x] = argb;
        }
    };

    for (int y = 2; y < kSize - 2; ++y) {
        for (int x = 2; x < kSize - 2; ++x) {
            const bool border = (x == 2 || x == kSize - 3 || y == 2 || y == kSize - 3);
            set_px(x, y, border ? 0xFF2A2D38 : 0xFF131418);
        }
    }
    constexpr int bars[5] = {8, 16, 20, 14, 10};
    constexpr int bx[5] = {7, 11, 15, 19, 23};
    for (int i = 0; i < 5; ++i) {
        const int top = 24 - bars[i];
        for (int y = top; y <= 24; ++y) {
            set_px(bx[i], y, 0xFFFFCC00);
            set_px(bx[i] + 1, y, 0xFFFFCC00);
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
    ICONINFO ii{TRUE, 0, 0, mask_bmp, color_bmp};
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

bool is_mode_control(ControlId id) noexcept {
    return id == ControlId::ModeSpectrum || id == ControlId::ModeWave ||
           id == ControlId::ModeOrb || id == ControlId::ModeMirror;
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
        DWRITE_FONT_STRETCH_NORMAL, 15.0f, L"ru-ru", &font_title_);
    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"ru-ru", &font_artist_);
    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"ru-ru", &font_caption_);
    dwrite_factory_->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"ru-ru", &font_caption_center_);
    dwrite_factory_->CreateTextFormat(
        L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"en-us", &font_mono_);
    dwrite_factory_->CreateTextFormat(
        L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"en-us", &font_mono_right_);

    auto configure_fmt = [&](IDWriteTextFormat* fmt, DWRITE_TEXT_ALIGNMENT align) {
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
    configure_fmt(font_title_.Get(), DWRITE_TEXT_ALIGNMENT_LEADING);
    configure_fmt(font_artist_.Get(), DWRITE_TEXT_ALIGNMENT_LEADING);
    configure_fmt(font_caption_.Get(), DWRITE_TEXT_ALIGNMENT_LEADING);
    configure_fmt(font_caption_center_.Get(), DWRITE_TEXT_ALIGNMENT_CENTER);
    configure_fmt(font_mono_.Get(), DWRITE_TEXT_ALIGNMENT_LEADING);
    configure_fmt(font_mono_right_.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

    app_icon_ = create_studio_icon();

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

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const UINT sys_dpi = GetDpiForSystem();
    dpi_ = sys_dpi > 0 ? sys_dpi : 96;
    const int init_w = dip_to_px(studio_width_dip_);
    const int init_h = dip_to_px(studio_height_dip_);
    const int pos_x = work.left + ((work.right - work.left) - init_w) / 2;
    const int pos_y = work.top + ((work.bottom - work.top) - init_h) / 2;

    hwnd_ = CreateWindowExW(
        WS_EX_APPWINDOW | WS_EX_LAYERED,
        kWindowClassName,
        L"PulseWave",
        WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU | WS_THICKFRAME,
        pos_x, pos_y, init_w, init_h,
        nullptr, nullptr, hinstance_, this);

    if (!hwnd_) {
        return false;
    }

    dpi_ = GetDpiForWindow(hwnd_);
    if (dpi_ == 0) dpi_ = 96;

    // Initialize offscreen layered surface at alpha=0 before showing so corners are transparent and fade-in is smooth
    constexpr DWORD kDwmWindowCornerPref = 33;
    constexpr DWORD kDwmDoNotRound = 1;
    DwmSetWindowAttribute(hwnd_, kDwmWindowCornerPref, &kDwmDoNotRound, sizeof(kDwmDoNotRound));

    window_alpha_ = 0.0f;
    applied_alpha_byte_ = 0;

    tray_data_.cbSize = sizeof(NOTIFYICONDATAW);
    tray_data_.hWnd = hwnd_;
    tray_data_.uID = 1;
    tray_data_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray_data_.uCallbackMessage = kWmTrayIcon;
    tray_data_.hIcon = app_icon_ ? app_icon_ : LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(tray_data_.szTip, L"PulseWave — Аудио Визуализатор");
    tray_added_ = (Shell_NotifyIconW(NIM_ADD, &tray_data_) == TRUE);

    cached_devices_ = capture_.output_devices();
    rebuild_layout();
    on_render();
    ShowWindow(hwnd_, n_cmd_show);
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
        case WM_NCCALCSIZE:
            if (wp == TRUE) {
                return 0;
            }
            break;

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            if (layout_mode_ == LayoutMode::MiniTile) {
                const int min_w = dip_to_px(pulse::core::kMiniTileCollapsedWidth);
                const int max_w = dip_to_px(pulse::core::kMiniTileExpandedWidth);
                const int h = dip_to_px(pulse::core::kMiniTileHeight);
                mmi->ptMinTrackSize = {min_w, h};
                mmi->ptMaxTrackSize = {max_w, h};
            } else {
                mmi->ptMinTrackSize = {dip_to_px(kMinDragStudioW), dip_to_px(kMinDragStudioH)};
                mmi->ptMaxTrackSize = {dip_to_px(kMaxStudioWidthDip), dip_to_px(kMaxStudioHeightDip)};
            }
            return 0;
        }

        case WM_NCHITTEST: {
            if (layout_mode_ == LayoutMode::StudioCard && !settings_open_ && !device_menu_open_) {
                RECT rc{};
                GetWindowRect(hwnd_, &rc);
                const int x = GET_X_LPARAM(lp);
                const int y = GET_Y_LPARAM(lp);
                const int b = std::max(5, dip_to_px(6.0f));
                const bool left = x >= rc.left && x < rc.left + b;
                const bool right = x < rc.right && x >= rc.right - b;
                const bool top = y >= rc.top && y < rc.top + b;
                const bool bottom = y < rc.bottom && y >= rc.bottom - b;
                if (top && left) return HTTOPLEFT;
                if (top && right) return HTTOPRIGHT;
                if (bottom && left) return HTBOTTOMLEFT;
                if (bottom && right) return HTBOTTOMRIGHT;
                if (left) return HTLEFT;
                if (right) return HTRIGHT;
                if (top) return HTTOP;
                if (bottom) return HTBOTTOM;
            }
            return HTCLIENT;
        }

        case WM_ENTERSIZEMOVE:
            resizing_now_ = true;
            return 0;

        case WM_EXITSIZEMOVE:
            resizing_now_ = false;
            if (layout_mode_ == LayoutMode::StudioCard &&
                pulse::core::should_collapse_to_mini_tile(studio_width_dip_, studio_height_dip_)) {
                switch_layout_mode(LayoutMode::MiniTile);
            } else if (layout_mode_ == LayoutMode::MiniTile) {
                update_tile_anchor_from_screen();
            }
            return 0;

        case WM_TIMER:
            if (wp == kTimerIdRender) {
                on_tick();
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd_, &ps);
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_SIZE: {
            const UINT pw = LOWORD(lp);
            const UINT ph = HIWORD(lp);
            if (pw > 0 && ph > 0) {
                if (layout_mode_ == LayoutMode::StudioCard) {
                    studio_width_dip_ = px_to_dip(static_cast<int>(pw));
                    studio_height_dip_ = px_to_dip(static_cast<int>(ph));
                    if (!pulse::core::should_collapse_to_mini_tile(studio_width_dip_, studio_height_dip_)) {
                        restore_studio_w_dip_ = studio_width_dip_;
                        restore_studio_h_dip_ = studio_height_dip_;
                    }
                }
                rebuild_layout();
                if (!hidden_to_tray_) {
                    on_render();
                }
            }
            return 0;
        }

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
            rebuild_layout();
            if (!hidden_to_tray_) {
                on_render();
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (dragging_window_) {
                POINT cur{};
                GetCursorPos(&cur);
                int nx = drag_start_win_pos_.x + (cur.x - drag_start_cursor_.x);
                int ny = drag_start_win_pos_.y + (cur.y - drag_start_cursor_.y);
                RECT wr{};
                GetWindowRect(hwnd_, &wr);
                const int ww = wr.right - wr.left;
                const int wh = wr.bottom - wr.top;
                MONITORINFO mi{sizeof(mi)};
                if (GetMonitorInfoW(MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST), &mi)) {
                    if (layout_mode_ == LayoutMode::MiniTile) {
                        const int collapsed_px = dip_to_px(pulse::core::kMiniTileCollapsedWidth);
                        const int tile_off = (ww > collapsed_px + 2 && tile_anchor_right_)
                            ? (ww - collapsed_px)
                            : 0;
                        const int min_nx = mi.rcWork.left - tile_off;
                        const int max_nx = std::max<int>(min_nx, mi.rcWork.right - collapsed_px - tile_off);
                        nx = std::clamp<int>(nx, min_nx, max_nx);
                    } else {
                        nx = std::clamp<int>(nx, mi.rcWork.left, std::max<int>(mi.rcWork.left, mi.rcWork.right - ww));
                    }
                    ny = std::clamp<int>(ny, mi.rcWork.top, std::max<int>(mi.rcWork.top, mi.rcWork.bottom - wh));
                }
                SetWindowPos(hwnd_, nullptr, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                if (layout_mode_ == LayoutMode::MiniTile) {
                    tile_anchor_x_px_ = tile_anchor_right_ ? (nx + ww) : nx;
                }
                return 0;
            }

            const float x = px_to_dip(GET_X_LPARAM(lp));
            const float y = px_to_dip(GET_Y_LPARAM(lp));

            if (dragging_seek_) {
                seek_preview_ratio_ = pulse::core::slider_ratio_from_x(layout_.seek_bar, x);
                on_render();
                return 0;
            }
            if (dragging_volume_) {
                capture_.set_master_volume(pulse::core::slider_ratio_from_x(layout_.volume_bar, x));
                on_render();
                return 0;
            }

            const ControlId next_hover = pulse::core::hit_test_layout(layout_, x, y);
            if (next_hover != hovered_id_) {
                hovered_id_ = next_hover;
                on_render();
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            if (hovered_id_ != ControlId::None && !dragging_seek_ && !dragging_volume_) {
                hovered_id_ = ControlId::None;
                on_render();
            }
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && hovered_id_ != ControlId::None) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            const float x = px_to_dip(GET_X_LPARAM(lp));
            const float y = px_to_dip(GET_Y_LPARAM(lp));
            const ControlId hit = pulse::core::hit_test_layout(layout_, x, y);

            if (hit == ControlId::SeekBar) {
                dragging_seek_ = true;
                seek_preview_ratio_ = pulse::core::slider_ratio_from_x(layout_.seek_bar, x);
                SetCapture(hwnd_);
                on_render();
                return 0;
            }
            if (hit == ControlId::VolumeBar) {
                dragging_volume_ = true;
                capture_.set_master_volume(pulse::core::slider_ratio_from_x(layout_.volume_bar, x));
                SetCapture(hwnd_);
                on_render();
                return 0;
            }
            if (hit != ControlId::None) {
                pressed_id_ = hit;
                SetCapture(hwnd_);
                on_render();
                return 0;
            }

            if (settings_open_ && !layout_.settings_popover.contains(x, y)) {
                settings_open_ = false;
                rebuild_layout();
                on_render();
                return 0;
            }
            if (device_menu_open_ && !layout_.device_popover.contains(x, y)) {
                device_menu_open_ = false;
                rebuild_layout();
                on_render();
                return 0;
            }

            if ((settings_open_ && layout_.settings_popover.contains(x, y)) ||
                (device_menu_open_ && layout_.device_popover.contains(x, y))) {
                return 0;
            }

            dragging_window_ = true;
            GetCursorPos(&drag_start_cursor_);
            RECT win_rc{};
            GetWindowRect(hwnd_, &win_rc);
            drag_start_win_pos_ = {win_rc.left, win_rc.top};
            SetCapture(hwnd_);
            return 0;
        }

        case WM_LBUTTONUP: {
            if (dragging_window_) {
                dragging_window_ = false;
                ReleaseCapture();
                if (layout_mode_ == LayoutMode::MiniTile) {
                    update_tile_anchor_from_screen();
                }
                return 0;
            }

            const float x = px_to_dip(GET_X_LPARAM(lp));
            const float y = px_to_dip(GET_Y_LPARAM(lp));

            if (dragging_seek_) {
                dragging_seek_ = false;
                ReleaseCapture();
                const MediaSnapshot snap = smtc_.snapshot();
                if (snap.duration_seconds > 0) {
                    const std::int64_t target = pulse::core::seek_seconds_from_x(
                        layout_.seek_bar, x, snap.duration_seconds);
                    optimistic_seek_sec_ = target;
                    optimistic_seek_ms_ = GetTickCount64();
                    smtc_.seek_to(target);
                }
                on_render();
                return 0;
            }
            if (dragging_volume_) {
                dragging_volume_ = false;
                ReleaseCapture();
                on_render();
                return 0;
            }
            if (pressed_id_ != ControlId::None) {
                const ControlId hit = pulse::core::hit_test_layout(layout_, x, y);
                const ControlId target = pressed_id_;
                pressed_id_ = ControlId::None;
                ReleaseCapture();
                if (hit == target) {
                    handle_control_click(target, x);
                }
                if (IsWindow(hwnd_) && !hidden_to_tray_) {
                    on_render();
                }
                return 0;
            }
            break;
        }

        case WM_CAPTURECHANGED: {
            const bool was_dragging = dragging_window_;
            dragging_window_ = false;
            dragging_seek_ = false;
            dragging_volume_ = false;
            pressed_id_ = ControlId::None;
            if (was_dragging && layout_mode_ == LayoutMode::MiniTile) {
                update_tile_anchor_from_screen();
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            const float step = (delta > 0 ? 0.04f : -0.04f);
            capture_.set_master_volume(capture_.master_volume() + step);
            on_render();
            return 0;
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
                case 'M': capture_.toggle_mute(); break;
                case 'C':
                    switch_layout_mode(layout_mode_ == LayoutMode::StudioCard
                                           ? LayoutMode::MiniTile
                                           : LayoutMode::StudioCard);
                    break;
                case VK_SPACE:
                    smtc_.send_command(SmtcClient::CommandType::TogglePlayPause);
                    break;
                case VK_LEFT:
                    smtc_.send_command(SmtcClient::CommandType::PreviousTrack);
                    break;
                case VK_RIGHT:
                    smtc_.send_command(SmtcClient::CommandType::NextTrack);
                    break;
                case VK_ESCAPE:
                    if (settings_open_ || device_menu_open_) {
                        settings_open_ = false;
                        device_menu_open_ = false;
                        rebuild_layout();
                    } else {
                        toggle_visibility();
                    }
                    break;
                default:
                    return 0;
            }
            if (!hidden_to_tray_) {
                on_render();
            }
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
                case kMenuDock:
                    switch_layout_mode(layout_mode_ == LayoutMode::StudioCard
                                           ? LayoutMode::MiniTile
                                           : LayoutMode::StudioCard);
                    break;
                case kMenuNextMode:  cycle_mode(); on_render(); break;
                case kMenuNextTheme: cycle_theme(); on_render(); break;
                case kMenuVoiceFilter:
                    capture_.set_voice_filter_enabled(!capture_.voice_filter_enabled());
                    on_render();
                    break;
                case kMenuExit:      DestroyWindow(hwnd_); break;
                default: break;
            }
            return 0;

        case WM_CLOSE:
            if (close_to_tray_) {
                toggle_visibility();
                return 0;
            }
            DestroyWindow(hwnd_);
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
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(dpi_),
        static_cast<float>(dpi_),
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);

    const HRESULT hr = d2d_factory_->CreateDCRenderTarget(&props, &render_target_);
    if (SUCCEEDED(hr)) {
        render_target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        render_target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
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
    destroy_layer_surface();
    uploaded_thumb_rev_ = 0;
}

bool VisualizerWindow::ensure_layer_surface(int width_px, int height_px) {
    if (width_px <= 0 || height_px <= 0) {
        return false;
    }
    if (layer_dc_ && layer_bmp_ && layer_w_px_ == width_px && layer_h_px_ == height_px) {
        return true;
    }
    destroy_layer_surface();

    HDC screen_dc = GetDC(nullptr);
    layer_dc_ = CreateCompatibleDC(screen_dc);
    if (layer_dc_) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width_px;
        bmi.bmiHeader.biHeight = -height_px;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        layer_bmp_ = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (layer_bmp_) {
            layer_old_bmp_ = SelectObject(layer_dc_, layer_bmp_);
            layer_w_px_ = width_px;
            layer_h_px_ = height_px;
        }
    }
    ReleaseDC(nullptr, screen_dc);
    if (!layer_dc_ || !layer_bmp_) {
        destroy_layer_surface();
        return false;
    }
    return true;
}

void VisualizerWindow::destroy_layer_surface() {
    if (layer_dc_) {
        if (layer_old_bmp_) {
            SelectObject(layer_dc_, layer_old_bmp_);
            layer_old_bmp_ = nullptr;
        }
        if (layer_bmp_) {
            DeleteObject(layer_bmp_);
            layer_bmp_ = nullptr;
        }
        DeleteDC(layer_dc_);
        layer_dc_ = nullptr;
    } else if (layer_bmp_) {
        DeleteObject(layer_bmp_);
        layer_bmp_ = nullptr;
    }
    layer_w_px_ = 0;
    layer_h_px_ = 0;
}

void VisualizerWindow::rebuild_layout() {
    RECT rc{};
    float w = studio_width_dip_;
    float h = studio_height_dip_;
    float eased = pulse::core::ease_out_cubic(tile_expand_t_);
    if (layout_mode_ == LayoutMode::MiniTile) {
        w = pulse::core::kMiniTileCollapsedWidth +
            (pulse::core::kMiniTileExpandedWidth - pulse::core::kMiniTileCollapsedWidth) * eased;
        h = pulse::core::kMiniTileHeight;
    } else if (hwnd_ && GetClientRect(hwnd_, &rc) && (rc.right - rc.left) > 0 && (rc.bottom - rc.top) > 0) {
        w = px_to_dip(rc.right - rc.left);
        h = px_to_dip(rc.bottom - rc.top);
    }
    layout_ = pulse::core::compute_studio_layout(
        w, h, layout_mode_, settings_open_, device_menu_open_,
        cached_devices_.size(), eased, tile_anchor_right_);
}

void VisualizerWindow::update_tile_anchor_from_screen() {
    if (!hwnd_) return;
    RECT rc{};
    GetWindowRect(hwnd_, &rc);
    const int collapsed_px = dip_to_px(pulse::core::kMiniTileCollapsedWidth);
    const int expanded_px = dip_to_px(pulse::core::kMiniTileExpandedWidth);
    const int win_w = rc.right - rc.left;
    const bool currently_expanded = (layout_mode_ == LayoutMode::MiniTile && win_w > collapsed_px + 2);

    const int tile_left = currently_expanded
        ? (tile_anchor_right_ ? (rc.right - collapsed_px) : rc.left)
        : rc.left;
    const int tile_right = tile_left + collapsed_px;
    const bool prev_anchor_right = tile_anchor_right_;

    MONITORINFO mi{sizeof(mi)};
    const POINT tile_center{tile_left + collapsed_px / 2, (rc.top + rc.bottom) / 2};
    HMONITOR mon = MonitorFromPoint(tile_center, MONITOR_DEFAULTTONEAREST);
    if (GetMonitorInfoW(mon, &mi)) {
        if (tile_left + expanded_px > mi.rcWork.right && tile_right - expanded_px >= mi.rcWork.left) {
            tile_anchor_right_ = true;
            tile_anchor_x_px_ = tile_right;
        } else {
            tile_anchor_right_ = false;
            tile_anchor_x_px_ = tile_left;
        }
    } else {
        tile_anchor_right_ = false;
        tile_anchor_x_px_ = tile_left;
    }

    if (currently_expanded && tile_anchor_right_ != prev_anchor_right) {
        const int nx = tile_anchor_right_ ? (tile_anchor_x_px_ - win_w) : tile_anchor_x_px_;
        SetWindowPos(hwnd_, nullptr, nx, rc.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        rebuild_layout();
        if (!hidden_to_tray_) {
            on_render();
        }
    }
}

void VisualizerWindow::apply_window_opacity() {
    const float eased = pulse::core::ease_out_cubic(window_alpha_);
    applied_alpha_byte_ = static_cast<BYTE>(std::clamp(std::lround(eased * 248.0f), 0L, 255L));
}

void VisualizerWindow::switch_layout_mode(LayoutMode next_mode) {
    layout_mode_ = next_mode;
    settings_open_ = false;
    device_menu_open_ = false;
    popover_alpha_ = 0.0f;

    // Gentle fade-in transition on mode switch
    window_alpha_ = 0.45f;
    apply_window_opacity();

    RECT rc{};
    GetWindowRect(hwnd_, &rc);

    if (layout_mode_ == LayoutMode::MiniTile) {
        tile_expand_t_ = 0.0f;
        tile_hover_want_ = false;
        tile_leave_timer_ = 0.0f;
        const int w_px = dip_to_px(pulse::core::kMiniTileCollapsedWidth);
        const int h_px = dip_to_px(pulse::core::kMiniTileHeight);
        SetWindowPos(hwnd_, nullptr, rc.left, rc.top, w_px, h_px, SWP_NOZORDER | SWP_NOACTIVATE);
        update_tile_anchor_from_screen();
    } else {
        studio_width_dip_ = std::max(400.0f, restore_studio_w_dip_);
        studio_height_dip_ = std::max(220.0f, restore_studio_h_dip_);
        const int w_px = dip_to_px(studio_width_dip_);
        const int h_px = dip_to_px(studio_height_dip_);

        // Keep Studio Card cleanly inside work area when expanding back from a corner
        int nx = tile_anchor_right_ ? (rc.right - w_px) : rc.left;
        int ny = rc.top;
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi)) {
            nx = std::clamp<int>(nx, mi.rcWork.left, std::max<int>(mi.rcWork.left, mi.rcWork.right - w_px));
            ny = std::clamp<int>(ny, mi.rcWork.top, std::max<int>(mi.rcWork.top, mi.rcWork.bottom - h_px));
        }
        SetWindowPos(hwnd_, nullptr, nx, ny, w_px, h_px, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    rebuild_layout();
    if (!hidden_to_tray_) {
        on_render();
    }
}

void VisualizerWindow::set_always_on_top(bool enabled) {
    always_on_top_ = enabled;
    SetWindowPos(hwnd_, always_on_top_ ? HWND_TOPMOST : HWND_NOTOPMOST,
                 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void VisualizerWindow::toggle_visibility() {
    if (hidden_to_tray_ || !IsWindowVisible(hwnd_)) {
        hidden_to_tray_ = false;
        window_alpha_ = 0.0f;
        applied_alpha_byte_ = 0;
        on_render();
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

void VisualizerWindow::handle_control_click(ControlId id, float) {
    switch (id) {
        case ControlId::PinTop:
            set_always_on_top(!always_on_top_);
            break;
        case ControlId::ToggleDock:
            switch_layout_mode(layout_mode_ == LayoutMode::StudioCard
                                   ? LayoutMode::MiniTile
                                   : LayoutMode::StudioCard);
            break;
        case ControlId::ToggleSettings:
            device_menu_open_ = false;
            settings_open_ = !settings_open_;
            if (settings_open_) popover_alpha_ = 0.0f;
            rebuild_layout();
            break;
        case ControlId::DeviceSwitch:
            settings_open_ = false;
            cached_devices_ = capture_.output_devices();
            device_menu_open_ = !device_menu_open_;
            if (device_menu_open_) popover_alpha_ = 0.0f;
            rebuild_layout();
            break;
        case ControlId::Minimize:
            toggle_visibility();
            break;
        case ControlId::Close:
            if (close_to_tray_) {
                toggle_visibility();
            } else {
                DestroyWindow(hwnd_);
            }
            break;
        case ControlId::PrevTrack:
            smtc_.send_command(SmtcClient::CommandType::PreviousTrack);
            break;
        case ControlId::PlayPause:
            smtc_.send_command(SmtcClient::CommandType::TogglePlayPause);
            break;
        case ControlId::NextTrack:
            smtc_.send_command(SmtcClient::CommandType::NextTrack);
            break;
        case ControlId::ModeSpectrum: mode_ = VisualizerMode::SpectrumBars; break;
        case ControlId::ModeWave:     mode_ = VisualizerMode::Waveform; break;
        case ControlId::ModeOrb:      mode_ = VisualizerMode::RadialOrb; break;
        case ControlId::ModeMirror:   mode_ = VisualizerMode::MirrorSpectrum; break;
        case ControlId::MuteToggle:
            capture_.toggle_mute();
            break;
        case ControlId::Theme0: theme_index_ = 0; break;
        case ControlId::Theme1: theme_index_ = 1; break;
        case ControlId::Theme2: theme_index_ = 2; break;
        case ControlId::Theme3: theme_index_ = 3; break;
        case ControlId::Theme4: theme_index_ = 4; break;
        case ControlId::ToggleCloseToTray:
            close_to_tray_ = !close_to_tray_;
            break;
        case ControlId::ToggleVoiceFilter:
            capture_.set_voice_filter_enabled(!capture_.voice_filter_enabled());
            break;
        default: {
            const int raw = static_cast<int>(id);
            const int base = static_cast<int>(ControlId::DeviceItem0);
            if (raw >= base) {
                const std::size_t idx = static_cast<std::size_t>(raw - base);
                if (idx < cached_devices_.size()) {
                    capture_.select_device(cached_devices_[idx].id);
                }
                device_menu_open_ = false;
                rebuild_layout();
            }
            break;
        }
    }
}

void VisualizerWindow::show_tray_menu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, kMenuShowHide,
                hidden_to_tray_ ? L"Показать PulseWave" : L"Свернуть в трей");
    AppendMenuW(menu, MF_STRING | (always_on_top_ ? MF_CHECKED : 0),
                kMenuAlwaysOnTop, L"Поверх всех окон [P]");
    AppendMenuW(menu, MF_STRING | (layout_mode_ == LayoutMode::MiniTile ? MF_CHECKED : 0),
                kMenuDock, L"Мини-плитка (квадрат) [C]");
    AppendMenuW(menu, MF_STRING | (capture_.voice_filter_enabled() ? MF_CHECKED : 0),
                kMenuVoiceFilter, L"Только музыка (без Discord)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuNextMode, L"Сменить режим [1-4]");
    AppendMenuW(menu, MF_STRING, kMenuNextTheme, L"Сменить тему [T]");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuExit, L"Выход");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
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

    // 1. Smooth window fade-in & popover reveal
    if (!hidden_to_tray_ && window_alpha_ < 1.0f) {
        window_alpha_ = pulse::core::step_smooth_value(window_alpha_, 1.0f, dt, 8.5f);
        apply_window_opacity();
    }
    if ((settings_open_ || device_menu_open_) && popover_alpha_ < 1.0f) {
        popover_alpha_ = pulse::core::step_smooth_value(popover_alpha_, 1.0f, dt, 16.0f);
    }

    // 2. MiniTile hover-expand animation with 280ms leave grace + monitor-edge awareness
    bool resized_this_tick = false;
    if (layout_mode_ == LayoutMode::MiniTile && !hidden_to_tray_ && !resizing_now_ && !dragging_window_) {
        POINT pt{};
        RECT rc{};
        GetCursorPos(&pt);
        GetWindowRect(hwnd_, &rc);

        const HWND under = WindowFromPoint(pt);
        const bool cursor_on_me = (under == hwnd_ || GetAncestor(under, GA_ROOT) == hwnd_);

        if (cursor_on_me || dragging_seek_ || dragging_volume_) {
            if (!tile_hover_want_ && tile_expand_t_ <= 0.01f) {
                update_tile_anchor_from_screen();
            }
            tile_hover_want_ = true;
            tile_leave_timer_ = 0.0f;
        } else {
            tile_leave_timer_ += dt;
            if (tile_leave_timer_ >= 0.28f) {
                tile_hover_want_ = false;
            }
        }

        const float target_t = tile_hover_want_ ? 1.0f : 0.0f;
        const float next_t = pulse::core::step_smooth_value(
            tile_expand_t_, target_t, dt, tile_hover_want_ ? 14.0f : 11.0f);

        if (std::fabs(next_t - tile_expand_t_) > 1e-4f) {
            tile_expand_t_ = next_t;
            const float eased = pulse::core::ease_out_cubic(tile_expand_t_);
            const float cur_w_dip = pulse::core::kMiniTileCollapsedWidth +
                (pulse::core::kMiniTileExpandedWidth - pulse::core::kMiniTileCollapsedWidth) * eased;
            const int cur_w_px = dip_to_px(cur_w_dip);
            const int cur_h_px = dip_to_px(pulse::core::kMiniTileHeight);
            const int new_x = tile_anchor_right_ ? (tile_anchor_x_px_ - cur_w_px) : tile_anchor_x_px_;
            SetWindowPos(hwnd_, nullptr, new_x, rc.top, cur_w_px, cur_h_px,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            resized_this_tick = true;
        }
    }

    capture_.update_media_hint(smtc_.filter_hint());
    analyzer_.set_sample_rate(static_cast<float>(capture_.sample_rate()));
    while (true) {
        const std::size_t got = capture_.drain_samples(audio_drain_buf_);
        if (got == 0) break;
        analyzer_.push_samples(std::span<const float>(audio_drain_buf_.data(), got));
    }
    analyzer_.update(dt);

    for (std::size_t i = 0; i < ambient_bands_.size(); ++i) {
        const float phase = static_cast<float>(i) * 0.22f - elapsed_time_ * 1.8f;
        ambient_bands_[i] = std::max(0.025f, 0.045f + 0.03f * std::sin(phase));
    }

    if (!hidden_to_tray_ && !resized_this_tick) {
        on_render();
    }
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
    if (themes.empty()) return;

    pulse::core::VisualizerTheme target = themes[theme_index_ % themes.size()];
    if (target.adaptive_from_cover && snap.has_dominant_accent) {
        target = pulse::core::build_adaptive_theme(snap.dominant_accent);
    }

    const float t = std::clamp(dt * 8.0f, 0.0f, 1.0f);
    active_theme_.name = target.name;
    active_theme_.adaptive_from_cover = target.adaptive_from_cover;
    active_theme_.background = pulse::core::lerp_color(active_theme_.background, target.background, t);
    active_theme_.surface = pulse::core::lerp_color(active_theme_.surface, target.surface, t);
    active_theme_.canvas = pulse::core::lerp_color(active_theme_.canvas, target.canvas, t);
    active_theme_.control = pulse::core::lerp_color(active_theme_.control, target.control, t);
    active_theme_.border = pulse::core::lerp_color(active_theme_.border, target.border, t);
    active_theme_.primary = pulse::core::lerp_color(active_theme_.primary, target.primary, t);
    active_theme_.secondary = pulse::core::lerp_color(active_theme_.secondary, target.secondary, t);
    active_theme_.accent = pulse::core::lerp_color(active_theme_.accent, target.accent, t);
    active_theme_.text_primary = pulse::core::lerp_color(active_theme_.text_primary, target.text_primary, t);
    active_theme_.text_secondary = pulse::core::lerp_color(active_theme_.text_secondary, target.text_secondary, t);
    active_theme_.text_muted = pulse::core::lerp_color(active_theme_.text_muted, target.text_muted, t);
}

std::int64_t VisualizerWindow::effective_position_seconds(const MediaSnapshot& snap) const noexcept {
    if (snap.duration_seconds <= 0) {
        return 0;
    }
    if (dragging_seek_) {
        return static_cast<std::int64_t>(
            std::llround(static_cast<double>(snap.duration_seconds) * seek_preview_ratio_));
    }
    const std::uint64_t now_ms = GetTickCount64();
    if (optimistic_seek_sec_ >= 0 && (now_ms - optimistic_seek_ms_) < 1200) {
        return std::clamp(optimistic_seek_sec_, std::int64_t{0}, snap.duration_seconds);
    }
    std::int64_t pos = snap.position_seconds;
    if (snap.is_playing && snap.timeline_captured_ms > 0) {
        const std::int64_t extra = static_cast<std::int64_t>((now_ms - snap.timeline_captured_ms) / 1000);
        pos = std::clamp(pos + extra, std::int64_t{0}, snap.duration_seconds);
    }
    return pos;
}

D2D1_COLOR_F VisualizerWindow::to_d2d(pulse::core::ColorRgb c, float alpha) const noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, alpha);
}

D2D1_RECT_F VisualizerWindow::to_rect(const UiRect& r) const noexcept {
    return D2D1::RectF(r.x, r.y, r.right(), r.bottom());
}

float VisualizerWindow::px_to_dip(int px) const noexcept {
    return static_cast<float>(px) * 96.0f / static_cast<float>(dpi_);
}

int VisualizerWindow::dip_to_px(float dip) const noexcept {
    return static_cast<int>(std::lround(dip * static_cast<float>(dpi_) / 96.0f));
}

void VisualizerWindow::on_render() {
    if (!hwnd_) return;
    RECT win_rc{};
    GetWindowRect(hwnd_, &win_rc);
    const int w_px = std::max<int>(1, win_rc.right - win_rc.left);
    const int h_px = std::max<int>(1, win_rc.bottom - win_rc.top);

    if (FAILED(ensure_device_resources()) || !render_target_ || !brush_ ||
        !ensure_layer_surface(w_px, h_px)) {
        return;
    }

    RECT bind_rc{0, 0, w_px, h_px};
    if (FAILED(render_target_->BindDC(layer_dc_, &bind_rc))) {
        return;
    }

    const MediaSnapshot snap = smtc_.snapshot();
    update_cover_bitmap(snap);
    update_smooth_theme(last_dt_, snap);

    render_target_->BeginDraw();
    draw_shell(layout_.width, layout_.height);

    if (layout_mode_ == LayoutMode::MiniTile) {
        draw_mini_tile(snap);
    } else {
        draw_top_chrome(snap);
        draw_player_row(snap);
        draw_visualizer_canvas();
        draw_footer_controls();
        if (settings_open_) {
            draw_settings_popover();
        } else if (device_menu_open_) {
            draw_device_popover();
        }
    }

    const HRESULT hr = render_target_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discard_device_resources();
        return;
    }

    const float eased = pulse::core::ease_out_cubic(window_alpha_);
    const BYTE alpha_byte = static_cast<BYTE>(std::clamp(std::lround(eased * 248.0f), 0L, 255L));
    applied_alpha_byte_ = alpha_byte;
    BLENDFUNCTION bf{AC_SRC_OVER, 0, alpha_byte, AC_SRC_ALPHA};
    POINT pt_dst{win_rc.left, win_rc.top};
    SIZE sz{w_px, h_px};
    POINT pt_src{0, 0};
    HDC screen_dc = GetDC(nullptr);
    UpdateLayeredWindow(hwnd_, screen_dc, &pt_dst, &sz, layer_dc_, &pt_src, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, screen_dc);
}

void VisualizerWindow::draw_shell(float w, float h) {
    render_target_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    const D2D1_ROUNDED_RECT shell_rr = D2D1::RoundedRect(
        D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), 14.0f, 14.0f);
    brush_->SetColor(to_d2d(active_theme_.background, 1.0f));
    render_target_->FillRoundedRectangle(shell_rr, brush_.Get());
    brush_->SetColor(to_d2d(active_theme_.border, 1.0f));
    render_target_->DrawRoundedRectangle(shell_rr, brush_.Get(), 1.0f);
}

void VisualizerWindow::draw_top_chrome(const MediaSnapshot& snap) {
    const auto formatted = pulse::core::format_track_display(
        snap.title, snap.artist, snap.album, snap.app_id);

    const D2D1_RECT_F src_rc = to_rect(layout_.source_badge);
    brush_->SetColor(to_d2d(formatted.is_yandex_source ? active_theme_.primary : active_theme_.surface,
                            formatted.is_yandex_source ? 0.14f : 1.0f));
    render_target_->FillRoundedRectangle(D2D1::RoundedRect(src_rc, 7.0f, 7.0f), brush_.Get());
    if (!formatted.is_yandex_source) {
        brush_->SetColor(to_d2d(active_theme_.border, 1.0f));
        render_target_->DrawRoundedRectangle(D2D1::RoundedRect(src_rc, 7.0f, 7.0f), brush_.Get(), 1.0f);
    }

    brush_->SetColor(to_d2d(formatted.is_yandex_source ? active_theme_.primary
                                                       : (analyzer_.is_active() ? active_theme_.primary : active_theme_.text_muted),
                            0.95f));
    render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(src_rc.left + 11.0f, 0.5f * (src_rc.top + src_rc.bottom)), 3.0f, 3.0f),
                                brush_.Get());

    const wchar_t* src_lbl = formatted.is_yandex_source
        ? L"Яндекс Музыка"
        : (snap.has_session
               ? L"Медиасессия"
               : (capture_.is_voice_suppressed()
                      ? L"Голос скрыт"
                      : (capture_.is_process_isolated() ? L"Изоляция звука" : L"WASAPI Live")));
    if (font_caption_) {
        brush_->SetColor(to_d2d(formatted.is_yandex_source ? active_theme_.primary : active_theme_.text_secondary, 1.0f));
        render_target_->DrawTextW(
            src_lbl, static_cast<UINT32>(wcslen(src_lbl)),
            font_caption_.Get(),
            D2D1::RectF(src_rc.left + 19.0f, src_rc.top, src_rc.right - 6.0f, src_rc.bottom),
            brush_.Get());
    }

    const D2D1_RECT_F dev_rc = to_rect(layout_.device_pill);
    const bool dev_hot = (hovered_id_ == ControlId::DeviceSwitch || device_menu_open_);
    brush_->SetColor(to_d2d(dev_hot ? active_theme_.control : active_theme_.surface, 1.0f));
    render_target_->FillRoundedRectangle(D2D1::RoundedRect(dev_rc, 7.0f, 7.0f), brush_.Get());
    brush_->SetColor(to_d2d(active_theme_.border, 1.0f));
    render_target_->DrawRoundedRectangle(D2D1::RoundedRect(dev_rc, 7.0f, 7.0f), brush_.Get(), 1.0f);
    draw_control_icon(ControlId::DeviceSwitch, layout_.device_pill, dev_hot, snap.is_playing);

    const std::wstring dev = capture_.device_name();
    if (font_caption_ && !dev.empty()) {
        brush_->SetColor(to_d2d(active_theme_.text_secondary, 1.0f));
        render_target_->DrawTextW(
            dev.c_str(), static_cast<UINT32>(dev.size()),
            font_caption_.Get(),
            D2D1::RectF(dev_rc.left + 25.0f, dev_rc.top, dev_rc.right - 20.0f, dev_rc.bottom),
            brush_.Get());
    }

    for (const auto& box : layout_.hit_boxes) {
        if (box.id == ControlId::PinTop || box.id == ControlId::ToggleDock ||
            box.id == ControlId::ToggleSettings || box.id == ControlId::Minimize ||
            box.id == ControlId::Close) {
            if (!layout_.settings_popover.empty() && layout_.settings_popover.contains(box.rect.x + 1.0f, box.rect.y + 1.0f)) {
                continue;
            }
            const bool hov = (hovered_id_ == box.id);
            const bool active_state =
                (box.id == ControlId::PinTop && always_on_top_) ||
                (box.id == ControlId::ToggleSettings && settings_open_);
            if (hov || active_state) {
                brush_->SetColor(to_d2d(active_theme_.control, 1.0f));
                render_target_->FillRoundedRectangle(D2D1::RoundedRect(to_rect(box.rect), 7.0f, 7.0f), brush_.Get());
            }
            draw_control_icon(box.id, box.rect, hov || active_state, snap.is_playing);
        }
    }
}

void VisualizerWindow::draw_player_row(const MediaSnapshot& snap) {
    const D2D1_RECT_F art_rc = to_rect(layout_.album_art);
    const D2D1_ROUNDED_RECT art_rr = D2D1::RoundedRect(art_rc, 10.0f, 10.0f);

    brush_->SetColor(to_d2d(active_theme_.surface, 1.0f));
    render_target_->FillRoundedRectangle(art_rr, brush_.Get());

    if (cover_bitmap_) {
        ComPtr<ID2D1RoundedRectangleGeometry> clip_geo;
        if (SUCCEEDED(d2d_factory_->CreateRoundedRectangleGeometry(art_rr, &clip_geo))) {
            ComPtr<ID2D1Layer> layer;
            if (SUCCEEDED(render_target_->CreateLayer(&layer))) {
                render_target_->PushLayer(D2D1::LayerParameters(art_rc, clip_geo.Get()), layer.Get());
                render_target_->DrawBitmap(cover_bitmap_.Get(), art_rc);
                render_target_->PopLayer();
            } else {
                render_target_->DrawBitmap(cover_bitmap_.Get(), art_rc);
            }
        }
    } else {
        const float cx = 0.5f * (art_rc.left + art_rc.right);
        const float cy = 0.5f * (art_rc.top + art_rc.bottom);
        brush_->SetColor(to_d2d(active_theme_.canvas, 0.9f));
        render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 19.0f, 19.0f), brush_.Get());
        brush_->SetColor(to_d2d(active_theme_.primary, 0.90f));
        render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 6.0f, 6.0f), brush_.Get());
    }

    brush_->SetColor(to_d2d(active_theme_.border, 1.0f));
    render_target_->DrawRoundedRectangle(art_rr, brush_.Get(), 1.0f);

    const auto formatted = pulse::core::format_track_display(
        snap.title, snap.artist, snap.album, snap.app_id);

    if (font_title_) {
        brush_->SetColor(to_d2d(active_theme_.text_primary, 1.0f));
        render_target_->DrawTextW(
            formatted.primary.c_str(), static_cast<UINT32>(formatted.primary.size()),
            font_title_.Get(), to_rect(layout_.title_rect), brush_.Get());
    }
    if (font_artist_) {
        brush_->SetColor(to_d2d(active_theme_.text_secondary, 1.0f));
        render_target_->DrawTextW(
            formatted.secondary.c_str(), static_cast<UINT32>(formatted.secondary.size()),
            font_artist_.Get(), to_rect(layout_.artist_rect), brush_.Get());
    }

    const std::int64_t dur = std::max<std::int64_t>(0, snap.duration_seconds);
    const std::int64_t pos = effective_position_seconds(snap);
    const float frac = dragging_seek_
        ? seek_preview_ratio_
        : (dur > 0 ? std::clamp(static_cast<float>(pos) / static_cast<float>(dur), 0.0f, 1.0f) : 0.0f);

    if (font_mono_) {
        const std::wstring cur_s = pulse::core::format_duration(pos);
        brush_->SetColor(to_d2d(active_theme_.text_muted, 1.0f));
        render_target_->DrawTextW(cur_s.c_str(), static_cast<UINT32>(cur_s.size()),
                                  font_mono_.Get(), to_rect(layout_.time_cur_rect), brush_.Get());
    }
    if (font_mono_right_) {
        const std::wstring tot_s = dur > 0 ? pulse::core::format_duration(dur) : L"--:--";
        brush_->SetColor(to_d2d(active_theme_.text_muted, 1.0f));
        render_target_->DrawTextW(tot_s.c_str(), static_cast<UINT32>(tot_s.size()),
                                  font_mono_right_.Get(), to_rect(layout_.time_total_rect), brush_.Get());
    }

    const float sy = layout_.seek_bar.y + layout_.seek_bar.h * 0.5f;
    const D2D1_RECT_F track_rc = D2D1::RectF(layout_.seek_bar.x, sy - 2.0f, layout_.seek_bar.right(), sy + 2.0f);
    brush_->SetColor(to_d2d(active_theme_.control, 1.0f));
    render_target_->FillRoundedRectangle(D2D1::RoundedRect(track_rc, 2.0f, 2.0f), brush_.Get());

    const float fill_x = layout_.seek_bar.x + layout_.seek_bar.w * frac;
    if (fill_x > layout_.seek_bar.x + 1.0f) {
        brush_->SetColor(to_d2d(active_theme_.primary, 1.0f));
        render_target_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(layout_.seek_bar.x, sy - 2.0f, fill_x, sy + 2.0f), 2.0f, 2.0f),
            brush_.Get());
    }

    if (dur > 0 && (hovered_id_ == ControlId::SeekBar || dragging_seek_)) {
        const float r = dragging_seek_ ? 5.5f : 4.5f;
        brush_->SetColor(to_d2d(active_theme_.text_primary, 1.0f));
        render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fill_x, sy), r, r), brush_.Get());
    }

    for (const auto& box : layout_.hit_boxes) {
        if (box.id == ControlId::PrevTrack || box.id == ControlId::PlayPause || box.id == ControlId::NextTrack) {
            const bool hov = (hovered_id_ == box.id);
            if (box.id == ControlId::PlayPause) {
                brush_->SetColor(to_d2d(active_theme_.text_primary, hov ? 0.92f : 1.0f));
                const float r = box.rect.w * 0.5f;
                render_target_->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(box.rect.x + r, box.rect.y + r), r, r), brush_.Get());
            } else if (hov) {
                brush_->SetColor(to_d2d(active_theme_.control, 1.0f));
                render_target_->FillRoundedRectangle(D2D1::RoundedRect(to_rect(box.rect), 7.0f, 7.0f), brush_.Get());
            }
            draw_control_icon(box.id, box.rect, hov, snap.is_playing);
        }
    }
}

void VisualizerWindow::draw_visualizer_canvas() {
    const D2D1_RECT_F rc = to_rect(layout_.visualizer_canvas);
    brush_->SetColor(to_d2d(active_theme_.canvas, 1.0f));
    render_target_->FillRoundedRectangle(D2D1::RoundedRect(rc, 10.0f, 10.0f), brush_.Get());
    brush_->SetColor(to_d2d(active_theme_.border, 1.0f));
    render_target_->DrawRoundedRectangle(D2D1::RoundedRect(rc, 10.0f, 10.0f), brush_.Get(), 1.0f);

    const D2D1_RECT_F inner = D2D1::RectF(rc.left + 12.0f, rc.top + 10.0f, rc.right - 12.0f, rc.bottom - 10.0f);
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
    const float bar_w = std::max(2.5f, slot_w * 0.62f);
    const float gap = (slot_w - bar_w) * 0.5f;

    for (std::size_t i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(std::max<std::size_t>(1, n - 1));
        const float val = std::clamp(bands[i], 0.02f, 1.0f);
        const float bh = std::max(3.0f, val * (ah - 6.0f));
        const float bx0 = area.left + static_cast<float>(i) * slot_w + gap;
        const float bx1 = bx0 + bar_w;
        const float by1 = area.bottom;
        const float by0 = by1 - bh;

        const pulse::core::ColorRgb col = pulse::core::lerp_color(active_theme_.primary, active_theme_.secondary, t * 0.85f);
        brush_->SetColor(to_d2d(col, live ? (0.94f - 0.24f * t) : 0.35f));
        render_target_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(bx0, by0, bx1, by1), 2.5f, 2.5f),
            brush_.Get());

        if (live && i < peaks.size()) {
            const float p = std::clamp(peaks[i], val, 1.0f);
            const float py = area.bottom - std::max(4.0f, p * (ah - 6.0f)) - 4.0f;
            brush_->SetColor(to_d2d(active_theme_.text_primary, 0.55f));
            render_target_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(bx0, py, bx1, py + 2.0f), 1.0f, 1.0f),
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

    brush_->SetColor(to_d2d(active_theme_.border, 0.7f));
    render_target_->DrawLine(D2D1::Point2F(area.left, cy), D2D1::Point2F(area.right, cy), brush_.Get(), 1.0f);

    float peak = 0.22f;
    if (live) {
        for (float s : wave) peak = std::max(peak, std::fabs(s));
    }
    const float gain = 0.90f / peak;

    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(d2d_factory_->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) {
        return;
    }

    auto sample_y = [&](std::size_t idx) -> float {
        if (live) {
            return cy - std::clamp(wave[idx] * gain, -1.0f, 1.0f) * amp;
        }
        const float t = static_cast<float>(idx) / static_cast<float>(wave.size() - 1);
        return cy - std::sin(t * 14.0f - elapsed_time_ * 2.1f) * 0.12f * std::sin(t * 3.14159f) * amp;
    };

    sink->BeginFigure(D2D1::Point2F(area.left, sample_y(0)), D2D1_FIGURE_BEGIN_HOLLOW);
    for (std::size_t i = 1; i < wave.size(); ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(wave.size() - 1);
        sink->AddLine(D2D1::Point2F(area.left + t * aw, sample_y(i)));
    }
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();

    brush_->SetColor(to_d2d(active_theme_.primary, live ? 0.95f : 0.45f));
    render_target_->DrawGeometry(path.Get(), brush_.Get(), 2.0f);
}

void VisualizerWindow::draw_radial_orb(const D2D1_RECT_F& area) {
    const bool live = analyzer_.is_active();
    const auto bands = live ? analyzer_.bands() : std::span<const float>(ambient_bands_);
    if (bands.empty()) return;

    const float cx = 0.5f * (area.left + area.right);
    const float cy = 0.5f * (area.top + area.bottom);
    const float max_r = std::min(area.right - area.left, area.bottom - area.top) * 0.47f;
    const float base_r = max_r * (0.44f + 0.06f * analyzer_.beat_pulse());

    brush_->SetColor(to_d2d(active_theme_.border, 1.0f));
    render_target_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), base_r, base_r), brush_.Get(), 1.2f);

    const std::size_t n = bands.size();
    const float rot = elapsed_time_ * 0.18f;
    for (std::size_t i = 0; i < n; ++i) {
        const float frac = static_cast<float>(i) / static_cast<float>(n);
        const float angle = rot + frac * kTwoPi;
        const float val = std::clamp(bands[i], 0.02f, 1.0f);
        const float r0 = base_r + 3.0f;
        const float r1 = r0 + val * (max_r - base_r);
        const float ca = std::cos(angle);
        const float sa = std::sin(angle);
        const pulse::core::ColorRgb col = pulse::core::lerp_color(active_theme_.primary, active_theme_.secondary, frac * 0.8f);
        brush_->SetColor(to_d2d(col, live ? 0.92f : 0.40f));
        render_target_->DrawLine(
            D2D1::Point2F(cx + ca * r0, cy + sa * r0),
            D2D1::Point2F(cx + ca * r1, cy + sa * r1),
            brush_.Get(), 2.6f);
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
    const float bar_w = std::max(2.5f, slot_w * 0.60f);
    const float gap = (slot_w - bar_w) * 0.5f;

    brush_->SetColor(to_d2d(active_theme_.border, 0.7f));
    render_target_->DrawLine(D2D1::Point2F(area.left, cy), D2D1::Point2F(area.right, cy), brush_.Get(), 1.0f);

    for (std::size_t i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(std::max<std::size_t>(1, n - 1));
        const float val = std::clamp(bands[i], 0.03f, 1.0f);
        const float half_h = std::max(2.0f, val * ah * 0.46f);
        const float bx0 = area.left + static_cast<float>(i) * slot_w + gap;
        const float bx1 = bx0 + bar_w;
        const pulse::core::ColorRgb col = pulse::core::lerp_color(active_theme_.primary, active_theme_.secondary, t * 0.85f);
        brush_->SetColor(to_d2d(col, live ? 0.90f : 0.36f));
        render_target_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(bx0, cy - half_h, bx1, cy + half_h), 2.5f, 2.5f),
            brush_.Get());
    }
}

void VisualizerWindow::draw_footer_controls() {
    const D2D1_RECT_F seg_rc = to_rect(layout_.mode_group_rect);
    brush_->SetColor(to_d2d(active_theme_.canvas, 1.0f));
    render_target_->FillRoundedRectangle(D2D1::RoundedRect(seg_rc, 8.0f, 8.0f), brush_.Get());
    brush_->SetColor(to_d2d(active_theme_.border, 1.0f));
    render_target_->DrawRoundedRectangle(D2D1::RoundedRect(seg_rc, 8.0f, 8.0f), brush_.Get(), 1.0f);

    const std::array<std::pair<ControlId, VisualizerMode>, 4> tabs{{
        {ControlId::ModeSpectrum, VisualizerMode::SpectrumBars},
        {ControlId::ModeWave, VisualizerMode::Waveform},
        {ControlId::ModeOrb, VisualizerMode::RadialOrb},
        {ControlId::ModeMirror, VisualizerMode::MirrorSpectrum},
    }};

    for (const auto& box : layout_.hit_boxes) {
        if (!is_mode_control(box.id)) continue;
        VisualizerMode tab_mode = VisualizerMode::SpectrumBars;
        for (const auto& [cid, vm] : tabs) {
            if (cid == box.id) tab_mode = vm;
        }
        const bool active = (tab_mode == mode_);
        const bool hov = (hovered_id_ == box.id);
        if (active || hov) {
            brush_->SetColor(to_d2d(active_theme_.control, active ? 1.0f : 0.55f));
            render_target_->FillRoundedRectangle(D2D1::RoundedRect(to_rect(box.rect), 6.0f, 6.0f), brush_.Get());
        }
        if (font_caption_center_) {
            const wchar_t* lbl = mode_label(tab_mode);
            brush_->SetColor(to_d2d(active ? active_theme_.text_primary : active_theme_.text_secondary, 1.0f));
            render_target_->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)),
                                      font_caption_center_.Get(), to_rect(box.rect), brush_.Get());
        }
    }

    for (const auto& box : layout_.hit_boxes) {
        if (box.id == ControlId::MuteToggle) {
            const bool hov = (hovered_id_ == ControlId::MuteToggle);
            if (hov) {
                brush_->SetColor(to_d2d(active_theme_.control, 1.0f));
                render_target_->FillRoundedRectangle(D2D1::RoundedRect(to_rect(box.rect), 6.0f, 6.0f), brush_.Get());
            }
            draw_control_icon(ControlId::MuteToggle, box.rect, hov, false);
            break;
        }
    }

    const float vol = capture_.is_muted() ? 0.0f : capture_.master_volume();
    const float vy = layout_.volume_bar.y + layout_.volume_bar.h * 0.5f;
    brush_->SetColor(to_d2d(active_theme_.control, 1.0f));
    render_target_->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(layout_.volume_bar.x, vy - 2.0f, layout_.volume_bar.right(), vy + 2.0f), 2.0f, 2.0f),
        brush_.Get());

    const float fill_x = layout_.volume_bar.x + layout_.volume_bar.w * vol;
    if (fill_x > layout_.volume_bar.x + 1.0f) {
        brush_->SetColor(to_d2d(active_theme_.text_primary, 1.0f));
        render_target_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(layout_.volume_bar.x, vy - 2.0f, fill_x, vy + 2.0f), 2.0f, 2.0f),
            brush_.Get());
    }
    const float knob_r = (hovered_id_ == ControlId::VolumeBar || dragging_volume_) ? 5.0f : 4.0f;
    brush_->SetColor(to_d2d(active_theme_.text_primary, 1.0f));
    render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fill_x, vy), knob_r, knob_r), brush_.Get());

    if (font_mono_right_) {
        const int pct = static_cast<int>(std::lround(vol * 100.0f));
        const std::wstring pct_s = std::to_wstring(pct) + L"%";
        brush_->SetColor(to_d2d(active_theme_.text_muted, 1.0f));
        render_target_->DrawTextW(pct_s.c_str(), static_cast<UINT32>(pct_s.size()),
                                  font_mono_right_.Get(), to_rect(layout_.volume_pct_rect), brush_.Get());
    }
}

void VisualizerWindow::draw_mini_tile(const MediaSnapshot& snap) {
    const D2D1_RECT_F art_rc = to_rect(layout_.album_art);
    const D2D1_ROUNDED_RECT art_rr = D2D1::RoundedRect(art_rc, 10.0f, 10.0f);

    brush_->SetColor(to_d2d(active_theme_.surface, 1.0f));
    render_target_->FillRoundedRectangle(art_rr, brush_.Get());

    if (cover_bitmap_) {
        ComPtr<ID2D1RoundedRectangleGeometry> clip_geo;
        if (SUCCEEDED(d2d_factory_->CreateRoundedRectangleGeometry(art_rr, &clip_geo))) {
            ComPtr<ID2D1Layer> layer;
            if (SUCCEEDED(render_target_->CreateLayer(&layer))) {
                render_target_->PushLayer(D2D1::LayerParameters(art_rc, clip_geo.Get()), layer.Get());
                render_target_->DrawBitmap(cover_bitmap_.Get(), art_rc);
                render_target_->PopLayer();
            } else {
                render_target_->DrawBitmap(cover_bitmap_.Get(), art_rc);
            }
        }
    } else {
        // Crisp square tile music emblem + vinyl rings
        const float cx = 0.5f * (art_rc.left + art_rc.right);
        const float cy = 0.5f * (art_rc.top + art_rc.bottom);
        brush_->SetColor(to_d2d(active_theme_.canvas, 0.92f));
        render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 19.0f, 19.0f), brush_.Get());
        brush_->SetColor(to_d2d(active_theme_.border, 0.85f));
        render_target_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 14.0f, 14.0f), brush_.Get(), 1.0f);
        brush_->SetColor(to_d2d(active_theme_.primary, 0.95f));
        render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 6.0f, 6.0f), brush_.Get());
    }

    brush_->SetColor(to_d2d(active_theme_.border, 1.0f));
    render_target_->DrawRoundedRectangle(art_rr, brush_.Get(), 1.0f);

    // Subtle live 3-bar indicator in bottom-right corner of cover when sound is active
    const bool live = analyzer_.is_active();
    const auto bands = live ? analyzer_.bands() : std::span<const float>(ambient_bands_);
    if (!bands.empty() && live) {
        const D2D1_RECT_F pill{art_rc.right - 23.0f, art_rc.bottom - 18.0f, art_rc.right - 4.0f, art_rc.bottom - 4.0f};
        brush_->SetColor(to_d2d(active_theme_.background, 0.84f));
        render_target_->FillRoundedRectangle(D2D1::RoundedRect(pill, 4.0f, 4.0f), brush_.Get());
        for (int i = 0; i < 3; ++i) {
            const float val = std::clamp(bands[static_cast<std::size_t>(i * 6 + 2)], 0.25f, 1.0f);
            const float bh = 3.0f + val * 7.0f;
            const float bx = pill.left + 3.5f + i * 4.5f;
            brush_->SetColor(to_d2d(active_theme_.primary, 1.0f));
            render_target_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(bx, pill.bottom - 3.0f - bh, bx + 2.5f, pill.bottom - 3.0f), 1.0f, 1.0f),
                brush_.Get());
        }
    }

    const auto formatted = pulse::core::format_track_display(
        snap.title, snap.artist, snap.album, snap.app_id);

    // Collapsed bottom song title (always crisp below cover when collapsed, or cleanly crossfaded when expanded)
    const float tile_title_alpha = 1.0f - layout_.drawer_alpha;
    if (tile_title_alpha > 0.02f && font_caption_center_) {
        const D2D1_RECT_F collapsed_title_rc{
            layout_.tile_card.x + 6.0f,
            art_rc.bottom + 2.0f,
            layout_.tile_card.right() - 6.0f,
            layout_.tile_card.bottom() - 4.0f,
        };
        brush_->SetColor(to_d2d(active_theme_.text_primary, tile_title_alpha));
        render_target_->DrawTextW(
            formatted.primary.c_str(), static_cast<UINT32>(formatted.primary.size()),
            font_caption_center_.Get(), collapsed_title_rc, brush_.Get());
    }

    // Expanded drawer UI
    const float da = layout_.drawer_alpha;
    if (da <= 0.02f) {
        return;
    }

    // Subtle hairline separator between square tile and drawer
    const float div_x = layout_.anchor_right ? layout_.tile_card.x : layout_.tile_card.right();
    brush_->SetColor(to_d2d(active_theme_.border, 0.7f * da));
    render_target_->DrawLine(D2D1::Point2F(div_x, 12.0f), D2D1::Point2F(div_x, layout_.height - 12.0f), brush_.Get(), 1.0f);

    if (font_title_) {
        brush_->SetColor(to_d2d(active_theme_.text_primary, da));
        render_target_->DrawTextW(formatted.primary.c_str(), static_cast<UINT32>(formatted.primary.size()),
                                  font_title_.Get(), to_rect(layout_.title_rect), brush_.Get());
    }
    if (font_artist_) {
        brush_->SetColor(to_d2d(active_theme_.text_secondary, da));
        render_target_->DrawTextW(formatted.secondary.c_str(), static_cast<UINT32>(formatted.secondary.size()),
                                  font_artist_.Get(), to_rect(layout_.artist_rect), brush_.Get());
    }

    // Interactive Seekbar
    const std::int64_t dur = std::max<std::int64_t>(0, snap.duration_seconds);
    const std::int64_t pos = effective_position_seconds(snap);
    const float frac = dragging_seek_
        ? seek_preview_ratio_
        : (dur > 0 ? std::clamp(static_cast<float>(pos) / static_cast<float>(dur), 0.0f, 1.0f) : 0.0f);

    if (font_mono_) {
        const std::wstring cur_s = pulse::core::format_duration(pos);
        brush_->SetColor(to_d2d(active_theme_.text_muted, da));
        render_target_->DrawTextW(cur_s.c_str(), static_cast<UINT32>(cur_s.size()),
                                  font_mono_.Get(), to_rect(layout_.time_cur_rect), brush_.Get());
    }
    if (font_mono_right_) {
        const std::wstring tot_s = dur > 0 ? pulse::core::format_duration(dur) : L"--:--";
        brush_->SetColor(to_d2d(active_theme_.text_muted, da));
        render_target_->DrawTextW(tot_s.c_str(), static_cast<UINT32>(tot_s.size()),
                                  font_mono_right_.Get(), to_rect(layout_.time_total_rect), brush_.Get());
    }

    const float sy = layout_.seek_bar.y + layout_.seek_bar.h * 0.5f;
    brush_->SetColor(to_d2d(active_theme_.control, da));
    render_target_->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(layout_.seek_bar.x, sy - 2.0f, layout_.seek_bar.right(), sy + 2.0f), 2.0f, 2.0f),
        brush_.Get());
    const float seek_x = layout_.seek_bar.x + layout_.seek_bar.w * frac;
    if (seek_x > layout_.seek_bar.x + 1.0f) {
        brush_->SetColor(to_d2d(active_theme_.primary, da));
        render_target_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(layout_.seek_bar.x, sy - 2.0f, seek_x, sy + 2.0f), 2.0f, 2.0f),
            brush_.Get());
    }
    if (dur > 0 && (hovered_id_ == ControlId::SeekBar || dragging_seek_)) {
        brush_->SetColor(to_d2d(active_theme_.text_primary, da));
        render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(seek_x, sy), 4.5f, 4.5f), brush_.Get());
    }

    // Inline micro spectrum
    if (!layout_.micro_spectrum.empty() && !bands.empty()) {
        constexpr std::size_t kMicro = 7;
        const float slot = layout_.micro_spectrum.w / static_cast<float>(kMicro);
        for (std::size_t i = 0; i < kMicro; ++i) {
            const float val = std::clamp(bands[(i * bands.size()) / kMicro], 0.08f, 1.0f);
            const float bh = std::max(3.0f, val * layout_.micro_spectrum.h);
            const float bx = layout_.micro_spectrum.x + static_cast<float>(i) * slot + 1.5f;
            brush_->SetColor(to_d2d(active_theme_.primary, (live ? 0.85f : 0.35f) * da));
            render_target_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(bx, layout_.micro_spectrum.bottom() - bh, bx + slot - 3.0f, layout_.micro_spectrum.bottom()), 1.5f, 1.5f),
                brush_.Get());
        }
    }

    // Volume slider + pct
    const float vol = capture_.is_muted() ? 0.0f : capture_.master_volume();
    const float vy = layout_.volume_bar.y + layout_.volume_bar.h * 0.5f;
    brush_->SetColor(to_d2d(active_theme_.control, da));
    render_target_->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(layout_.volume_bar.x, vy - 2.0f, layout_.volume_bar.right(), vy + 2.0f), 2.0f, 2.0f),
        brush_.Get());
    const float vol_x = layout_.volume_bar.x + layout_.volume_bar.w * vol;
    if (vol_x > layout_.volume_bar.x + 1.0f) {
        brush_->SetColor(to_d2d(active_theme_.text_primary, da));
        render_target_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(layout_.volume_bar.x, vy - 2.0f, vol_x, vy + 2.0f), 2.0f, 2.0f),
            brush_.Get());
    }
    brush_->SetColor(to_d2d(active_theme_.text_primary, da));
    render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(vol_x, vy), (hovered_id_ == ControlId::VolumeBar || dragging_volume_) ? 4.8f : 3.8f, (hovered_id_ == ControlId::VolumeBar || dragging_volume_) ? 4.8f : 3.8f), brush_.Get());

    if (font_mono_right_) {
        const int pct = static_cast<int>(std::lround(vol * 100.0f));
        const std::wstring pct_s = std::to_wstring(pct) + L"%";
        brush_->SetColor(to_d2d(active_theme_.text_muted, da));
        render_target_->DrawTextW(pct_s.c_str(), static_cast<UINT32>(pct_s.size()),
                                  font_mono_right_.Get(), to_rect(layout_.volume_pct_rect), brush_.Get());
    }

    // Buttons (Top actions, Transport, Mute)
    for (const auto& box : layout_.hit_boxes) {
        if (box.id == ControlId::SeekBar || box.id == ControlId::VolumeBar) continue;
        const bool hov = (hovered_id_ == box.id);
        const bool active_pin = (box.id == ControlId::PinTop && always_on_top_);
        if (box.id == ControlId::PlayPause) {
            brush_->SetColor(to_d2d(active_theme_.text_primary, (hov ? 0.90f : 1.0f) * da));
            const float r = box.rect.w * 0.5f;
            render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(box.rect.x + r, box.rect.y + r), r, r), brush_.Get());
        } else if (hov || active_pin) {
            brush_->SetColor(to_d2d(active_theme_.control, da));
            render_target_->FillRoundedRectangle(D2D1::RoundedRect(to_rect(box.rect), 7.0f, 7.0f), brush_.Get());
        }
        draw_control_icon(box.id, box.rect, hov || active_pin, snap.is_playing, da);
    }
}

void VisualizerWindow::draw_settings_popover() {
    const float pa = std::clamp(popover_alpha_, 0.0f, 1.0f);
    const D2D1_RECT_F pop_rc = to_rect(layout_.settings_popover);
    brush_->SetColor(to_d2d(active_theme_.surface, 0.98f * pa));
    render_target_->FillRoundedRectangle(D2D1::RoundedRect(pop_rc, 10.0f, 10.0f), brush_.Get());
    brush_->SetColor(to_d2d(active_theme_.border, pa));
    render_target_->DrawRoundedRectangle(D2D1::RoundedRect(pop_rc, 10.0f, 10.0f), brush_.Get(), 1.0f);

    if (font_caption_) {
        const wchar_t* h1 = L"ЦВЕТОВАЯ ТЕМА";
        brush_->SetColor(to_d2d(active_theme_.text_muted, pa));
        render_target_->DrawTextW(h1, static_cast<UINT32>(wcslen(h1)), font_caption_.Get(),
                                  D2D1::RectF(pop_rc.left + 14.0f, pop_rc.top + 7.0f, pop_rc.right - 14.0f, pop_rc.top + 23.0f),
                                  brush_.Get());
    }

    const auto themes = pulse::core::builtin_themes();
    for (const auto& box : layout_.hit_boxes) {
        if (!layout_.settings_popover.contains(box.rect.x + 1.0f, box.rect.y + 1.0f)) continue;

        const int raw = static_cast<int>(box.id);
        if (raw >= static_cast<int>(ControlId::Theme0) && raw <= static_cast<int>(ControlId::Theme4)) {
            const std::size_t idx = static_cast<std::size_t>(raw - static_cast<int>(ControlId::Theme0));
            if (idx >= themes.size()) continue;
            const bool active = (idx == theme_index_);
            const bool hov = (hovered_id_ == box.id);
            const D2D1_RECT_F rc = to_rect(box.rect);
            brush_->SetColor(to_d2d(active ? active_theme_.control : (hov ? active_theme_.control : active_theme_.canvas), pa));
            render_target_->FillRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), brush_.Get());
            brush_->SetColor(to_d2d(active ? active_theme_.primary : active_theme_.border, pa));
            render_target_->DrawRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), brush_.Get(), 1.0f);

            const float cy = 0.5f * (rc.top + rc.bottom);
            brush_->SetColor(to_d2d(themes[idx].primary, pa));
            render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rc.left + 10.0f, cy), 3.8f, 3.8f), brush_.Get());

            if (font_caption_) {
                brush_->SetColor(to_d2d(active ? active_theme_.text_primary : active_theme_.text_secondary, pa));
                render_target_->DrawTextW(
                    themes[idx].name.c_str(), static_cast<UINT32>(themes[idx].name.size()),
                    font_caption_.Get(), D2D1::RectF(rc.left + 18.0f, rc.top, rc.right - 4.0f, rc.bottom),
                    brush_.Get());
            }
        } else if (box.id == ControlId::PinTop || box.id == ControlId::ToggleDock ||
                   box.id == ControlId::ToggleCloseToTray || box.id == ControlId::ToggleVoiceFilter) {
            const D2D1_RECT_F rc = to_rect(box.rect);
            if (hovered_id_ == box.id) {
                brush_->SetColor(to_d2d(active_theme_.control, 0.8f * pa));
                render_target_->FillRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), brush_.Get());
            }
            const wchar_t* label = L"";
            bool on = false;
            if (box.id == ControlId::PinTop) {
                label = L"Поверх всех окон [P]";
                on = always_on_top_;
            } else if (box.id == ControlId::ToggleDock) {
                label = L"Мини-плитка (квадрат) [C]";
                on = (layout_mode_ == LayoutMode::MiniTile);
            } else if (box.id == ControlId::ToggleCloseToTray) {
                label = L"Сворачивать в трей при ×";
                on = close_to_tray_;
            } else {
                label = L"Только музыка (без Discord)";
                on = capture_.voice_filter_enabled();
            }

            if (font_caption_) {
                brush_->SetColor(to_d2d(active_theme_.text_primary, pa));
                render_target_->DrawTextW(label, static_cast<UINT32>(wcslen(label)),
                                          font_caption_.Get(),
                                          D2D1::RectF(rc.left + 6.0f, rc.top, rc.right - 40.0f, rc.bottom),
                                          brush_.Get());
            }
            const float cy = 0.5f * (rc.top + rc.bottom);
            const D2D1_RECT_F sw_rc = D2D1::RectF(rc.right - 34.0f, cy - 8.5f, rc.right - 4.0f, cy + 8.5f);
            brush_->SetColor(to_d2d(on ? active_theme_.primary : active_theme_.control, pa));
            render_target_->FillRoundedRectangle(D2D1::RoundedRect(sw_rc, 8.5f, 8.5f), brush_.Get());
            brush_->SetColor(to_d2d(on ? active_theme_.background : active_theme_.text_primary, pa));
            render_target_->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(on ? (sw_rc.right - 8.5f) : (sw_rc.left + 8.5f), cy), 5.5f, 5.5f),
                brush_.Get());
        }
    }

    if (font_caption_) {
        const wchar_t* h2 = L"ОКНО И ЗВУК";
        brush_->SetColor(to_d2d(active_theme_.text_muted, pa));
        render_target_->DrawTextW(h2, static_cast<UINT32>(wcslen(h2)), font_caption_.Get(),
                                  D2D1::RectF(pop_rc.left + 14.0f, pop_rc.top + 76.0f, pop_rc.right - 14.0f, pop_rc.top + 93.0f),
                                  brush_.Get());
    }
}

void VisualizerWindow::draw_device_popover() {
    const float pa = std::clamp(popover_alpha_, 0.0f, 1.0f);
    const D2D1_RECT_F pop_rc = to_rect(layout_.device_popover);
    brush_->SetColor(to_d2d(active_theme_.surface, 0.98f * pa));
    render_target_->FillRoundedRectangle(D2D1::RoundedRect(pop_rc, 10.0f, 10.0f), brush_.Get());
    brush_->SetColor(to_d2d(active_theme_.border, pa));
    render_target_->DrawRoundedRectangle(D2D1::RoundedRect(pop_rc, 10.0f, 10.0f), brush_.Get(), 1.0f);

    const std::wstring cur_id = capture_.selected_device_id();
    for (const auto& box : layout_.hit_boxes) {
        const int raw = static_cast<int>(box.id);
        const int base = static_cast<int>(ControlId::DeviceItem0);
        if (raw < base) continue;
        const std::size_t idx = static_cast<std::size_t>(raw - base);
        if (idx >= cached_devices_.size()) continue;

        const bool selected = (cached_devices_[idx].id == cur_id);
        const bool hov = (hovered_id_ == box.id);
        const D2D1_RECT_F rc = to_rect(box.rect);
        if (selected || hov) {
            brush_->SetColor(to_d2d(active_theme_.control, (selected ? 1.0f : 0.7f) * pa));
            render_target_->FillRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), brush_.Get());
        }
        const float cy = 0.5f * (rc.top + rc.bottom);
        if (selected) {
            brush_->SetColor(to_d2d(active_theme_.primary, pa));
            render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rc.left + 10.0f, cy), 3.0f, 3.0f), brush_.Get());
        }
        if (font_caption_) {
            brush_->SetColor(to_d2d(selected ? active_theme_.text_primary : active_theme_.text_secondary, pa));
            render_target_->DrawTextW(
                cached_devices_[idx].name.c_str(), static_cast<UINT32>(cached_devices_[idx].name.size()),
                font_caption_.Get(), D2D1::RectF(rc.left + 20.0f, rc.top, rc.right - 8.0f, rc.bottom),
                brush_.Get());
        }
    }
}

void VisualizerWindow::draw_control_icon(ControlId id, const UiRect& r, bool hovered, bool is_playing, float alpha) {
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f;

    switch (id) {
        case ControlId::PinTop: {
            brush_->SetColor(to_d2d(always_on_top_ ? active_theme_.primary
                                                   : (hovered ? active_theme_.text_primary : active_theme_.text_secondary),
                                    alpha));
            render_target_->DrawLine(D2D1::Point2F(cx - 4.0f, cy - 5.0f), D2D1::Point2F(cx + 4.0f, cy - 5.0f), brush_.Get(), 1.4f);
            render_target_->DrawLine(D2D1::Point2F(cx - 2.5f, cy - 5.0f), D2D1::Point2F(cx - 3.5f, cy + 1.0f), brush_.Get(), 1.3f);
            render_target_->DrawLine(D2D1::Point2F(cx + 2.5f, cy - 5.0f), D2D1::Point2F(cx + 3.5f, cy + 1.0f), brush_.Get(), 1.3f);
            render_target_->DrawLine(D2D1::Point2F(cx - 5.0f, cy + 1.0f), D2D1::Point2F(cx + 5.0f, cy + 1.0f), brush_.Get(), 1.4f);
            render_target_->DrawLine(D2D1::Point2F(cx, cy + 1.0f), D2D1::Point2F(cx, cy + 6.0f), brush_.Get(), 1.4f);
            break;
        }
        case ControlId::ToggleDock: {
            brush_->SetColor(to_d2d(hovered ? active_theme_.text_primary : active_theme_.text_secondary, alpha));
            if (layout_mode_ == LayoutMode::MiniTile) {
                // Expand corners icon
                render_target_->DrawLine(D2D1::Point2F(cx - 5.0f, cy - 2.0f), D2D1::Point2F(cx - 5.0f, cy - 5.0f), brush_.Get(), 1.4f);
                render_target_->DrawLine(D2D1::Point2F(cx - 5.0f, cy - 5.0f), D2D1::Point2F(cx - 2.0f, cy - 5.0f), brush_.Get(), 1.4f);
                render_target_->DrawLine(D2D1::Point2F(cx + 2.0f, cy - 5.0f), D2D1::Point2F(cx + 5.0f, cy - 5.0f), brush_.Get(), 1.4f);
                render_target_->DrawLine(D2D1::Point2F(cx + 5.0f, cy - 5.0f), D2D1::Point2F(cx + 5.0f, cy - 2.0f), brush_.Get(), 1.4f);
                render_target_->DrawLine(D2D1::Point2F(cx - 5.0f, cy + 2.0f), D2D1::Point2F(cx - 5.0f, cy + 5.0f), brush_.Get(), 1.4f);
                render_target_->DrawLine(D2D1::Point2F(cx - 5.0f, cy + 5.0f), D2D1::Point2F(cx - 2.0f, cy + 5.0f), brush_.Get(), 1.4f);
                render_target_->DrawLine(D2D1::Point2F(cx + 2.0f, cy + 5.0f), D2D1::Point2F(cx + 5.0f, cy + 5.0f), brush_.Get(), 1.4f);
                render_target_->DrawLine(D2D1::Point2F(cx + 5.0f, cy + 5.0f), D2D1::Point2F(cx + 5.0f, cy + 2.0f), brush_.Get(), 1.4f);
            } else {
                // Mini tile collapse icon (square corner inside window)
                render_target_->DrawRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(cx - 5.5f, cy - 4.5f, cx + 5.5f, cy + 4.5f), 2.0f, 2.0f),
                    brush_.Get(), 1.3f);
                render_target_->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(cx - 3.5f, cy - 2.5f, cx + 0.5f, cy + 2.5f), 1.0f, 1.0f),
                    brush_.Get());
            }
            break;
        }
        case ControlId::ToggleSettings: {
            brush_->SetColor(to_d2d(settings_open_ ? active_theme_.primary
                                                   : (hovered ? active_theme_.text_primary : active_theme_.text_secondary),
                                    alpha));
            render_target_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 3.0f, 3.0f), brush_.Get(), 1.4f);
            for (int i = 0; i < 6; ++i) {
                const float a = static_cast<float>(i) * (kTwoPi / 6.0f);
                const float ca = std::cos(a);
                const float sa = std::sin(a);
                render_target_->DrawLine(
                    D2D1::Point2F(cx + ca * 4.2f, cy + sa * 4.2f),
                    D2D1::Point2F(cx + ca * 6.0f, cy + sa * 6.0f),
                    brush_.Get(), 1.4f);
            }
            break;
        }
        case ControlId::Minimize: {
            brush_->SetColor(to_d2d(hovered ? active_theme_.text_primary : active_theme_.text_secondary, alpha));
            render_target_->DrawLine(D2D1::Point2F(cx - 4.5f, cy + 2.5f), D2D1::Point2F(cx + 4.5f, cy + 2.5f), brush_.Get(), 1.5f);
            break;
        }
        case ControlId::Close: {
            brush_->SetColor(hovered ? D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha)
                                     : to_d2d(active_theme_.text_secondary, alpha));
            render_target_->DrawLine(D2D1::Point2F(cx - 4.0f, cy - 4.0f), D2D1::Point2F(cx + 4.0f, cy + 4.0f), brush_.Get(), 1.5f);
            render_target_->DrawLine(D2D1::Point2F(cx + 4.0f, cy - 4.0f), D2D1::Point2F(cx - 4.0f, cy + 4.0f), brush_.Get(), 1.5f);
            break;
        }
        case ControlId::DeviceSwitch: {
            const float hx = r.x + 13.0f;
            brush_->SetColor(to_d2d(active_theme_.text_secondary, alpha));
            render_target_->DrawLine(D2D1::Point2F(hx - 4.0f, cy + 1.0f), D2D1::Point2F(hx - 4.0f, cy - 1.5f), brush_.Get(), 1.2f);
            render_target_->DrawLine(D2D1::Point2F(hx - 4.0f, cy - 1.5f), D2D1::Point2F(hx, cy - 4.5f), brush_.Get(), 1.2f);
            render_target_->DrawLine(D2D1::Point2F(hx, cy - 4.5f), D2D1::Point2F(hx + 4.0f, cy - 1.5f), brush_.Get(), 1.2f);
            render_target_->DrawLine(D2D1::Point2F(hx + 4.0f, cy - 1.5f), D2D1::Point2F(hx + 4.0f, cy + 1.0f), brush_.Get(), 1.2f);
            render_target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(hx - 5.0f, cy + 0.5f, hx - 2.6f, cy + 4.5f), 1.0f, 1.0f), brush_.Get());
            render_target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(hx + 2.6f, cy + 0.5f, hx + 5.0f, cy + 4.5f), 1.0f, 1.0f), brush_.Get());
            const float chx = r.right() - 12.0f;
            render_target_->DrawLine(D2D1::Point2F(chx - 3.0f, cy - 1.5f), D2D1::Point2F(chx, cy + 1.5f), brush_.Get(), 1.3f);
            render_target_->DrawLine(D2D1::Point2F(chx, cy + 1.5f), D2D1::Point2F(chx + 3.0f, cy - 1.5f), brush_.Get(), 1.3f);
            break;
        }
        case ControlId::PlayPause: {
            brush_->SetColor(to_d2d(active_theme_.background, alpha));
            if (is_playing) {
                render_target_->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(cx - 4.5f, cy - 5.5f, cx - 1.5f, cy + 5.5f), 1.0f, 1.0f), brush_.Get());
                render_target_->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(cx + 1.5f, cy - 5.5f, cx + 4.5f, cy + 5.5f), 1.0f, 1.0f), brush_.Get());
            } else {
                ComPtr<ID2D1PathGeometry> path;
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink))) {
                    sink->BeginFigure(D2D1::Point2F(cx - 3.5f, cy - 6.0f), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(D2D1::Point2F(cx + 6.0f, cy));
                    sink->AddLine(D2D1::Point2F(cx - 3.5f, cy + 6.0f));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                    render_target_->FillGeometry(path.Get(), brush_.Get());
                }
            }
            break;
        }
        case ControlId::PrevTrack: {
            brush_->SetColor(to_d2d(hovered ? active_theme_.text_primary : active_theme_.text_secondary, alpha));
            render_target_->FillRectangle(D2D1::RectF(cx - 5.5f, cy - 4.8f, cx - 3.7f, cy + 4.8f), brush_.Get());
            ComPtr<ID2D1PathGeometry> path;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink))) {
                sink->BeginFigure(D2D1::Point2F(cx + 5.0f, cy - 4.8f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(cx - 2.0f, cy));
                sink->AddLine(D2D1::Point2F(cx + 5.0f, cy + 4.8f));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                render_target_->FillGeometry(path.Get(), brush_.Get());
            }
            break;
        }
        case ControlId::NextTrack: {
            brush_->SetColor(to_d2d(hovered ? active_theme_.text_primary : active_theme_.text_secondary, alpha));
            render_target_->FillRectangle(D2D1::RectF(cx + 3.7f, cy - 4.8f, cx + 5.5f, cy + 4.8f), brush_.Get());
            ComPtr<ID2D1PathGeometry> path;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink))) {
                sink->BeginFigure(D2D1::Point2F(cx - 5.0f, cy - 4.8f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(cx + 2.0f, cy));
                sink->AddLine(D2D1::Point2F(cx - 5.0f, cy + 4.8f));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                render_target_->FillGeometry(path.Get(), brush_.Get());
            }
            break;
        }
        case ControlId::MuteToggle: {
            const bool muted = capture_.is_muted();
            brush_->SetColor(muted ? D2D1::ColorF(0.95f, 0.45f, 0.45f, alpha)
                                   : to_d2d(hovered ? active_theme_.text_primary : active_theme_.text_secondary, alpha));
            ComPtr<ID2D1PathGeometry> path;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink))) {
                sink->BeginFigure(D2D1::Point2F(cx - 6.0f, cy - 2.2f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(cx - 3.0f, cy - 2.2f));
                sink->AddLine(D2D1::Point2F(cx + 0.5f, cy - 5.0f));
                sink->AddLine(D2D1::Point2F(cx + 0.5f, cy + 5.0f));
                sink->AddLine(D2D1::Point2F(cx - 3.0f, cy + 2.2f));
                sink->AddLine(D2D1::Point2F(cx - 6.0f, cy + 2.2f));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                render_target_->FillGeometry(path.Get(), brush_.Get());
            }
            if (muted) {
                render_target_->DrawLine(D2D1::Point2F(cx + 2.5f, cy - 2.5f), D2D1::Point2F(cx + 6.5f, cy + 2.5f), brush_.Get(), 1.4f);
                render_target_->DrawLine(D2D1::Point2F(cx + 6.5f, cy - 2.5f), D2D1::Point2F(cx + 2.5f, cy + 2.5f), brush_.Get(), 1.4f);
            } else {
                render_target_->DrawLine(D2D1::Point2F(cx + 3.0f, cy - 2.5f), D2D1::Point2F(cx + 3.8f, cy), brush_.Get(), 1.3f);
                render_target_->DrawLine(D2D1::Point2F(cx + 3.8f, cy), D2D1::Point2F(cx + 3.0f, cy + 2.5f), brush_.Get(), 1.3f);
                render_target_->DrawLine(D2D1::Point2F(cx + 5.2f, cy - 4.2f), D2D1::Point2F(cx + 6.2f, cy), brush_.Get(), 1.3f);
                render_target_->DrawLine(D2D1::Point2F(cx + 6.2f, cy), D2D1::Point2F(cx + 5.2f, cy + 4.2f), brush_.Get(), 1.3f);
            }
            break;
        }
        default:
            break;
    }
}

}  // namespace pulse::win
