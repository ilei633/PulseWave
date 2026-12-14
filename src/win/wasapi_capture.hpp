#pragma once

#include "core/ring_buffer.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <thread>

namespace pulse::win {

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

    void notify_default_device_changed() noexcept {
        device_dirty_.store(true, std::memory_order_release);
    }

private:
    void capture_thread_main();
    void set_device_name(std::wstring name);
    void set_last_error(std::wstring err);

    pulse::core::SpscRingBuffer<float, 32768> ring_;
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> device_dirty_{false};
    std::atomic<bool> capturing_{false};
    std::atomic<std::uint32_t> sample_rate_{48000};
    void* stop_event_ = nullptr;
    std::thread worker_;

    mutable std::mutex meta_mutex_;
    std::wstring device_name_;
    std::wstring last_error_;
};

}  // namespace pulse::win
