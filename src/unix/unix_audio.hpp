#pragma once

#include "core/ring_buffer.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace pulse::unix_plat {

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool is_default = false;
};

class UnixAudioCapture {
public:
    UnixAudioCapture() = default;
    ~UnixAudioCapture();

    UnixAudioCapture(const UnixAudioCapture&) = delete;
    UnixAudioCapture& operator=(const UnixAudioCapture&) = delete;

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

private:
    void worker_main();
    void refresh_system_volume_and_devices();

    pulse::core::SpscRingBuffer<float, 32768> ring_;
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> capturing_{false};
    std::atomic<std::uint32_t> sample_rate_{48000};
    std::atomic<float> master_volume_{0.75f};
    std::atomic<bool> muted_{false};
    std::thread worker_;

    mutable std::mutex meta_mutex_;
    std::wstring device_name_ = L"System Audio";
    std::wstring selected_device_id_;
    std::vector<AudioDeviceInfo> devices_;
};

}  // namespace pulse::unix_plat
