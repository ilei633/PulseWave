#include "unix/sdl_gl_window.hpp"

#include "core/app_config.hpp"
#include "core/media_session_logic.hpp"

#define GL_SILENCE_DEPRECATION
#include <SDL2/SDL.h>
#include <SDL2/SDL_opengl.h>
#if defined(PULSE_HAS_SDL2_TTF)
#include <SDL2/SDL_ttf.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace pulse::unix_plat {

using pulse::core::ColorRgb;
using pulse::core::ControlId;
using pulse::core::LayoutMode;
using pulse::core::UiRect;

namespace {

constexpr float kTwoPi = 6.283185307179586f;

std::string wide_to_utf8(std::wstring_view ws) {
    std::string out;
    out.reserve(ws.size());
    for (wchar_t wc : ws) {
        const auto cp = static_cast<std::uint32_t>(wc);
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

void set_gl_color(ColorRgb c, float a = 1.0f) {
    glColor4f(c.r, c.g, c.b, a);
}

void draw_rounded_rect(UiRect r, float radius, bool filled) {
    const float rad = std::min({radius, r.w * 0.5f, r.h * 0.5f});
    constexpr int kSegs = 6;
    auto emit_arc = [&](float cx, float cy, float a0, float a1) {
        for (int i = 0; i <= kSegs; ++i) {
            const float a = a0 + (a1 - a0) * (static_cast<float>(i) / static_cast<float>(kSegs));
            glVertex2f(cx + std::cos(a) * rad, cy + std::sin(a) * rad);
        }
    };
    glBegin(filled ? GL_TRIANGLE_FAN : GL_LINE_LOOP);
    if (filled) {
        glVertex2f(r.x + r.w * 0.5f, r.y + r.h * 0.5f);
    }
    emit_arc(r.right() - rad, r.y + rad, -kTwoPi * 0.25f, 0.0f);
    emit_arc(r.right() - rad, r.bottom() - rad, 0.0f, kTwoPi * 0.25f);
    emit_arc(r.x + rad, r.bottom() - rad, kTwoPi * 0.25f, kTwoPi * 0.5f);
    emit_arc(r.x + rad, r.y + rad, kTwoPi * 0.5f, kTwoPi * 0.75f);
    if (filled) {
        glVertex2f(r.right() - rad, r.y);
    }
    glEnd();
}

void draw_circle(float cx, float cy, float radius, bool filled) {
    constexpr int kSegs = 24;
    glBegin(filled ? GL_TRIANGLE_FAN : GL_LINE_LOOP);
    if (filled) glVertex2f(cx, cy);
    for (int i = 0; i <= kSegs; ++i) {
        const float a = kTwoPi * static_cast<float>(i) / static_cast<float>(kSegs);
        glVertex2f(cx + std::cos(a) * radius, cy + std::sin(a) * radius);
    }
    glEnd();
}

void draw_line(float x0, float y0, float x1, float y1, float width = 1.4f) {
    glLineWidth(width);
    glBegin(GL_LINES);
    glVertex2f(x0, y0);
    glVertex2f(x1, y1);
    glEnd();
}

void draw_icon_gl(ControlId id, UiRect r, const pulse::core::VisualizerTheme& th,
                  bool hovered, bool is_playing, bool pinned, bool muted, LayoutMode lm, float alpha = 1.0f) {
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f;
    const ColorRgb fg = hovered ? th.text_primary : th.text_secondary;

    switch (id) {
        case ControlId::PinTop:
            set_gl_color(pinned ? th.primary : fg, alpha);
            draw_line(cx - 4.0f, cy - 5.0f, cx + 4.0f, cy - 5.0f);
            draw_line(cx - 2.5f, cy - 5.0f, cx - 3.5f, cy + 1.0f);
            draw_line(cx + 2.5f, cy - 5.0f, cx + 3.5f, cy + 1.0f);
            draw_line(cx - 5.0f, cy + 1.0f, cx + 5.0f, cy + 1.0f);
            draw_line(cx, cy + 1.0f, cx, cy + 6.0f);
            break;
        case ControlId::ToggleDock:
            set_gl_color(fg, alpha);
            draw_rounded_rect({cx - 5.5f, cy - 4.5f, 11.0f, 9.0f}, 2.0f, false);
            if (lm != LayoutMode::StudioCard) {
                draw_circle(cx, cy, 2.0f, true);
            } else {
                draw_rounded_rect({cx - 3.5f, cy - 2.5f, 4.0f, 5.0f}, 1.0f, true);
            }
            break;
        case ControlId::ToggleSettings:
            set_gl_color(hovered ? th.primary : fg, alpha);
            draw_circle(cx, cy, 3.2f, false);
            for (int i = 0; i < 6; ++i) {
                const float a = static_cast<float>(i) * (kTwoPi / 6.0f);
                draw_line(cx + std::cos(a) * 4.2f, cy + std::sin(a) * 4.2f,
                          cx + std::cos(a) * 6.0f, cy + std::sin(a) * 6.0f);
            }
            break;
        case ControlId::Minimize:
            set_gl_color(fg, alpha);
            draw_line(cx - 4.5f, cy + 2.5f, cx + 4.5f, cy + 2.5f);
            break;
        case ControlId::Close:
            set_gl_color(hovered ? ColorRgb{0.97f, 0.44f, 0.44f} : fg, alpha);
            draw_line(cx - 4.0f, cy - 4.0f, cx + 4.0f, cy + 4.0f, 1.6f);
            draw_line(cx + 4.0f, cy - 4.0f, cx - 4.0f, cy + 4.0f, 1.6f);
            break;
        case ControlId::PlayPause:
            set_gl_color(th.background, alpha);
            if (is_playing) {
                draw_rounded_rect({cx - 4.5f, cy - 5.5f, 3.0f, 11.0f}, 1.0f, true);
                draw_rounded_rect({cx + 1.5f, cy - 5.5f, 3.0f, 11.0f}, 1.0f, true);
            } else {
                glBegin(GL_TRIANGLES);
                glVertex2f(cx - 3.5f, cy - 6.0f);
                glVertex2f(cx + 6.0f, cy);
                glVertex2f(cx - 3.5f, cy + 6.0f);
                glEnd();
            }
            break;
        case ControlId::PrevTrack:
            set_gl_color(fg, alpha);
            draw_rounded_rect({cx - 5.5f, cy - 4.8f, 1.8f, 9.6f}, 0.5f, true);
            glBegin(GL_TRIANGLES);
            glVertex2f(cx + 5.0f, cy - 4.8f);
            glVertex2f(cx - 2.0f, cy);
            glVertex2f(cx + 5.0f, cy + 4.8f);
            glEnd();
            break;
        case ControlId::NextTrack:
            set_gl_color(fg, alpha);
            draw_rounded_rect({cx + 3.7f, cy - 4.8f, 1.8f, 9.6f}, 0.5f, true);
            glBegin(GL_TRIANGLES);
            glVertex2f(cx - 5.0f, cy - 4.8f);
            glVertex2f(cx + 2.0f, cy);
            glVertex2f(cx - 5.0f, cy + 4.8f);
            glEnd();
            break;
        case ControlId::MuteToggle:
            set_gl_color(muted ? ColorRgb{0.95f, 0.45f, 0.45f} : fg, alpha);
            glBegin(GL_POLYGON);
            glVertex2f(cx - 6.0f, cy - 2.2f);
            glVertex2f(cx - 3.0f, cy - 2.2f);
            glVertex2f(cx + 0.5f, cy - 5.0f);
            glVertex2f(cx + 0.5f, cy + 5.0f);
            glVertex2f(cx - 3.0f, cy + 2.2f);
            glVertex2f(cx - 6.0f, cy + 2.2f);
            glEnd();
            if (muted) {
                draw_line(cx + 2.5f, cy - 2.5f, cx + 6.5f, cy + 2.5f);
                draw_line(cx + 6.5f, cy - 2.5f, cx + 2.5f, cy + 2.5f);
            } else {
                draw_line(cx + 3.5f, cy - 3.0f, cx + 3.5f, cy + 3.0f);
                draw_line(cx + 5.8f, cy - 4.5f, cx + 5.8f, cy + 4.5f);
            }
            break;
        default:
            break;
    }
}

std::filesystem::path unix_config_path() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return std::filesystem::path(xdg) / "PulseWave" / "config.conf";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::filesystem::path(home) / ".config" / "PulseWave" / "config.conf";
    }
    return std::filesystem::path("PulseWave.conf");
}

#if defined(PULSE_HAS_SDL2_TTF)
const wchar_t* mode_tab_label(ControlId id) noexcept {
    switch (id) {
        case ControlId::ModeSpectrum: return L"Спектр";
        case ControlId::ModeWave:     return L"Волна";
        case ControlId::ModeOrb:      return L"Круг";
        case ControlId::ModeMirror:   return L"Зерк.";
        case ControlId::ModeSparks:   return L"Искры";
        case ControlId::ModeAura:     return L"Аура";
        default:                      return L"";
    }
}

const wchar_t* layout_mode_label(LayoutMode mode) noexcept {
    switch (mode) {
        case LayoutMode::StudioCard:   return L"Режим: Карточка";
        case LayoutMode::MiniTile:     return L"Режим: Плитка";
        case LayoutMode::TaskbarStrip: return L"Режим: Полоска";
    }
    return L"Режим: Карточка";
}

TTF_Font* open_system_font(int pt_size) {
    const std::array<const char*, 6> candidates{{
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/Library/Fonts/Arial.ttf",
    }};
    for (const char* path : candidates) {
        if (std::filesystem::exists(path)) {
            if (TTF_Font* f = TTF_OpenFont(path, pt_size)) return f;
        }
    }
    return nullptr;
}

void draw_text_gl(TTF_Font* font, const std::wstring& text, UiRect box, ColorRgb col,
                  bool centered = false, float alpha = 1.0f, float marquee_elapsed = -1.0f) {
    if (!font || text.empty() || box.w <= 4.0f || alpha <= 0.02f) return;
    const std::string utf8 = wide_to_utf8(text);
    SDL_Color c{
        static_cast<Uint8>(std::clamp(col.r * 255.0f, 0.0f, 255.0f)),
        static_cast<Uint8>(std::clamp(col.g * 255.0f, 0.0f, 255.0f)),
        static_cast<Uint8>(std::clamp(col.b * 255.0f, 0.0f, 255.0f)),
        255,
    };
    SDL_Surface* surf = TTF_RenderUTF8_Blended(font, utf8.c_str(), c);
    if (!surf) return;
    SDL_Surface* rgba = SDL_ConvertSurfaceFormat(surf, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(surf);
    if (!rgba) return;

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, rgba->w, rgba->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba->pixels);

    const float total_w = static_cast<float>(rgba->w);
    const float draw_w = std::min(total_w, box.w);
    const float draw_h = static_cast<float>(rgba->h);
    const float scroll_off = (marquee_elapsed >= 0.0f && total_w > box.w)
        ? pulse::core::compute_marquee_offset(total_w, box.w, marquee_elapsed)
        : 0.0f;
    const float x0 = (centered && total_w <= box.w) ? (box.x + (box.w - draw_w) * 0.5f) : box.x;
    const float y0 = box.y + (box.h - draw_h) * 0.5f;
    const float denom = std::max(1.0f, total_w);
    const float u0 = scroll_off / denom;
    const float u1 = std::min(1.0f, (scroll_off + draw_w) / denom);

    glEnable(GL_TEXTURE_2D);
    glColor4f(1.0f, 1.0f, 1.0f, alpha);
    glBegin(GL_QUADS);
    glTexCoord2f(u0, 0.0f); glVertex2f(x0, y0);
    glTexCoord2f(u1, 0.0f); glVertex2f(x0 + draw_w, y0);
    glTexCoord2f(u1, 1.0f); glVertex2f(x0 + draw_w, y0 + draw_h);
    glTexCoord2f(u0, 1.0f); glVertex2f(x0, y0 + draw_h);
    glEnd();
    glDisable(GL_TEXTURE_2D);

    glDeleteTextures(1, &tex);
    SDL_FreeSurface(rgba);
}
#endif

}  // namespace

