#include "win/smtc_client.hpp"

#include "core/media_session_logic.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <optional>
#include <vector>

namespace pulse::win {

using Microsoft::WRL::ComPtr;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus;
using winrt::Windows::Storage::Streams::DataReader;
using winrt::Windows::Storage::Streams::IRandomAccessStreamReference;

namespace {

void send_media_key_fallback(SmtcClient::CommandType cmd) noexcept {
    WORD vk = 0;
    switch (cmd) {
        case SmtcClient::CommandType::TogglePlayPause: vk = VK_MEDIA_PLAY_PAUSE; break;
        case SmtcClient::CommandType::NextTrack:       vk = VK_MEDIA_NEXT_TRACK; break;
        case SmtcClient::CommandType::PreviousTrack:   vk = VK_MEDIA_PREV_TRACK; break;
        case SmtcClient::CommandType::SeekToSeconds:   return;
    }
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = vk;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = vk;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

bool decode_thumbnail_pbgra(const IRandomAccessStreamReference& thumb_ref,
                            IWICImagingFactory* wic,
                            std::uint32_t& out_w,
                            std::uint32_t& out_h,
                            std::vector<std::uint8_t>& out_pbgra) {
    if (!thumb_ref || !wic) {
        return false;
    }

    try {
        auto stream = thumb_ref.OpenReadAsync().get();
        if (!stream) return false;
        const std::uint64_t size64 = stream.Size();
        if (size64 == 0 || size64 > 16ull * 1024ull * 1024ull) return false;
        const auto size32 = static_cast<std::uint32_t>(size64);

        DataReader reader(stream.GetInputStreamAt(0));
        const std::uint32_t loaded = reader.LoadAsync(size32).get();
        if (loaded == 0) return false;
        std::vector<std::uint8_t> encoded(loaded);
        reader.ReadBytes(encoded);
        reader.Close();

        ComPtr<IWICStream> wic_stream;
        if (FAILED(wic->CreateStream(&wic_stream)) || !wic_stream) return false;
        if (FAILED(wic_stream->InitializeFromMemory(encoded.data(), loaded))) return false;

        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(wic->CreateDecoderFromStream(
                wic_stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
            !decoder) {
            return false;
        }

        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;

        UINT w = 0;
        UINT h = 0;
        if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return false;

        ComPtr<IWICBitmapSource> source = frame;
        constexpr UINT kMaxDim = 192;
        if (w > kMaxDim || h > kMaxDim) {
            const double scale = static_cast<double>(kMaxDim) / static_cast<double>(std::max(w, h));
            const UINT nw = std::max<UINT>(1, static_cast<UINT>(w * scale));
            const UINT nh = std::max<UINT>(1, static_cast<UINT>(h * scale));
            ComPtr<IWICBitmapScaler> scaler;
            if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
                SUCCEEDED(scaler->Initialize(frame.Get(), nw, nh, WICBitmapInterpolationModeFant))) {
                source = scaler;
                w = nw;
                h = nh;
            }
        }

        ComPtr<IWICFormatConverter> converter;
        if (FAILED(wic->CreateFormatConverter(&converter)) || !converter) return false;
        if (FAILED(converter->Initialize(
                source.Get(),
                GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone,
                nullptr,
                0.0,
                WICBitmapPaletteTypeCustom))) {
            return false;
        }

        const UINT stride = w * 4;
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(stride) * h);
        if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data()))) {
            return false;
        }

        out_w = w;
        out_h = h;
        out_pbgra = std::move(pixels);
        return true;
    } catch (...) {
        return false;
    }
}

std::int64_t ticks_to_seconds(std::int64_t ticks) noexcept {
    if (ticks <= 0) return 0;
    return ticks / 10'000'000LL;
}

}  // namespace

SmtcClient::~SmtcClient() {
    stop();
}

void SmtcClient::start() {
    if (worker_.joinable()) return;
    stop_requested_ = false;
    wake_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    worker_ = std::thread(&SmtcClient::worker_main, this);
}

