#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <span>

namespace pulse::core {

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif

template <typename T, std::size_t Capacity>
class SpscRingBuffer {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "Capacity must be a power of two >= 2");

public:
    static constexpr std::size_t capacity() noexcept { return Capacity; }

    std::size_t push(std::span<const T> items) noexcept {
        const std::size_t t = tail_.load(std::memory_order_relaxed);
        const std::size_t h = head_.load(std::memory_order_acquire);
        const std::size_t free_slots = Capacity - (t - h);
        const std::size_t count = std::min(items.size(), free_slots);
        if (count == 0) {
            return 0;
        }

        const std::size_t start_idx = t & kMask;
        const std::size_t first_part = std::min(count, Capacity - start_idx);
        std::copy_n(items.data(), first_part, buffer_.data() + start_idx);

        const std::size_t second_part = count - first_part;
        if (second_part > 0) {
            std::copy_n(items.data() + first_part, second_part, buffer_.data());
        }

        tail_.store(t + count, std::memory_order_release);
        return count;
    }

    std::size_t pop(std::span<T> out) noexcept {
        const std::size_t h = head_.load(std::memory_order_relaxed);
        const std::size_t t = tail_.load(std::memory_order_acquire);
        const std::size_t avail = t - h;
        const std::size_t count = std::min(out.size(), avail);
        if (count == 0) {
            return 0;
        }

        const std::size_t start_idx = h & kMask;
        const std::size_t first_part = std::min(count, Capacity - start_idx);
        std::copy_n(buffer_.data() + start_idx, first_part, out.data());

        const std::size_t second_part = count - first_part;
        if (second_part > 0) {
            std::copy_n(buffer_.data(), second_part, out.data() + first_part);
        }

        head_.store(h + count, std::memory_order_release);
        return count;
    }

    std::size_t available_read() const noexcept {
        const std::size_t t = tail_.load(std::memory_order_acquire);
        const std::size_t h = head_.load(std::memory_order_acquire);
        return t - h;
    }

    std::size_t available_write() const noexcept {
        return Capacity - available_read();
    }

    void clear() noexcept {
        head_.store(tail_.load(std::memory_order_acquire), std::memory_order_release);
    }

private:
    static constexpr std::size_t kMask = Capacity - 1;
    std::array<T, Capacity> buffer_{};
    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

}  // namespace pulse::core
