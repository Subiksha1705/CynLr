#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

struct Pixel {
    uint8_t a;
    uint8_t b;
};

template <typename T, std::size_t N>
class RingBuffer {
    static_assert((N & (N - 1)) == 0, "RingBuffer size N must be a power of 2");

public:
    RingBuffer() : head_(0), tail_(0) {}

    bool push(const T& item) {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t tail = tail_.load(std::memory_order_acquire);

        if ((head - tail) == N) {
            return false;
        }

        data_[head & kMask] = item;
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    bool pop(T& item) {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);

        if (head == tail) {
            return false;
        }

        item = data_[tail & kMask];
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    bool empty() const {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);
        return head == tail;
    }

    bool full() const {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        return (head - tail) == N;
    }

private:
    static constexpr std::size_t kMask = N - 1;
    std::array<T, N> data_{};

    alignas(64) std::atomic<std::size_t> head_;
    alignas(64) std::atomic<std::size_t> tail_;
};