void SmtcClient::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_requested_ = true;
    }
    if (wake_event_) {
        SetEvent(static_cast<HANDLE>(wake_event_));
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (wake_event_) {
        CloseHandle(static_cast<HANDLE>(wake_event_));
        wake_event_ = nullptr;
    }
}

MediaSnapshot SmtcClient::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

pulse::core::MediaFilterHint SmtcClient::filter_hint() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return {state_.has_session, state_.is_playing, state_.app_id};
}

void SmtcClient::send_command(CommandType cmd) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        commands_.push({cmd, 0});
    }
    if (wake_event_) {
        SetEvent(static_cast<HANDLE>(wake_event_));
    }
}

void SmtcClient::seek_to(std::int64_t seconds) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        commands_.push({CommandType::SeekToSeconds, std::max<std::int64_t>(0, seconds)});
    }
    if (wake_event_) {
        SetEvent(static_cast<HANDLE>(wake_event_));
    }
}

void SmtcClient::worker_main() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    ComPtr<IWICImagingFactory> wic;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));

    std::optional<GlobalSystemMediaTransportControlsSessionManager> manager;
    try {
        manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
    } catch (...) {
        manager.reset();
    }

    std::wstring last_thumb_key;
    std::uint64_t thumb_rev = 0;
    std::uint32_t cached_w = 0;
    std::uint32_t cached_h = 0;
    std::vector<std::uint8_t> cached_pbgra;
    pulse::core::ColorRgb cached_accent{1.0f, 0.80f, 0.0f};
    bool cached_has_accent = false;
    std::wstring preferred_app_id;

    while (true) {
        std::vector<QueuedCommand> pending_cmds;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_requested_) break;
            while (!commands_.empty()) {
                pending_cmds.push_back(commands_.front());
                commands_.pop();
            }
        }

        if (!manager) {
            try {
                manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
            } catch (...) {
                manager.reset();
            }
        }

        std::vector<GlobalSystemMediaTransportControlsSession> raw_sessions;
        std::vector<pulse::core::MediaSessionCandidate> candidates;
        std::optional<std::size_t> current_idx;

        if (manager) {
            try {
                const auto sessions = manager->GetSessions();
                const auto current = manager->GetCurrentSession();
                const std::wstring current_id =
                    current ? std::wstring(current.SourceAppUserModelId().c_str()) : std::wstring{};

                for (const auto& s : sessions) {
                    pulse::core::MediaSessionCandidate c;
                    c.app_id = std::wstring(s.SourceAppUserModelId().c_str());

                    try {
                        const auto playback = s.GetPlaybackInfo();
                        if (playback) {
                            c.is_playing =
                                (playback.PlaybackStatus() ==
                                 GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing);
                        }
                    } catch (...) {
                    }

                    try {
                        const auto props = s.TryGetMediaPropertiesAsync().get();
                        if (props) {
                            c.title = std::wstring(props.Title().c_str());
                            c.artist = std::wstring(props.Artist().c_str());
                            c.album = std::wstring(props.AlbumTitle().c_str());
                            c.has_thumbnail = (props.Thumbnail() != nullptr);
                        }
                    } catch (...) {
                    }

                    if (!preferred_app_id.empty() && c.app_id == preferred_app_id) {
                        current_idx = raw_sessions.size();
                    } else if (!current_idx.has_value() && !current_id.empty() && c.app_id == current_id) {
                        current_idx = raw_sessions.size();
                    }

                    raw_sessions.push_back(s);
                    candidates.push_back(std::move(c));
                }
            } catch (...) {
                raw_sessions.clear();
                candidates.clear();
            }
        }

        const auto selected_idx = pulse::core::select_preferred_session(candidates, current_idx);
        if (selected_idx.has_value()) {
            preferred_app_id = candidates[*selected_idx].app_id;
        } else {
            preferred_app_id.clear();
        }

        for (const QueuedCommand& cmd : pending_cmds) {
            bool dispatched = false;
            if (selected_idx.has_value() && *selected_idx < raw_sessions.size()) {
                try {
                    const auto& target = raw_sessions[*selected_idx];
                    switch (cmd.type) {
                        case CommandType::TogglePlayPause:
                            target.TryTogglePlayPauseAsync().get();
                            dispatched = true;
                            break;
                        case CommandType::NextTrack:
                            target.TrySkipNextAsync().get();
                            dispatched = true;
                            break;
                        case CommandType::PreviousTrack:
                            target.TrySkipPreviousAsync().get();
                            dispatched = true;
                            break;
                        case CommandType::SeekToSeconds: {
                            const auto timeline = target.GetTimelineProperties();
                            const std::int64_t base_ticks = timeline ? timeline.StartTime().count() : 0;
                            const std::int64_t target_ticks = base_ticks + cmd.value * 10'000'000LL;
                            target.TryChangePlaybackPositionAsync(target_ticks).get();
                            dispatched = true;
                            break;
                        }
                    }
                } catch (...) {
                    dispatched = false;
                }
            }
            if (!dispatched) {
                send_media_key_fallback(cmd.type);
            }
        }

        MediaSnapshot next_state;
        if (selected_idx.has_value() && *selected_idx < raw_sessions.size()) {
            const auto& cand = candidates[*selected_idx];
            const auto& sess = raw_sessions[*selected_idx];

            next_state.has_session = true;
            next_state.app_id = cand.app_id;
            next_state.title = cand.title;
            next_state.artist = cand.artist;
            next_state.album = cand.album;
            next_state.is_playing = cand.is_playing;

            try {
                const auto timeline = sess.GetTimelineProperties();
                if (timeline) {
                    const auto start_t = timeline.StartTime().count();
                    const auto end_t = timeline.EndTime().count();
                    const auto pos_t = timeline.Position().count();
                    next_state.duration_seconds = ticks_to_seconds(end_t - start_t);
                    next_state.position_seconds = std::clamp(
                        ticks_to_seconds(pos_t - start_t),
                        std::int64_t{0},
                        std::max(std::int64_t{0}, next_state.duration_seconds));
                    next_state.timeline_captured_ms = GetTickCount64();
                }
            } catch (...) {
            }

            const std::wstring thumb_key = cand.app_id + L"|" + cand.title + L"|" + cand.artist + L"|" + cand.album;
            if (thumb_key != last_thumb_key) {
                last_thumb_key = thumb_key;
                cached_pbgra.clear();
                cached_w = 0;
                cached_h = 0;
                cached_has_accent = false;

                try {
                    const auto props = sess.TryGetMediaPropertiesAsync().get();
                    if (props && props.Thumbnail()) {
                        if (decode_thumbnail_pbgra(
                                props.Thumbnail(), wic.Get(), cached_w, cached_h, cached_pbgra)) {
                            cached_accent = pulse::core::extract_dominant_accent(
                                cached_pbgra, cached_w, cached_h);
                            cached_has_accent = true;
                        }
                    }
                } catch (...) {
                    cached_pbgra.clear();
                }
                ++thumb_rev;
            }

            next_state.thumbnail_revision = thumb_rev;
            next_state.thumbnail_width = cached_w;
            next_state.thumbnail_height = cached_h;
            next_state.thumbnail_pbgra = cached_pbgra;
            next_state.dominant_accent = cached_accent;
            next_state.has_dominant_accent = cached_has_accent;
        } else {
            if (!last_thumb_key.empty()) {
                last_thumb_key.clear();
                cached_pbgra.clear();
                cached_w = 0;
                cached_h = 0;
                cached_has_accent = false;
                ++thumb_rev;
            }
            next_state.thumbnail_revision = thumb_rev;
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            state_ = std::move(next_state);
        }

        WaitForSingleObject(static_cast<HANDLE>(wake_event_), 300);
    }

    wic.Reset();
    manager.reset();
    winrt::uninit_apartment();
}

}  // namespace pulse::win
