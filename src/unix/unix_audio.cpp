#include "unix/unix_audio.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#if defined(__linux__) && defined(PULSE_HAS_PULSEAUDIO)
#include <pulse/error.h>
#include <pulse/simple.h>
#endif

namespace pulse::unix_plat {

namespace {

std::wstring utf8_to_wide(const std::string& utf8) {
    // Simple UTF-8 to wide conversion for clean cross-platform labels
    std::wstring out;
    out.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto c = static_cast<unsigned char>(utf8[i]);
        char32_t cp = 0;
        std::size_t extra = 0;
        if (c < 0x80) {
            cp = c;
            extra = 0;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
            cp = c & 0x1F;
            extra = 1;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
            cp = c & 0x0F;
            extra = 2;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
            cp = c & 0x07;
            extra = 3;
        } else {
            ++i;
            continue;
        }
        bool ok = true;
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto cc = static_cast<unsigned char>(utf8[i + k]);
            if ((cc & 0xC0) != 0x80) {
                ok = false;
                break;
            }
            cp = (cp << 6) | (cc & 0x3F);
        }
        i += ok ? (extra + 1) : 1;
        if (ok) {
            out.push_back(static_cast<wchar_t>(cp));
        }
    }
    return out;
}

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

std::string run_cmd_capture(const char* cmd) {
    std::string result;
    FILE* pipe = popen(cmd, "r");
    if (!pipe) return result;
    std::array<char, 256> buf{};
    while (fgets(buf.data(), static_cast<int>(buf.size()), pipe) != nullptr) {
        result += buf.data();
    }
    pclose(pipe);
    return result;
}

void run_cmd_quiet(const std::string& cmd) {
    const int rc = std::system(cmd.c_str());
    (void)rc;
}

}  // namespace

UnixAudioCapture::~UnixAudioCapture() {
    stop();
}

bool UnixAudioCapture::start() {
    if (worker_.joinable()) return true;
    stop_requested_.store(false, std::memory_order_release);
    refresh_system_volume_and_devices();
    worker_ = std::thread(&UnixAudioCapture::worker_main, this);
    return true;
}

void UnixAudioCapture::stop() {
    stop_requested_.store(true, std::memory_order_release);
    if (worker_.joinable()) {
        worker_.join();
    }
    capturing_.store(false, std::memory_order_release);
}

std::size_t UnixAudioCapture::drain_samples(std::span<float> out) noexcept {
    return ring_.pop(out);
}

std::wstring UnixAudioCapture::device_name() const {
    std::lock_guard<std::mutex> lock(meta_mutex_);
    return device_name_;
}

std::vector<AudioDeviceInfo> UnixAudioCapture::output_devices() const {
    std::lock_guard<std::mutex> lock(meta_mutex_);
    return devices_;
}

std::wstring UnixAudioCapture::selected_device_id() const {
    std::lock_guard<std::mutex> lock(meta_mutex_);
    return selected_device_id_;
}

void UnixAudioCapture::select_device(std::wstring device_id) {
    {
        std::lock_guard<std::mutex> lock(meta_mutex_);
        selected_device_id_ = std::move(device_id);
    }
#if defined(__linux__)
    const std::string sink = wide_to_utf8(selected_device_id());
    if (!sink.empty()) {
        run_cmd_quiet("pactl set-default-sink '" + sink + "' >/dev/null 2>&1");
    }
#endif
    refresh_system_volume_and_devices();
}

void UnixAudioCapture::set_master_volume(float scalar) {
    const float clamped = std::clamp(scalar, 0.0f, 1.0f);
    master_volume_.store(clamped, std::memory_order_release);
    const int pct = static_cast<int>(std::lround(clamped * 100.0f));
#if defined(__linux__)
    run_cmd_quiet("pactl set-sink-volume @DEFAULT_SINK@ " + std::to_string(pct) + "% >/dev/null 2>&1");
#elif defined(__APPLE__)
    run_cmd_quiet("osascript -e 'set volume output volume " + std::to_string(pct) + "' >/dev/null 2>&1");
#endif
}

void UnixAudioCapture::toggle_mute() {
    const bool next = !muted_.load(std::memory_order_acquire);
    muted_.store(next, std::memory_order_release);
#if defined(__linux__)
    run_cmd_quiet("pactl set-sink-mute @DEFAULT_SINK@ toggle >/dev/null 2>&1");
#elif defined(__APPLE__)
    run_cmd_quiet(std::string("osascript -e 'set volume ") +
                  (next ? "with output muted'" : "without output muted'") + " >/dev/null 2>&1");
#endif
}