SdlGlWindow::SdlGlWindow(UnixAudioCapture& capture, UnixMediaClient& media)
    : capture_(capture),
      media_(media),
      analyzer_(pulse::core::AnalyzerConfig{2048, 48, 128, 48000.0f, 34.0f, 16000.0f}),
      drain_buf_(16384, 0.0f),
      ambient_bands_(48, 0.0f) {
    load_settings();
    const auto themes = pulse::core::builtin_themes();
    if (!themes.empty()) active_theme_ = themes[theme_index_ % themes.size()];
}

void SdlGlWindow::load_settings() {
    std::ifstream in(unix_config_path());
    if (!in.is_open()) return;
    std::ostringstream ss;
    ss << in.rdbuf();
    const auto cfg = pulse::core::parse_config(ss.str());
    theme_index_ = static_cast<std::size_t>(std::clamp(cfg.theme_index, 0, 4));
    mode_ = static_cast<VisualizerMode>(std::clamp(cfg.visualizer_mode, 0, 5));
    layout_mode_ = static_cast<LayoutMode>(std::clamp(cfg.layout_mode, 0, 2));
    studio_w_ = std::clamp(cfg.studio_width, 380.0f, 1200.0f);
    studio_h_ = std::clamp(cfg.studio_height, 205.0f, 800.0f);
    restore_w_ = studio_w_;
    restore_h_ = studio_h_;
    always_on_top_ = cfg.always_on_top;
    bg_opacity_ = std::clamp(cfg.bg_opacity, 0.45f, 1.0f);
    startup_has_pos_ = cfg.has_position;
    startup_x_ = cfg.window_x;
    startup_y_ = cfg.window_y;
}

void SdlGlWindow::save_settings() const {
    pulse::core::AppConfig cfg{};
    cfg.theme_index = static_cast<int>(theme_index_);
    cfg.visualizer_mode = static_cast<int>(mode_);
    cfg.layout_mode = static_cast<int>(layout_mode_);
    cfg.studio_width = restore_w_;
    cfg.studio_height = restore_h_;
    cfg.has_position = startup_has_pos_;
    cfg.window_x = startup_x_;
    cfg.window_y = startup_y_;
    cfg.always_on_top = always_on_top_;
    cfg.bg_opacity = bg_opacity_;

    const auto path = unix_config_path();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::trunc);
    if (out.is_open()) {
        out << pulse::core::serialize_config(cfg);
    }
}

