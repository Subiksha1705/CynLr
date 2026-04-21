#pragma once

#include "Profiler.hpp"
#include "RingBuffer.hpp"

#include <array>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <thread>
#include <vector>

class FilterBlock {
public:
    static constexpr double FILTER[9] = {
        0.00025177,
        0.008666992,
        0.078025818,
        0.24130249,
        0.343757629,
        0.24130249,
        0.078025818,
        0.008666992,
        0.000125885
    };

    FilterBlock(RingBuffer<Pixel, 64>& buf, double TV, int T_ns, std::size_t expected_outputs = 0)
        : buf_(buf),
          TV_(TV),
          T_ns_(T_ns),
          running_(false),
          processed_count_(0),
          consumed_elements_(0),
          duration_ns_(0),
          compute_ns_(0),
          peak_memory_kb_(0),
          window_{0, 0, 0, 0, 0, 0, 0, 0, 0},
          window_pos_(0),
          inserted_count_(0),
          right_pad_count_(0),
          has_pending_byte_(false),
          pending_byte_(0),
          results_(),
          results_size_(0) {
        if (expected_outputs > 0) {
            results_.resize(expected_outputs, 0);
        } else {
            results_.reserve(1024);
        }
    }

    ~FilterBlock() {
        stop();
        join();
    }

    void start() {
        running_.store(true, std::memory_order_release);
        thread_ = std::thread(&FilterBlock::threadLoop, this);
    }

    void stop() {
        running_.store(false, std::memory_order_release);
    }

    void join() {
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    uint64_t getProcessedCount() const {
        return processed_count_.load(std::memory_order_acquire);
    }

    uint64_t getConsumedElements() const {
        return consumed_elements_.load(std::memory_order_acquire);
    }

    uint64_t getDurationNs() const {
        return duration_ns_.load(std::memory_order_acquire);
    }

    uint64_t getComputeDurationNs() const {
        return compute_ns_.load(std::memory_order_acquire);
    }

    uint64_t getPeakMemoryKb() const {
        return peak_memory_kb_.load(std::memory_order_acquire);
    }

    const std::vector<uint8_t>& getResults() const {
        return results_;
    }

    std::vector<uint8_t> getResultsTrimmed() const {
        if (results_size_ >= results_.size()) {
            return results_;
        }
        return std::vector<uint8_t>(results_.begin(), results_.begin() + static_cast<std::ptrdiff_t>(results_size_));
    }

    void printResults() const {
        const auto output = getResultsTrimmed();
        std::cout << "[Results]";
        for (uint8_t v : output) {
            std::cout << ' ' << static_cast<int>(v);
        }
        std::cout << '\n';
    }

private:
    void threadLoop() {
        const uint64_t start_ns = Profiler::now_ns();
        uint64_t local_compute_ns = 0;
        uint64_t local_peak_kb = Profiler::memory_kb();

        while (running_.load(std::memory_order_acquire) || !buf_.empty() || has_pending_byte_ || right_pad_count_ < 4) {
            const uint64_t t0 = Profiler::now_ns();

            uint8_t elem = 0;
            bool have_elem = false;

            if (has_pending_byte_) {
                elem = pending_byte_;
                has_pending_byte_ = false;
                have_elem = true;
            } else {
                Pixel p{0, 0};
                if (buf_.pop(p)) {
                    elem = p.a;
                    pending_byte_ = p.b;
                    has_pending_byte_ = true;
                    have_elem = true;
                } else if (!running_.load(std::memory_order_acquire) && right_pad_count_ < 4) {
                    elem = 0;
                    ++right_pad_count_;
                    have_elem = true;
                }
            }

            if (have_elem) {
                const uint64_t t_proc = Profiler::now_ns();
                processElement(elem);
                consumed_elements_.fetch_add(1, std::memory_order_relaxed);
                local_compute_ns += Profiler::elapsed_ns(t_proc);
            }

            local_peak_kb = std::max(local_peak_kb, Profiler::memory_kb());
            const uint64_t elapsed = Profiler::elapsed_ns(t0);

            if (elapsed < static_cast<uint64_t>(T_ns_)) {
                std::this_thread::sleep_for(std::chrono::nanoseconds(T_ns_ - elapsed));
            }
        }

        duration_ns_.store(Profiler::elapsed_ns(start_ns), std::memory_order_release);
        compute_ns_.store(local_compute_ns, std::memory_order_release);
        peak_memory_kb_.store(local_peak_kb, std::memory_order_release);
    }

    void processElement(uint8_t value) {
        window_[window_pos_] = static_cast<double>(value);
        window_pos_ = (window_pos_ + 1) % 9;
        ++inserted_count_;

        if (inserted_count_ >= 5) {
            const double filtered = applyFilter();
            const uint8_t out = (filtered >= TV_) ? 1U : 0U;

            if (results_size_ < results_.size()) {
                results_[results_size_] = out;
                ++results_size_;
            } else {
                results_.push_back(out);
                ++results_size_;
            }

            processed_count_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    double applyFilter() const {
        // window_pos_ points to next insertion index (oldest sample).
        double sum = 0.0;
        for (std::size_t i = 0; i < 9; ++i) {
            const std::size_t idx = (window_pos_ + i) % 9;
            sum += window_[idx] * FILTER[i];
        }
        return sum;
    }

private:
    RingBuffer<Pixel, 64>& buf_;
    double TV_;
    int T_ns_;

    std::atomic<bool> running_;
    std::atomic<uint64_t> processed_count_;
    std::atomic<uint64_t> consumed_elements_;
    std::atomic<uint64_t> duration_ns_;
    std::atomic<uint64_t> compute_ns_;
    std::atomic<uint64_t> peak_memory_kb_;

    std::array<double, 9> window_;
    std::size_t window_pos_;
    std::size_t inserted_count_;
    std::size_t right_pad_count_;

    bool has_pending_byte_;
    uint8_t pending_byte_;

    std::vector<uint8_t> results_;
    std::size_t results_size_;
    std::thread thread_;
};

constexpr double FilterBlock::FILTER[9];