void UnixAudioCapture::refresh_system_volume_and_devices() {
    std::vector<AudioDeviceInfo> list;
    std::wstring active_name = L"System Audio";
#if defined(__linux__)
    list.push_back({L"", L"По умолчанию (PulseAudio/PipeWire)", true});
    const std::string sinks_raw = run_cmd_capture("pactl list short sinks 2>/dev/null");
    std::istringstream iss(sinks_raw);
    std::string line;
    while (std::getline(iss, line)) {
        std::istringstream ls(line);
        std::string idx, name;
        if (ls >> idx >> name) {
            list.push_back({utf8_to_wide(name), utf8_to_wide(name), false});
        }
    }
    const std::string def_sink = run_cmd_capture("pactl get-default-sink 2>/dev/null");
    if (!def_sink.empty()) {
        std::string trimmed = def_sink;
        while (!trimmed.empty() && (trimmed.back() == '\n' || trimmed.back() == '\r')) trimmed.pop_back();
        if (!trimmed.empty()) active_name = utf8_to_wide(trimmed);
    }
    const std::string vol_out = run_cmd_capture("pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null");
    const auto pct_pos = vol_out.find('%');
    if (pct_pos != std::string::npos) {
        std::size_t start = pct_pos;
        while (start > 0 && std::isdigit(static_cast<unsigned char>(vol_out[start - 1]))) {
            --start;
        }
        if (start < pct_pos) {
            const int pct = std::atoi(vol_out.substr(start, pct_pos - start).c_str());
            master_volume_.store(std::clamp(static_cast<float>(pct) / 100.0f, 0.0f, 1.0f),
                                 std::memory_order_release);
        }
    }
    const std::string mute_out = run_cmd_capture("pactl get-sink-mute @DEFAULT_SINK@ 2>/dev/null");
    muted_.store(mute_out.find("yes") != std::string::npos, std::memory_order_release);
#elif defined(__APPLE__)
    list.push_back({L"", L"System Output (CoreAudio)", true});
    active_name = L"CoreAudio Output";
    const std::string vol_out = run_cmd_capture("osascript -e 'output volume of (get volume settings)' 2>/dev/null");
    if (!vol_out.empty()) {
        const int pct = std::atoi(vol_out.c_str());
        master_volume_.store(std::clamp(static_cast<float>(pct) / 100.0f, 0.0f, 1.0f),
                             std::memory_order_release);
    }
    const std::string mute_out = run_cmd_capture("osascript -e 'output muted of (get volume settings)' 2>/dev/null");
    muted_.store(mute_out.find("true") != std::string::npos, std::memory_order_release);
#endif
    std::lock_guard<std::mutex> lock(meta_mutex_);
    devices_ = std::move(list);
    device_name_ = std::move(active_name);
}

void UnixAudioCapture::worker_main() {
#if defined(__linux__) && defined(PULSE_HAS_PULSEAUDIO)
    pa_sample_spec spec{};
    spec.format = PA_SAMPLE_FLOAT32LE;
    spec.rate = 48000;
    spec.channels = 1;

    pa_buffer_attr attr{};
    attr.maxlength = static_cast<uint32_t>(-1);
    attr.fragsize = 512 * sizeof(float);

    int err = 0;
    pa_simple* pa = pa_simple_new(
        nullptr,
        "PulseWave",
        PA_STREAM_RECORD,
        "@DEFAULT_MONITOR@",
        "System Audio Loopback",
        &spec,
        nullptr,
        &attr,
        &err);

    if (pa) {
        sample_rate_.store(48000, std::memory_order_release);
        capturing_.store(true, std::memory_order_release);
        std::array<float, 512> buf{};
        while (!stop_requested_.load(std::memory_order_acquire)) {
            if (pa_simple_read(pa, buf.data(), buf.size() * sizeof(float), &err) < 0) {
                break;
            }
            ring_.push(buf);
        }
        pa_simple_free(pa);
        capturing_.store(false, std::memory_order_release);
        return;
    }
#endif
    // Fallback loop when PulseAudio monitor is unavailable (e.g. headless CI or macOS without loopback tap)
    capturing_.store(false, std::memory_order_release);
    while (!stop_requested_.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

}  // namespace pulse::unix_plat
