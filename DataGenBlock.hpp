#pragma once

#include "Profiler.hpp"
#include "RingBuffer.hpp"

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

class DataGenBlock {
public:
    DataGenBlock(RingBuffer<Pixel, 64>& buf, int m, int T_ns, const std::string& csv = "", bool wrap_csv = false)
        : buf_(buf),
          m_(m),
          T_ns_(T_ns),
          csv_path_(csv),
          wrap_csv_(wrap_csv),
          running_(false),
          done_(false),
          produced_pairs_(0),
          generated_elements_(0),
          rows_generated_(0),
          duration_ns_(0),
          compute_ns_(0),
          peak_memory_kb_(0),
          rng_(std::random_device{}()),
          dist_(0, 255),
          csv_row_(0),
          csv_col_(0),
          target_elements_(0) {
        if (m_ <= 0) {
            throw std::invalid_argument("m must be > 0");
        }
        if (T_ns_ < 1) {
            throw std::invalid_argument("T_ns must be >= 1");
        }

        if (!csv_path_.empty()) {
            loadCSV();
            target_elements_ = static_cast<std::size_t>(csv_data_.size()) * static_cast<std::size_t>(m_);
        } else {
            // In random mode we synthesize 10 rows by default for finite execution.
            target_elements_ = static_cast<std::size_t>(m_) * 10U;
        }
    }

    ~DataGenBlock() {
        stop();
        join();
    }

    void start() {
        running_.store(true, std::memory_order_release);
        done_.store(false, std::memory_order_release);
        thread_ = std::thread(&DataGenBlock::threadLoop, this);
    }

    void stop() {
        running_.store(false, std::memory_order_release);
    }

    void join() {
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    bool isDone() const {
        return done_.load(std::memory_order_acquire);
    }

    uint64_t getProducedPairs() const {
        return produced_pairs_.load(std::memory_order_acquire);
    }

    uint64_t getGeneratedElements() const {
        return generated_elements_.load(std::memory_order_acquire);
    }

    uint64_t getRowsGenerated() const {
        return rows_generated_.load(std::memory_order_acquire);
    }

    uint64_t getDurationNs() const {
        return duration_ns_.load(std::memory_order_acquire);
    }

    uint64_t getComputeNs() const {
        return compute_ns_.load(std::memory_order_acquire);
    }

    uint64_t getPeakMemoryKb() const {
        return peak_memory_kb_.load(std::memory_order_acquire);
    }

private:
    void threadLoop() {
        const uint64_t start_ns = Profiler::now_ns();
        uint64_t local_compute_ns = 0;
        uint64_t local_peak_kb = Profiler::memory_kb();

        while (running_.load(std::memory_order_acquire)) {
            const uint64_t t0 = Profiler::now_ns();

            if (generated_elements_.load(std::memory_order_relaxed) >= target_elements_) {
                done_.store(true, std::memory_order_release);
                running_.store(false, std::memory_order_release);
                break;
            }

            Pixel p{0, 0};
            bool has_data = true;

            if (csv_path_.empty()) {
                generateRandom(p);
            } else {
                has_data = generateFromCSV(p);
            }

            if (!has_data) {
                done_.store(true, std::memory_order_release);
                running_.store(false, std::memory_order_release);
                break;
            }

            while (running_.load(std::memory_order_acquire) && !buf_.push(p)) {
                std::this_thread::yield();
            }

            if (!running_.load(std::memory_order_acquire)) {
                break;
            }

            produced_pairs_.fetch_add(1, std::memory_order_relaxed);
            generated_elements_.fetch_add(2, std::memory_order_relaxed);

            local_peak_kb = std::max(local_peak_kb, Profiler::memory_kb());

            const uint64_t elapsed = Profiler::elapsed_ns(t0);
            local_compute_ns += elapsed;

            if (elapsed < static_cast<uint64_t>(T_ns_)) {
                std::this_thread::sleep_for(std::chrono::nanoseconds(T_ns_ - elapsed));
            }
        }

        done_.store(true, std::memory_order_release);
        duration_ns_.store(Profiler::elapsed_ns(start_ns), std::memory_order_release);
        compute_ns_.store(local_compute_ns, std::memory_order_release);
        peak_memory_kb_.store(local_peak_kb, std::memory_order_release);
    }

    void generateRandom(Pixel& p) {
        p.a = static_cast<uint8_t>(dist_(rng_));
        p.b = static_cast<uint8_t>(dist_(rng_));

        const uint64_t elems = generated_elements_.load(std::memory_order_relaxed);
        if ((elems / static_cast<uint64_t>(m_)) != ((elems + 2) / static_cast<uint64_t>(m_))) {
            rows_generated_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    bool generateFromCSV(Pixel& p) {
        if (csv_data_.empty()) {
            return false;
        }

        if (csv_row_ >= csv_data_.size()) {
            if (!wrap_csv_) {
                return false;
            }
            csv_row_ = 0;
            csv_col_ = 0;
        }

        const auto& row = csv_data_[csv_row_];
        if (csv_col_ >= row.size()) {
            csv_col_ = 0;
            ++csv_row_;
            rows_generated_.fetch_add(1, std::memory_order_relaxed);
            return generateFromCSV(p);
        }

        p.a = row[csv_col_++];
        if (csv_col_ < row.size()) {
            p.b = row[csv_col_++];
        } else {
            p.b = 0;
        }

        if (csv_col_ >= row.size()) {
            csv_col_ = 0;
            ++csv_row_;
            rows_generated_.fetch_add(1, std::memory_order_relaxed);
        }

        return true;
    }

    void loadCSV() {
        std::ifstream file(csv_path_);
        if (!file.is_open()) {
            throw std::runtime_error("Unable to open CSV file: " + csv_path_);
        }

        std::string line;
        while (std::getline(file, line)) {
            if (line.empty()) {
                continue;
            }

            std::vector<uint8_t> row;
            row.reserve(static_cast<std::size_t>(m_));

            std::stringstream ss(line);
            std::string token;
            while (std::getline(ss, token, ',')) {
                int value = -1;
                try {
                    value = std::stoi(token);
                } catch (...) {
                    throw std::runtime_error("Invalid CSV value: " + token);
                }

                if (value < 0 || value > 255) {
                    throw std::runtime_error("CSV value out of uint8 range: " + token);
                }
                row.push_back(static_cast<uint8_t>(value));
            }

            if (static_cast<int>(row.size()) != m_) {
                throw std::runtime_error("CSV row width mismatch, expected m=" + std::to_string(m_));
            }

            csv_data_.push_back(std::move(row));
        }

        if (csv_data_.empty()) {
            throw std::runtime_error("CSV is empty");
        }
    }

private:
    RingBuffer<Pixel, 64>& buf_;
    int m_;
    int T_ns_;
    std::string csv_path_;
    bool wrap_csv_;

    std::atomic<bool> running_;
    std::atomic<bool> done_;

    std::atomic<uint64_t> produced_pairs_;
    std::atomic<uint64_t> generated_elements_;
    std::atomic<uint64_t> rows_generated_;
    std::atomic<uint64_t> duration_ns_;
    std::atomic<uint64_t> compute_ns_;
    std::atomic<uint64_t> peak_memory_kb_;

    std::thread thread_;

    std::mt19937 rng_;
    std::uniform_int_distribution<int> dist_;

    std::vector<std::vector<uint8_t>> csv_data_;
    std::size_t csv_row_;
    std::size_t csv_col_;
    std::size_t target_elements_;
};