void SdlGlWindow::cycle_bg_opacity() {
    if (bg_opacity_ > 0.90f) bg_opacity_ = 0.80f;
    else if (bg_opacity_ > 0.70f) bg_opacity_ = 0.62f;
    else bg_opacity_ = 0.98f;
    save_settings();
}

void SdlGlWindow::update_sparks(float dt) {
    if (mode_ != VisualizerMode::Sparks) return;
    auto next_rand = [&]() -> float {
        spark_rng_ = spark_rng_ * 1664525u + 1013904223u;
        return static_cast<float>((spark_rng_ >> 8) & 0xFFFFu) / 65535.0f;
    };
    for (auto it = sparks_.begin(); it != sparks_.end();) {
        it->life += dt;
        if (it->life >= it->max_life || it->y < -0.05f) {
            it = sparks_.erase(it);
        } else {
            it->x += it->vx * dt;
            it->y += it->vy * dt;
            it->vy -= 0.14f * dt;
            ++it;
        }
    }
    const bool live_now = analyzer_.is_active();
    const float energy = live_now ? std::max(analyzer_.beat_pulse(), analyzer_.bass_energy()) : 0.08f;
    const int spawn_count = (live_now && energy > 0.22f) ? (energy > 0.65f ? 3 : 2) : ((sparks_.size() < 8) ? 1 : 0);
    for (int s = 0; s < spawn_count && sparks_.size() < 56; ++s) {
        UnixSparkParticle p{};
        p.x = 0.08f + next_rand() * 0.84f;
        p.y = 0.94f;
        p.vx = (next_rand() - 0.5f) * 0.24f;
        p.vy = -(0.22f + energy * 0.55f + next_rand() * 0.22f);
        p.max_life = 0.65f + next_rand() * 0.65f;
        p.radius = 1.6f + energy * 2.4f + next_rand() * 1.4f;
        p.color_t = next_rand();
        sparks_.push_back(p);
    }
}

void SdlGlWindow::update_smooth_theme(float dt, const MediaSnapshot& snap) {
    const auto themes = pulse::core::builtin_themes();
    if (themes.empty()) return;
    auto target = themes[theme_index_ % themes.size()];
    if (target.adaptive_from_cover && snap.has_dominant_accent) {
        target = pulse::core::build_adaptive_theme(snap.dominant_accent);
    }
    const float t = std::clamp(dt * 8.0f, 0.0f, 1.0f);
    active_theme_.name = target.name;
    active_theme_.background = pulse::core::lerp_color(active_theme_.background, target.background, t);
    active_theme_.surface = pulse::core::lerp_color(active_theme_.surface, target.surface, t);
    active_theme_.canvas = pulse::core::lerp_color(active_theme_.canvas, target.canvas, t);
    active_theme_.control = pulse::core::lerp_color(active_theme_.control, target.control, t);
    active_theme_.border = pulse::core::lerp_color(active_theme_.border, target.border, t);
    active_theme_.primary = pulse::core::lerp_color(active_theme_.primary, target.primary, t);
    active_theme_.secondary = pulse::core::lerp_color(active_theme_.secondary, target.secondary, t);
    active_theme_.text_primary = pulse::core::lerp_color(active_theme_.text_primary, target.text_primary, t);
    active_theme_.text_secondary = pulse::core::lerp_color(active_theme_.text_secondary, target.text_secondary, t);
    active_theme_.text_muted = pulse::core::lerp_color(active_theme_.text_muted, target.text_muted, t);
}

void SdlGlWindow::handle_click(ControlId id) {
    switch (id) {
        case ControlId::PrevTrack: media_.send_command(UnixMediaClient::CommandType::PreviousTrack); break;
        case ControlId::PlayPause: media_.send_command(UnixMediaClient::CommandType::TogglePlayPause); break;
        case ControlId::NextTrack: media_.send_command(UnixMediaClient::CommandType::NextTrack); break;
        case ControlId::ModeSpectrum: mode_ = VisualizerMode::SpectrumBars; save_settings(); break;
        case ControlId::ModeWave: mode_ = VisualizerMode::Waveform; save_settings(); break;
        case ControlId::ModeOrb: mode_ = VisualizerMode::RadialOrb; save_settings(); break;
        case ControlId::ModeMirror: mode_ = VisualizerMode::MirrorSpectrum; save_settings(); break;
        case ControlId::ModeSparks: mode_ = VisualizerMode::Sparks; save_settings(); break;
        case ControlId::ModeAura: mode_ = VisualizerMode::Aura; save_settings(); break;
        case ControlId::MuteToggle: capture_.toggle_mute(); break;
        case ControlId::ToggleSettings:
            device_menu_open_ = false;
            settings_open_ = !settings_open_;
            break;
        case ControlId::SettingsTabAppearance: settings_tab_ = 0; break;
        case ControlId::SettingsTabSystem: settings_tab_ = 1; break;
        case ControlId::CycleBgOpacity: cycle_bg_opacity(); break;
        case ControlId::DeviceSwitch:
            settings_open_ = false;
            cached_devices_ = capture_.output_devices();
            device_menu_open_ = !device_menu_open_;
            break;
        case ControlId::Theme0: theme_index_ = 0; save_settings(); break;
        case ControlId::Theme1: theme_index_ = 1; save_settings(); break;
        case ControlId::Theme2: theme_index_ = 2; save_settings(); break;
        case ControlId::Theme3: theme_index_ = 3; save_settings(); break;
        case ControlId::Theme4: theme_index_ = 4; save_settings(); break;
        default: {
            const int raw = static_cast<int>(id);
            const int base = static_cast<int>(ControlId::DeviceItem0);
            if (raw >= base) {
                const auto idx = static_cast<std::size_t>(raw - base);
                if (idx < cached_devices_.size()) capture_.select_device(cached_devices_[idx].id);
                device_menu_open_ = false;
            }
            break;
        }
    }
}

