#pragma once

#include "core/audio_filter.hpp"
#include "core/ring_buffer.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace pulse::win {

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool is_default = false;
};

class WasapiCapture {
public:
    WasapiCapture() = default;
    ~WasapiCapture();

    WasapiCapture(const WasapiCapture&) = delete;
    WasapiCapture& operator=(const WasapiCapture&) = delete;

    bool start();
    void stop();

    std::size_t drain_samples(std::span<float> out) noexcept;
    std::uint32_t sample_rate() const noexcept {
        return sample_rate_.load(std::memory_order_acquire);
    }
    bool is_capturing() const noexcept {
        return capturing_.load(std::memory_order_acquire);
    }

    std::wstring device_name() const;
    std::wstring last_error() const;
    std::vector<AudioDeviceInfo> output_devices() const;
    std::wstring selected_device_id() const;
    void select_device(std::wstring device_id);

    float master_volume() const noexcept {
        return master_volume_.load(std::memory_order_acquire);
    }
    bool is_muted() const noexcept {
        return muted_.load(std::memory_order_acquire);
    }
    void set_master_volume(float scalar);
    void toggle_mute();

    void update_media_hint(pulse::core::MediaFilterHint hint);
    void set_voice_filter_enabled(bool enabled);
    void set_player_volume_only(bool enabled);
    bool voice_filter_enabled() const noexcept {
        return voice_filter_enabled_.load(std::memory_order_acquire);
    }
    bool player_volume_only() const noexcept {
        return player_volume_only_.load(std::memory_order_acquire);
    }
    bool is_controlling_player_volume() const noexcept {
        return controlling_player_vol_.load(std::memory_order_acquire);
    }
    bool is_voice_suppressed() const noexcept {
        return voice_suppressed_.load(std::memory_order_acquire);
    }
    bool is_process_isolated() const noexcept {
        return process_isolated_.load(std::memory_order_acquire);
    }

    void notify_default_device_changed() noexcept {
        device_dirty_.store(true, std::memory_order_release);
    }

private:
    void capture_thread_main();
    void set_device_name(std::wstring name);
    void set_last_error(std::wstring err);
    void refresh_device_list(void* enumerator_ptr);

    pulse::core::SpscRingBuffer<float, 32768> ring_;
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> device_dirty_{false};
    std::atomic<bool> capturing_{false};
    std::atomic<std::uint32_t> sample_rate_{48000};
    std::atomic<float> master_volume_{0.75f};
    std::atomic<bool> muted_{false};
    std::atomic<bool> voice_filter_enabled_{true};
    std::atomic<bool> player_volume_only_{true};
    std::atomic<bool> controlling_player_vol_{false};
    std::atomic<bool> voice_suppressed_{false};
    std::atomic<bool> process_isolated_{false};

    void* stop_event_ = nullptr;
    std::thread worker_;

    mutable std::mutex meta_mutex_;
    std::wstring device_name_;
    std::wstring last_error_;
    std::wstring selected_device_id_;
    std::vector<AudioDeviceInfo> devices_;
    std::optional<float> pending_volume_;
    bool pending_mute_toggle_ = false;
    bool volume_mode_dirty_ = false;
    std::uint64_t last_local_vol_change_ms_ = 0;

    mutable std::mutex hint_mutex_;
    pulse::core::MediaFilterHint media_hint_{};
};

}  // namespace pulse::win