int SdlGlWindow::run() {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return 1;
#if defined(PULSE_HAS_SDL2_TTF)
    TTF_Init();
    TTF_Font* font_title = open_system_font(15);
    TTF_Font* font_sub = open_system_font(12);
    TTF_Font* font_cap = open_system_font(11);
#endif

    SDL_Window* win = SDL_CreateWindow(
        "PulseWave",
        startup_has_pos_ ? startup_x_ : SDL_WINDOWPOS_CENTERED,
        startup_has_pos_ ? startup_y_ : SDL_WINDOWPOS_CENTERED,
        static_cast<int>(studio_w_), static_cast<int>(studio_h_),
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!win) {
        SDL_Quit();
        return 1;
    }
    SDL_SetWindowMinimumSize(win, 330, 175);
    SDL_SetWindowOpacity(win, 0.0f);
    SDL_SetWindowAlwaysOnTop(win, always_on_top_ ? SDL_TRUE : SDL_FALSE);
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    SDL_GL_SetSwapInterval(1);
    cached_devices_ = capture_.output_devices();

    auto last_t = std::chrono::steady_clock::now();
    bool running = true;
    bool mouse_inside = false;
    ControlId hovered = ControlId::None;

    auto switch_mode_resize = [&](LayoutMode target_mode) {
        layout_mode_ = target_mode;
        settings_open_ = false;
        device_menu_open_ = false;
        tile_expand_t_ = 0.0f;
        tile_hover_want_ = false;
        if (layout_mode_ == LayoutMode::MiniTile) {
            SDL_SetWindowMinimumSize(
                win,
                static_cast<int>(pulse::core::kMiniTileCollapsedWidth),
                static_cast<int>(pulse::core::kMiniTileHeight));
            SDL_SetWindowSize(
                win,
                static_cast<int>(pulse::core::kMiniTileCollapsedWidth),
                static_cast<int>(pulse::core::kMiniTileHeight));
        } else if (layout_mode_ == LayoutMode::TaskbarStrip) {
            SDL_SetWindowMinimumSize(
                win,
                static_cast<int>(pulse::core::kStripWidth),
                static_cast<int>(pulse::core::kStripHeight));
            SDL_SetWindowSize(
                win,
                static_cast<int>(pulse::core::kStripWidth),
                static_cast<int>(pulse::core::kStripHeight));
        } else {
            SDL_SetWindowMinimumSize(win, 330, 175);
            SDL_SetWindowSize(win, static_cast<int>(std::max(400.0f, restore_w_)), static_cast<int>(std::max(220.0f, restore_h_)));
        }
        save_settings();
    };
    if (layout_mode_ != LayoutMode::StudioCard) {
        switch_mode_resize(layout_mode_);
    }

    while (running) {
        const auto now_t = std::chrono::steady_clock::now();
        const float dt = std::clamp(
            std::chrono::duration<float>(now_t - last_t).count(), 0.004f, 0.05f);
        last_t = now_t;
        elapsed_ += dt;

        if (window_alpha_ < 1.0f) {
            window_alpha_ = pulse::core::step_smooth_value(window_alpha_, 1.0f, dt, 8.5f);
        }
        SDL_SetWindowOpacity(win, pulse::core::ease_out_cubic(window_alpha_) * bg_opacity_);

        int win_w = 460, win_h = 258;
        SDL_GetWindowSize(win, &win_w, &win_h);
        if (layout_mode_ == LayoutMode::StudioCard) {
            studio_w_ = static_cast<float>(win_w);
            studio_h_ = static_cast<float>(win_h);
            if (!pulse::core::should_collapse_to_mini_tile(studio_w_, studio_h_)) {
                restore_w_ = studio_w_;
                restore_h_ = studio_h_;
            } else if ((SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON(SDL_BUTTON_LEFT)) == 0) {
                switch_mode_resize(LayoutMode::MiniTile);
            }
        } else if (layout_mode_ == LayoutMode::MiniTile) {
            if (mouse_inside || dragging_seek_ || dragging_volume_) {
                tile_hover_want_ = true;
                tile_leave_timer_ = 0.0f;
            } else {
                tile_leave_timer_ += dt;
                if (tile_leave_timer_ >= 0.28f) {
                    tile_hover_want_ = false;
                }
            }
            const float next_t = pulse::core::step_smooth_value(
                tile_expand_t_, tile_hover_want_ ? 1.0f : 0.0f, dt, tile_hover_want_ ? 14.0f : 11.0f);
            if (std::fabs(next_t - tile_expand_t_) > 1e-4f) {
                tile_expand_t_ = next_t;
                const float eased = pulse::core::ease_out_cubic(tile_expand_t_);
                const int target_w = static_cast<int>(std::lround(
                    pulse::core::kMiniTileCollapsedWidth +
                    (pulse::core::kMiniTileExpandedWidth - pulse::core::kMiniTileCollapsedWidth) * eased));
                SDL_SetWindowSize(win, target_w, static_cast<int>(pulse::core::kMiniTileHeight));
                win_w = target_w;
                win_h = static_cast<int>(pulse::core::kMiniTileHeight);
            }
        } else {
            win_w = static_cast<int>(pulse::core::kStripWidth);
            win_h = static_cast<int>(pulse::core::kStripHeight);
        }

        const float eased_t = pulse::core::ease_out_cubic(tile_expand_t_);
        layout_ = pulse::core::compute_studio_layout(
            static_cast<float>(win_w), static_cast<float>(win_h),
            layout_mode_, settings_open_, device_menu_open_, cached_devices_.size(),
            eased_t, false, settings_tab_);

        SDL_Event ev{};
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) running = false;
            else if (ev.type == SDL_WINDOWEVENT) {
                if (ev.window.event == SDL_WINDOWEVENT_ENTER) mouse_inside = true;
                else if (ev.window.event == SDL_WINDOWEVENT_LEAVE) mouse_inside = false;
                else if (ev.window.event == SDL_WINDOWEVENT_MOVED) {
                    startup_has_pos_ = true;
                    startup_x_ = ev.window.data1;
                    startup_y_ = ev.window.data2;
                }
            } else if (ev.type == SDL_MOUSEMOTION) {
                mouse_inside = true;
                const float mx = static_cast<float>(ev.motion.x);
                const float my = static_cast<float>(ev.motion.y);
                if (dragging_seek_) seek_preview_ratio_ = pulse::core::slider_ratio_from_x(layout_.seek_bar, mx);
                else if (dragging_volume_) capture_.set_master_volume(pulse::core::slider_ratio_from_x(layout_.volume_bar, mx));
                else hovered = pulse::core::hit_test_layout(layout_, mx, my);
            } else if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
                const float mx = static_cast<float>(ev.button.x);
                const float my = static_cast<float>(ev.button.y);
                const ControlId hit = pulse::core::hit_test_layout(layout_, mx, my);
                if (hit == ControlId::SeekBar) {
                    dragging_seek_ = true;
                    seek_preview_ratio_ = pulse::core::slider_ratio_from_x(layout_.seek_bar, mx);
                } else if (hit == ControlId::VolumeBar) {
                    dragging_volume_ = true;
                    capture_.set_master_volume(pulse::core::slider_ratio_from_x(layout_.volume_bar, mx));
                } else if (hit == ControlId::Close) {
                    running = false;
                } else if (hit == ControlId::Minimize) {
                    SDL_MinimizeWindow(win);
                } else if (hit == ControlId::PinTop) {
                    always_on_top_ = !always_on_top_;
                    SDL_SetWindowAlwaysOnTop(win, always_on_top_ ? SDL_TRUE : SDL_FALSE);
                    save_settings();
                } else if (hit == ControlId::ToggleDock) {
                    switch_mode_resize(layout_mode_ == LayoutMode::StudioCard ? LayoutMode::MiniTile : LayoutMode::StudioCard);
                } else if (hit == ControlId::CycleWindowMode) {
                    const LayoutMode next = (layout_mode_ == LayoutMode::StudioCard)
                        ? LayoutMode::MiniTile
                        : (layout_mode_ == LayoutMode::MiniTile ? LayoutMode::TaskbarStrip : LayoutMode::StudioCard);
                    switch_mode_resize(next);
                } else if (hit != ControlId::None) {
                    handle_click(hit);
                } else {
                    settings_open_ = false;
                    device_menu_open_ = false;
                }
            } else if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) {
                if (dragging_seek_) {
                    dragging_seek_ = false;
                    const auto snap = media_.snapshot();
                    if (snap.duration_seconds > 0) {
                        media_.seek_to(pulse::core::seek_seconds_from_x(
                            layout_.seek_bar, static_cast<float>(ev.button.x), snap.duration_seconds));
                    }
                }
                dragging_volume_ = false;
            } else if (ev.type == SDL_MOUSEWHEEL) {
                capture_.set_master_volume(capture_.master_volume() + (ev.wheel.y > 0 ? 0.04f : -0.04f));
            } else if (ev.type == SDL_KEYDOWN) {
                switch (ev.key.keysym.sym) {
                    case SDLK_1: mode_ = VisualizerMode::SpectrumBars; save_settings(); break;
                    case SDLK_2: mode_ = VisualizerMode::Waveform; save_settings(); break;
                    case SDLK_3: mode_ = VisualizerMode::RadialOrb; save_settings(); break;
                    case SDLK_4: mode_ = VisualizerMode::MirrorSpectrum; save_settings(); break;
                    case SDLK_5: mode_ = VisualizerMode::Sparks; save_settings(); break;
                    case SDLK_6: mode_ = VisualizerMode::Aura; save_settings(); break;
                    case SDLK_t:
                        theme_index_ = (theme_index_ + 1) % pulse::core::builtin_themes().size();
                        save_settings();
                        break;
                    case SDLK_p:
                        always_on_top_ = !always_on_top_;
                        SDL_SetWindowAlwaysOnTop(win, always_on_top_ ? SDL_TRUE : SDL_FALSE);
                        save_settings();
                        break;
                    case SDLK_c: {
                        const LayoutMode next = (layout_mode_ == LayoutMode::StudioCard)
                            ? LayoutMode::MiniTile
                            : (layout_mode_ == LayoutMode::MiniTile ? LayoutMode::TaskbarStrip : LayoutMode::StudioCard);
                        switch_mode_resize(next);
                        break;
                    }
                    case SDLK_SPACE: media_.send_command(UnixMediaClient::CommandType::TogglePlayPause); break;
                    case SDLK_LEFT: media_.send_command(UnixMediaClient::CommandType::PreviousTrack); break;
                    case SDLK_RIGHT: media_.send_command(UnixMediaClient::CommandType::NextTrack); break;
                    case SDLK_m: capture_.toggle_mute(); break;
                    case SDLK_ESCAPE:
                        if (settings_open_ || device_menu_open_) {
                            settings_open_ = false;
                            device_menu_open_ = false;
                        } else {
                            running = false;
                        }
                        break;
                    default: break;
                }
            }
        }

        analyzer_.set_sample_rate(static_cast<float>(capture_.sample_rate()));
        while (true) {
            const std::size_t got = capture_.drain_samples(drain_buf_);
            if (got == 0) break;
            analyzer_.push_samples(std::span<const float>(drain_buf_.data(), got));
        }
        analyzer_.update(dt);
        update_sparks(dt);
        for (std::size_t i = 0; i < ambient_bands_.size(); ++i) {
            ambient_bands_[i] = std::max(0.025f, 0.045f + 0.03f * std::sin(static_cast<float>(i) * 0.22f - elapsed_ * 1.8f));
        }

        const MediaSnapshot snap = media_.snapshot();
        update_smooth_theme(dt, snap);

        int draw_w = win_w, draw_h = win_h;
        SDL_GL_GetDrawableSize(win, &draw_w, &draw_h);
        glViewport(0, 0, draw_w, draw_h);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glOrtho(0.0, static_cast<double>(win_w), static_cast<double>(win_h), 0.0, -1.0, 1.0);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        glClearColor(active_theme_.background.r, active_theme_.background.g, active_theme_.background.b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        const bool live = analyzer_.is_active();
        const auto bands = live ? analyzer_.bands() : std::span<const float>(ambient_bands_);
        [[maybe_unused]] const auto fmt = pulse::core::format_track_display(snap.title, snap.artist, snap.album, snap.app_id);

        if (layout_mode_ == LayoutMode::TaskbarStrip) {
            set_gl_color(active_theme_.surface);
            draw_rounded_rect(layout_.album_art, 6.0f, true);
            set_gl_color(active_theme_.primary);
            draw_circle(layout_.album_art.x + layout_.album_art.w * 0.5f, layout_.album_art.y + layout_.album_art.h * 0.5f, 4.5f, true);
            set_gl_color(active_theme_.border);
            draw_rounded_rect(layout_.album_art, 6.0f, false);

#if defined(PULSE_HAS_SDL2_TTF)
            draw_text_gl(font_sub, fmt.primary, layout_.title_rect, active_theme_.text_primary, false, 1.0f, elapsed_);
#endif
            if (!layout_.micro_spectrum.empty() && !bands.empty()) {
                constexpr std::size_t kMicro = 7;
                const float slot = layout_.micro_spectrum.w / static_cast<float>(kMicro);
                for (std::size_t i = 0; i < kMicro; ++i) {
                    const float val = std::clamp(bands[(i * bands.size()) / kMicro], 0.08f, 1.0f);
                    const float bh = std::max(3.0f, val * layout_.micro_spectrum.h);
                    const float bx = layout_.micro_spectrum.x + static_cast<float>(i) * slot + 1.2f;
                    set_gl_color(active_theme_.primary, live ? 0.90f : 0.35f);
                    draw_rounded_rect({bx, layout_.micro_spectrum.bottom() - bh, slot - 2.4f, bh}, 1.4f, true);
                }
            }

            for (const auto& box : layout_.hit_boxes) {
                const bool hov = (hovered == box.id);
                if (box.id == ControlId::PlayPause) {
                    set_gl_color(active_theme_.text_primary);
                    draw_circle(box.rect.x + box.rect.w * 0.5f, box.rect.y + box.rect.h * 0.5f, box.rect.w * 0.5f, true);
                } else if (hov) {
                    set_gl_color(active_theme_.control);
                    draw_rounded_rect(box.rect, 6.0f, true);
                }
                draw_icon_gl(box.id, box.rect, active_theme_, hov, snap.is_playing, always_on_top_, capture_.is_muted(), layout_mode_, 1.0f);
            }
        } else if (layout_mode_ == LayoutMode::MiniTile) {
            set_gl_color(active_theme_.surface);
            draw_rounded_rect(layout_.album_art, 10.0f, true);
            set_gl_color(active_theme_.primary);
            draw_circle(layout_.album_art.x + layout_.album_art.w * 0.5f, layout_.album_art.y + layout_.album_art.h * 0.5f, 6.0f, true);
            set_gl_color(active_theme_.border);
            draw_rounded_rect(layout_.album_art, 10.0f, false);

#if defined(PULSE_HAS_SDL2_TTF)
            const float tile_title_alpha = 1.0f - layout_.drawer_alpha;
            draw_text_gl(font_cap, fmt.primary,
                         {layout_.tile_card.x + 6.0f, layout_.album_art.bottom() + 2.0f, layout_.tile_card.w - 12.0f, 16.0f},
                         active_theme_.text_primary, true, tile_title_alpha);
#endif
            const float da = layout_.drawer_alpha;
            if (da > 0.02f) {
                const float sy = layout_.seek_bar.y + layout_.seek_bar.h * 0.5f;
                set_gl_color(active_theme_.control, da);
                draw_rounded_rect({layout_.seek_bar.x, sy - 2.0f, layout_.seek_bar.w, 4.0f}, 2.0f, true);
                const float sfrac = (snap.duration_seconds > 0)
                    ? std::clamp(static_cast<float>(snap.position_seconds) / static_cast<float>(snap.duration_seconds), 0.0f, 1.0f)
                    : 0.0f;
                if (sfrac > 0.0f) {
                    set_gl_color(active_theme_.primary, da);
                    draw_rounded_rect({layout_.seek_bar.x, sy - 2.0f, layout_.seek_bar.w * sfrac, 4.0f}, 2.0f, true);
                }

                const float vy = layout_.volume_bar.y + layout_.volume_bar.h * 0.5f;
                set_gl_color(active_theme_.control, da);
                draw_rounded_rect({layout_.volume_bar.x, vy - 2.0f, layout_.volume_bar.w, 4.0f}, 2.0f, true);
                const float vol = capture_.is_muted() ? 0.0f : capture_.master_volume();
                set_gl_color(active_theme_.text_primary, da);
                draw_rounded_rect({layout_.volume_bar.x, vy - 2.0f, layout_.volume_bar.w * vol, 4.0f}, 2.0f, true);

                for (const auto& box : layout_.hit_boxes) {
                    if (box.id == ControlId::SeekBar || box.id == ControlId::VolumeBar) continue;
                    const bool hov = (hovered == box.id);
                    if (box.id == ControlId::PlayPause) {
                        set_gl_color(active_theme_.text_primary, da);
                        draw_circle(box.rect.x + box.rect.w * 0.5f, box.rect.y + box.rect.h * 0.5f, box.rect.w * 0.5f, true);
                    } else if (hov) {
                        set_gl_color(active_theme_.control, da);
                        draw_rounded_rect(box.rect, 7.0f, true);
                    }
                    draw_icon_gl(box.id, box.rect, active_theme_, hov, snap.is_playing, always_on_top_, capture_.is_muted(), layout_mode_, da);
                }
#if defined(PULSE_HAS_SDL2_TTF)
                draw_text_gl(font_title, fmt.primary, layout_.title_rect, active_theme_.text_primary, false, da, elapsed_);
                draw_text_gl(font_sub, fmt.secondary, layout_.artist_rect, active_theme_.text_secondary, false, da, elapsed_);
#endif
            }
        } else {
            set_gl_color(active_theme_.surface);
            draw_rounded_rect(layout_.source_badge, 7.0f, true);
            draw_rounded_rect(layout_.device_pill, 7.0f, true);
            set_gl_color(active_theme_.border);
            draw_rounded_rect(layout_.source_badge, 7.0f, false);
            draw_rounded_rect(layout_.device_pill, 7.0f, false);

            set_gl_color(active_theme_.surface);
            draw_rounded_rect(layout_.album_art, 10.0f, true);
            set_gl_color(active_theme_.primary);
            draw_circle(layout_.album_art.x + 29.0f, layout_.album_art.y + 29.0f, 6.0f, true);
            set_gl_color(active_theme_.border);
            draw_rounded_rect(layout_.album_art, 10.0f, false);

            const float sy = layout_.seek_bar.y + layout_.seek_bar.h * 0.5f;
            set_gl_color(active_theme_.control);
            draw_rounded_rect({layout_.seek_bar.x, sy - 2.0f, layout_.seek_bar.w, 4.0f}, 2.0f, true);
            const float sfrac = dragging_seek_
                ? seek_preview_ratio_
                : ((snap.duration_seconds > 0)
                    ? std::clamp(static_cast<float>(snap.position_seconds) / static_cast<float>(snap.duration_seconds), 0.0f, 1.0f)
                    : 0.0f);
            if (sfrac > 0.0f) {
                set_gl_color(active_theme_.primary);
                draw_rounded_rect({layout_.seek_bar.x, sy - 2.0f, layout_.seek_bar.w * sfrac, 4.0f}, 2.0f, true);
            }

            set_gl_color(active_theme_.canvas);
            draw_rounded_rect(layout_.visualizer_canvas, 10.0f, true);
            set_gl_color(active_theme_.border);
            draw_rounded_rect(layout_.visualizer_canvas, 10.0f, false);

            const float ax = layout_.visualizer_canvas.x + 12.0f;
            const float ay_top = layout_.visualizer_canvas.y + 10.0f;
            const float aw = layout_.visualizer_canvas.w - 24.0f;
            const float ah = layout_.visualizer_canvas.h - 20.0f;
            const float ay_bot = ay_top + ah;

            if (mode_ == VisualizerMode::SpectrumBars || mode_ == VisualizerMode::MirrorSpectrum) {
                const float slot = aw / static_cast<float>(std::max<std::size_t>(1, bands.size()));
                const float bw = std::max(2.5f, slot * 0.62f);
                const float cy = ay_top + ah * 0.5f;
                for (std::size_t i = 0; i < bands.size(); ++i) {
                    const float t = static_cast<float>(i) / static_cast<float>(std::max<std::size_t>(1, bands.size() - 1));
                    const ColorRgb col = pulse::core::lerp_color(active_theme_.primary, active_theme_.secondary, t * 0.85f);
                    set_gl_color(col, live ? (0.94f - 0.24f * t) : 0.35f);
                    const float bx = ax + static_cast<float>(i) * slot + (slot - bw) * 0.5f;
                    if (mode_ == VisualizerMode::SpectrumBars) {
                        const float bh = std::max(3.0f, std::clamp(bands[i], 0.02f, 1.0f) * (ah - 6.0f));
                        draw_rounded_rect({bx, ay_bot - bh, bw, bh}, 2.5f, true);
                    } else {
                        const float hh = std::max(2.0f, std::clamp(bands[i], 0.03f, 1.0f) * ah * 0.46f);
                        draw_rounded_rect({bx, cy - hh, bw, hh * 2.0f}, 2.5f, true);
                    }
                }
            } else if (mode_ == VisualizerMode::Waveform) {
                const auto wave = analyzer_.waveform();
                const float cy = ay_top + ah * 0.5f;
                set_gl_color(active_theme_.primary, live ? 0.95f : 0.45f);
                glLineWidth(2.0f);
                glBegin(GL_LINE_STRIP);
                for (std::size_t i = 0; i < wave.size(); ++i) {
                    const float t = static_cast<float>(i) / static_cast<float>(std::max<std::size_t>(1, wave.size() - 1));
                    const float y_val = live
                        ? std::clamp(wave[i] * 2.0f, -1.0f, 1.0f)
                        : std::sin(t * 14.0f - elapsed_ * 2.1f) * 0.14f;
                    glVertex2f(ax + t * aw, cy - y_val * ah * 0.42f);
                }
                glEnd();
            } else if (mode_ == VisualizerMode::RadialOrb) {
                const float cx = ax + aw * 0.5f;
                const float cy = ay_top + ah * 0.5f;
                const float max_r = std::min(aw, ah) * 0.47f;
                const float base_r = max_r * (0.44f + 0.06f * analyzer_.beat_pulse());
                set_gl_color(active_theme_.border);
                draw_circle(cx, cy, base_r, false);
                for (std::size_t i = 0; i < bands.size(); ++i) {
                    const float frac = static_cast<float>(i) / static_cast<float>(bands.size());
                    const float a = elapsed_ * 0.18f + frac * kTwoPi;
                    const float r1 = base_r + 3.0f + std::clamp(bands[i], 0.02f, 1.0f) * (max_r - base_r);
                    set_gl_color(pulse::core::lerp_color(active_theme_.primary, active_theme_.secondary, frac * 0.8f), live ? 0.92f : 0.40f);
                    draw_line(cx + std::cos(a) * (base_r + 3.0f), cy + std::sin(a) * (base_r + 3.0f),
                              cx + std::cos(a) * r1, cy + std::sin(a) * r1, 2.4f);
                }
            } else if (mode_ == VisualizerMode::Sparks) {
                if (!bands.empty()) {
                    const std::size_t n = std::min<std::size_t>(24, bands.size());
                    const float slot_w = aw / static_cast<float>(n);
                    for (std::size_t i = 0; i < n; ++i) {
                        const float v = std::clamp(bands[(i * bands.size()) / n], 0.02f, 1.0f);
                        const float bh = std::max(2.0f, v * ah * 0.36f);
                        const float x0 = ax + static_cast<float>(i) * slot_w + 2.0f;
                        set_gl_color(active_theme_.primary, live ? 0.28f : 0.14f);
                        draw_rounded_rect({x0, ay_bot - bh, std::max(2.0f, slot_w - 4.0f), bh}, 2.0f, true);
                    }
                }
                for (const auto& p : sparks_) {
                    const float life_frac = std::clamp(p.life / std::max(0.1f, p.max_life), 0.0f, 1.0f);
                    const float fade = (1.0f - life_frac) * (live ? 0.95f : 0.45f);
                    const float px = ax + p.x * aw;
                    const float py = ay_top + p.y * ah;
                    const ColorRgb col = pulse::core::lerp_color(active_theme_.primary, active_theme_.secondary, p.color_t);
                    set_gl_color(col, fade * 0.28f);
                    draw_circle(px, py, p.radius * 2.1f, true);
                    set_gl_color(col, fade);
                    draw_circle(px, py, p.radius, true);
                }
            } else {
                const float cx = ax + aw * 0.5f;
                const float cy = ay_top + ah * 0.5f;
                const float bass = live ? std::clamp(analyzer_.bass_energy(), 0.05f, 1.0f) : 0.14f;
                const float pulse = live ? analyzer_.beat_pulse() : 0.05f;
                const float rms = live ? std::clamp(analyzer_.rms_level(), 0.05f, 1.0f) : 0.12f;
                for (int ring = 3; ring >= 0; --ring) {
                    const float f = static_cast<float>(ring) / 3.0f;
                    const float breath = 0.5f + 0.5f * std::sin(elapsed_ * (1.8f + f) - static_cast<float>(ring) * 0.9f);
                    const float rx = std::min(aw * 0.48f, aw * (0.14f + 0.11f * static_cast<float>(ring) + 0.07f * bass + 0.02f * breath));
                    const float ry = std::min(ah * 0.48f, ah * (0.20f + 0.13f * static_cast<float>(ring) + 0.09f * (rms + pulse * 0.4f)));
                    set_gl_color(pulse::core::lerp_color(active_theme_.primary, active_theme_.secondary, f),
                                 live ? (0.42f - 0.07f * ring) : 0.16f);
                    glLineWidth(ring == 0 ? 2.4f : 1.6f);
                    glBegin(GL_LINE_LOOP);
                    for (int s = 0; s < 32; ++s) {
                        const float a = kTwoPi * static_cast<float>(s) / 32.0f;
                        glVertex2f(cx + std::cos(a) * rx, cy + std::sin(a) * ry);
                    }
                    glEnd();
                }
                if (!bands.empty()) {
                    constexpr std::size_t kPts = 48;
                    set_gl_color(active_theme_.primary, live ? 0.90f : 0.35f);
                    glLineWidth(2.2f);
                    glBegin(GL_LINE_STRIP);
                    for (std::size_t i = 0; i < kPts; ++i) {
                        const float t = static_cast<float>(i) / static_cast<float>(kPts - 1);
                        const float env = std::sin(t * 3.14159265f);
                        const float b = bands[(i * bands.size()) / kPts];
                        const float osc = std::sin(t * 10.0f - elapsed_ * 4.2f);
                        glVertex2f(ax + t * aw, cy + osc * env * (0.12f + b * 0.72f) * ah * 0.46f);
                    }
                    glEnd();
                }
            }

            set_gl_color(active_theme_.canvas);
            draw_rounded_rect(layout_.mode_group_rect, 8.0f, true);
            set_gl_color(active_theme_.border);
            draw_rounded_rect(layout_.mode_group_rect, 8.0f, false);

            const float vy = layout_.volume_bar.y + layout_.volume_bar.h * 0.5f;
            set_gl_color(active_theme_.control);
            draw_rounded_rect({layout_.volume_bar.x, vy - 2.0f, layout_.volume_bar.w, 4.0f}, 2.0f, true);
            const float vol = capture_.is_muted() ? 0.0f : capture_.master_volume();
            set_gl_color(active_theme_.text_primary);
            draw_rounded_rect({layout_.volume_bar.x, vy - 2.0f, layout_.volume_bar.w * vol, 4.0f}, 2.0f, true);
            draw_circle(layout_.volume_bar.x + layout_.volume_bar.w * vol, vy, 4.5f, true);

            for (const auto& box : layout_.hit_boxes) {
                if (!layout_.settings_popover.empty() && layout_.settings_popover.contains(box.rect.x + 1.0f, box.rect.y + 1.0f)) continue;
                if (!layout_.device_popover.empty() && layout_.device_popover.contains(box.rect.x + 1.0f, box.rect.y + 1.0f)) continue;

                const bool hov = (hovered == box.id);
                if (box.id == ControlId::PlayPause) {
                    set_gl_color(active_theme_.text_primary);
                    draw_circle(box.rect.x + box.rect.w * 0.5f, box.rect.y + box.rect.h * 0.5f, box.rect.w * 0.5f, true);
                    draw_icon_gl(box.id, box.rect, active_theme_, hov, snap.is_playing, always_on_top_, capture_.is_muted(), layout_mode_);
                } else if (box.id == ControlId::ModeSpectrum || box.id == ControlId::ModeWave ||
                           box.id == ControlId::ModeOrb || box.id == ControlId::ModeMirror ||
                           box.id == ControlId::ModeSparks || box.id == ControlId::ModeAura) {
                    const bool active_tab =
                        (box.id == ControlId::ModeSpectrum && mode_ == VisualizerMode::SpectrumBars) ||
                        (box.id == ControlId::ModeWave && mode_ == VisualizerMode::Waveform) ||
                        (box.id == ControlId::ModeOrb && mode_ == VisualizerMode::RadialOrb) ||
                        (box.id == ControlId::ModeMirror && mode_ == VisualizerMode::MirrorSpectrum) ||
                        (box.id == ControlId::ModeSparks && mode_ == VisualizerMode::Sparks) ||
                        (box.id == ControlId::ModeAura && mode_ == VisualizerMode::Aura);
                    if (active_tab || hov) {
                        set_gl_color(active_theme_.control, active_tab ? 1.0f : 0.6f);
                        draw_rounded_rect(box.rect, 6.0f, true);
                    }
#if defined(PULSE_HAS_SDL2_TTF)
                    draw_text_gl(font_cap, mode_tab_label(box.id), box.rect,
                                 active_tab ? active_theme_.text_primary : active_theme_.text_secondary, true);
#endif
                } else {
                    if (hov) {
                        set_gl_color(active_theme_.control);
                        draw_rounded_rect(box.rect, 7.0f, true);
                    }
                    draw_icon_gl(box.id, box.rect, active_theme_, hov, snap.is_playing, always_on_top_, capture_.is_muted(), layout_mode_);
                }
            }

#if defined(PULSE_HAS_SDL2_TTF)
            draw_text_gl(font_cap, snap.has_session ? L"MPRIS/Media" : L"Audio Live", layout_.source_badge, active_theme_.text_secondary, true);
            draw_text_gl(font_cap, capture_.device_name(), {layout_.device_pill.x + 8.0f, layout_.device_pill.y, layout_.device_pill.w - 16.0f, layout_.device_pill.h}, active_theme_.text_secondary);
            draw_text_gl(font_title, fmt.primary, layout_.title_rect, active_theme_.text_primary, false, 1.0f, elapsed_);
            draw_text_gl(font_sub, fmt.secondary, layout_.artist_rect, active_theme_.text_secondary, false, 1.0f, elapsed_);
            draw_text_gl(font_cap, pulse::core::format_duration(snap.position_seconds), layout_.time_cur_rect, active_theme_.text_muted);
            draw_text_gl(font_cap, snap.duration_seconds > 0 ? pulse::core::format_duration(snap.duration_seconds) : L"--:--", layout_.time_total_rect, active_theme_.text_muted);
            const int pct = static_cast<int>(std::lround(vol * 100.0f));
            draw_text_gl(font_cap, std::to_wstring(pct) + L"%", layout_.volume_pct_rect, active_theme_.text_muted);
#endif

            if (settings_open_) {
                set_gl_color(active_theme_.surface, 0.98f);
                draw_rounded_rect(layout_.settings_popover, 10.0f, true);
                set_gl_color(active_theme_.border);
                draw_rounded_rect(layout_.settings_popover, 10.0f, false);
                const auto themes = pulse::core::builtin_themes();
                for (const auto& box : layout_.hit_boxes) {
                    if (!layout_.settings_popover.contains(box.rect.x + 1.0f, box.rect.y + 1.0f)) continue;
                    const bool hov = (hovered == box.id);

                    if (box.id == ControlId::SettingsTabAppearance || box.id == ControlId::SettingsTabSystem) {
                        const bool act =
                            (box.id == ControlId::SettingsTabAppearance && settings_tab_ == 0) ||
                            (box.id == ControlId::SettingsTabSystem && settings_tab_ == 1);
                        set_gl_color(active_theme_.control, act ? 1.0f : (hov ? 0.7f : 0.35f));
                        draw_rounded_rect(box.rect, 6.0f, true);
                        set_gl_color(act ? active_theme_.primary : active_theme_.border);
                        draw_rounded_rect(box.rect, 6.0f, false);
#if defined(PULSE_HAS_SDL2_TTF)
                        draw_text_gl(font_cap,
                                     box.id == ControlId::SettingsTabAppearance ? L"Внешний вид" : L"Звук и ПК",
                                     box.rect, act ? active_theme_.text_primary : active_theme_.text_secondary, true);
#endif
                        continue;
                    }

                    const int raw = static_cast<int>(box.id);
                    if (raw >= static_cast<int>(ControlId::Theme0) && raw <= static_cast<int>(ControlId::Theme4)) {
                        const auto idx = static_cast<std::size_t>(raw - static_cast<int>(ControlId::Theme0));
                        if (idx >= themes.size()) continue;
                        const bool act = (idx == theme_index_);
                        set_gl_color(act ? active_theme_.control : active_theme_.canvas);
                        draw_rounded_rect(box.rect, 6.0f, true);
                        set_gl_color(act ? active_theme_.primary : active_theme_.border);
                        draw_rounded_rect(box.rect, 6.0f, false);
#if defined(PULSE_HAS_SDL2_TTF)
                        draw_text_gl(font_cap, themes[idx].name, box.rect, act ? active_theme_.text_primary : active_theme_.text_secondary, true);
#endif
                    } else if (box.id == ControlId::CycleWindowMode || box.id == ControlId::CycleBgOpacity) {
                        set_gl_color(hov ? active_theme_.control : active_theme_.canvas);
                        draw_rounded_rect(box.rect, 6.0f, true);
                        set_gl_color(active_theme_.border);
                        draw_rounded_rect(box.rect, 6.0f, false);
#if defined(PULSE_HAS_SDL2_TTF)
                        const int pct_op = static_cast<int>(std::lround(bg_opacity_ * 100.0f));
                        const std::wstring lbl = (box.id == ControlId::CycleWindowMode)
                            ? std::wstring(layout_mode_label(layout_mode_))
                            : (L"Прозрачность фона: " + std::to_wstring(pct_op) + L"%");
                        draw_text_gl(font_cap, lbl, {box.rect.x + 8.0f, box.rect.y, box.rect.w - 16.0f, box.rect.h}, active_theme_.text_primary);
#endif
                    } else {
                        if (hov) {
                            set_gl_color(active_theme_.control, 0.8f);
                            draw_rounded_rect(box.rect, 6.0f, true);
                        }
                        const bool on = (box.id == ControlId::PinTop) ? always_on_top_ : false;
#if defined(PULSE_HAS_SDL2_TTF)
                        const wchar_t* lbl = L"";
                        switch (box.id) {
                            case ControlId::PinTop:              lbl = L"Поверх всех окон [P]"; break;
                            case ControlId::ToggleVoiceFilter:   lbl = L"Только музыка (Windows)"; break;
                            case ControlId::TogglePlayerVolume:  lbl = L"Громкость плеера (Windows)"; break;
                            case ControlId::ToggleGlobalHotkeys: lbl = L"Глобальные клавиши (Windows)"; break;
                            case ControlId::ToggleClickThrough:  lbl = L"Клик-сквозь (Windows)"; break;
                            case ControlId::ToggleAutostart:     lbl = L"Автозапуск (Windows)"; break;
                            case ControlId::ToggleCloseToTray:   lbl = L"Трей при × (Windows)"; break;
                            default: break;
                        }
                        draw_text_gl(font_cap, lbl, {box.rect.x + 6.0f, box.rect.y, box.rect.w - 40.0f, box.rect.h},
                                     box.id == ControlId::PinTop ? active_theme_.text_primary : active_theme_.text_muted);
#endif
                        const float sw_x = box.rect.right() - 32.0f;
                        const float sw_y = box.rect.y + box.rect.h * 0.5f - 8.0f;
                        set_gl_color(on ? active_theme_.primary : active_theme_.control);
                        draw_rounded_rect({sw_x, sw_y, 28.0f, 16.0f}, 8.0f, true);
                        set_gl_color(on ? active_theme_.background : active_theme_.text_secondary);
                        draw_circle(on ? (sw_x + 20.0f) : (sw_x + 8.0f), sw_y + 8.0f, 5.5f, true);
                    }
                }
            }
        }

        SDL_GL_SwapWindow(win);
    }

    save_settings();

#if defined(PULSE_HAS_SDL2_TTF)
    if (font_title) TTF_CloseFont(font_title);
    if (font_sub) TTF_CloseFont(font_sub);
    if (font_cap) TTF_CloseFont(font_cap);
    TTF_Quit();
#endif
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}

}  // namespace pulse::unix_plat
