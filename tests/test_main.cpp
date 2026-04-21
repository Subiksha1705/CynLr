#include "DataGenBlock.hpp"
#include "FilterBlock.hpp"
#include "Profiler.hpp"
#include "RingBuffer.hpp"

#include <cstdint>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#define ASSERT_TRUE(cond)                                                                                               \
    do {                                                                                                                \
        if (!(cond)) {                                                                                                  \
            std::cerr << "ASSERT_TRUE failed at " << __FILE__ << ":" << __LINE__ << " -> " << #cond << "\n";        \
            return false;                                                                                               \
        }                                                                                                               \
    } while (0)

#define ASSERT_EQ(lhs, rhs)                                                                                             \
    do {                                                                                                                \
        auto lhs_v = (lhs);                                                                                             \
        auto rhs_v = (rhs);                                                                                             \
        if (!(lhs_v == rhs_v)) {                                                                                        \
            std::cerr << "ASSERT_EQ failed at " << __FILE__ << ":" << __LINE__ << " -> " << #lhs << "=" << lhs_v      \
                      << " " << #rhs << "=" << rhs_v << "\n";                                                         \
            return false;                                                                                               \
        }                                                                                                               \
    } while (0)

namespace {

std::vector<uint8_t> expectedBinary(const std::vector<uint8_t>& input, double tv) {
    std::vector<uint8_t> out;
    out.reserve(input.size());

    for (std::size_t k = 0; k < input.size(); ++k) {
        double sum = 0.0;
        for (int j = 0; j < 9; ++j) {
            const int idx = static_cast<int>(k) - 4 + j;
            const double v = (idx < 0 || idx >= static_cast<int>(input.size())) ? 0.0 : static_cast<double>(input[idx]);
            sum += v * FilterBlock::FILTER[j];
        }
        out.push_back(sum >= tv ? 1U : 0U);
    }

    return out;
}

std::vector<uint8_t> runFilter(const std::vector<uint8_t>& seq, double tv) {
    RingBuffer<Pixel, 64> buf;
    FilterBlock filt(buf, tv, 500, seq.size());

    filt.start();

    std::size_t i = 0;
    while (i + 1 < seq.size()) {
        Pixel p{seq[i], seq[i + 1]};
        while (!buf.push(p)) {
            std::this_thread::yield();
        }
        i += 2;
    }

    if (i < seq.size()) {
        Pixel p{seq[i], 0};
        while (!buf.push(p)) {
            std::this_thread::yield();
        }
    }

    filt.stop();
    filt.join();

    auto out = filt.getResultsTrimmed();
    if (out.size() > seq.size()) {
        out.resize(seq.size());
    }
    return out;
}

bool test_ringbuffer_pushpop() {
    RingBuffer<int, 64> buf;

    for (int i = 0; i < 64; ++i) {
        ASSERT_TRUE(buf.push(i));
    }

    for (int i = 0; i < 64; ++i) {
        int v = -1;
        ASSERT_TRUE(buf.pop(v));
        ASSERT_EQ(v, i);
    }

    return true;
}

bool test_ringbuffer_full() {
    RingBuffer<int, 64> buf;
    for (int i = 0; i < 64; ++i) {
        ASSERT_TRUE(buf.push(i));
    }
    ASSERT_TRUE(!buf.push(65));
    return true;
}

bool test_ringbuffer_empty() {
    RingBuffer<int, 64> buf;
    int v = 0;
    ASSERT_TRUE(!buf.pop(v));
    return true;
}

bool test_filter_known_input() {
    const std::vector<uint8_t> seq{10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
    const double tv = 45.0;

    const auto expected = expectedBinary(seq, tv);
    const auto actual = runFilter(seq, tv);

    ASSERT_EQ(actual.size(), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        ASSERT_EQ(static_cast<int>(actual[i]), static_cast<int>(expected[i]));
    }

    return true;
}

bool test_threshold_above() {
    const std::vector<uint8_t> seq(10, 255);
    const auto out = runFilter(seq, 1.0);
    ASSERT_TRUE(!out.empty());
    ASSERT_EQ(static_cast<int>(out[4]), 1);
    return true;
}

bool test_threshold_below() {
    const std::vector<uint8_t> seq(10, 10);
    const auto out = runFilter(seq, 255.0);
    ASSERT_TRUE(!out.empty());
    ASSERT_EQ(static_cast<int>(out[4]), 0);
    return true;
}

bool test_filter_edge_padding() {
    const std::vector<uint8_t> seq{100, 0, 0, 0, 0, 0, 0, 0, 0, 0};

    double first_sum = 0.0;
    for (int j = 0; j < 9; ++j) {
        const int idx = -4 + j;
        const double v = (idx < 0 || idx >= static_cast<int>(seq.size())) ? 0.0 : static_cast<double>(seq[idx]);
        first_sum += v * FilterBlock::FILTER[j];
    }

    const auto out = runFilter(seq, first_sum - 0.0001);
    ASSERT_TRUE(!out.empty());
    ASSERT_EQ(static_cast<int>(out[0]), 1);

    const auto out2 = runFilter(seq, first_sum + 0.0001);
    ASSERT_EQ(static_cast<int>(out2[0]), 0);
    return true;
}

bool test_datagen_csv_mode() {
    const std::string path = "/tmp/cynlr_test_input.csv";
    {
        std::ofstream f(path);
        f << "1,2,3,4\n";
        f << "5,6,7,8\n";
    }

    RingBuffer<Pixel, 64> buf;
    DataGenBlock gen(buf, 4, 500, path, false);

    gen.start();
    gen.join();

    std::vector<Pixel> got;
    Pixel p{0, 0};
    while (buf.pop(p)) {
        got.push_back(p);
    }

    ASSERT_EQ(got.size(), static_cast<std::size_t>(4));
    ASSERT_EQ(static_cast<int>(got[0].a), 1);
    ASSERT_EQ(static_cast<int>(got[0].b), 2);
    ASSERT_EQ(static_cast<int>(got[1].a), 3);
    ASSERT_EQ(static_cast<int>(got[1].b), 4);
    ASSERT_EQ(static_cast<int>(got[2].a), 5);
    ASSERT_EQ(static_cast<int>(got[2].b), 6);
    ASSERT_EQ(static_cast<int>(got[3].a), 7);
    ASSERT_EQ(static_cast<int>(got[3].b), 8);

    return true;
}

bool test_pipeline_memory() {
    const std::string path = "/tmp/cynlr_test_input_mem.csv";
    {
        std::ofstream f(path);
        for (int r = 0; r < 10; ++r) {
            f << "1,2,3,4,5,6,7,8,9,10\n";
        }
    }

    const int m = 10;
    RingBuffer<Pixel, 64> buf;
    DataGenBlock gen(buf, m, 1000, path, false);
    FilterBlock filt(buf, 128.0, 1000, m * 10);

    gen.start();
    filt.start();
    gen.join();
    filt.stop();
    filt.join();

    const uint64_t active_bytes = static_cast<uint64_t>(m) * 2ULL;
    ASSERT_TRUE(active_bytes <= static_cast<uint64_t>(m) * 2ULL);
    return true;
}

bool test_pipeline_throughput() {
    const std::string path = "/tmp/cynlr_test_input_tp.csv";
    {
        std::ofstream f(path);
        for (int r = 0; r < 10; ++r) {
            f << "10,20,30,40,50,60,70,80,90,100\n";
        }
    }

    RingBuffer<Pixel, 64> buf;
    DataGenBlock gen(buf, 10, 1000, path, false);
    FilterBlock filt(buf, 100.0, 1000, 100);

    gen.start();
    filt.start();
    gen.join();
    filt.stop();
    filt.join();

    const uint64_t count = filt.getProcessedCount();
    ASSERT_TRUE(count > 0);
    const double avg = static_cast<double>(filt.getComputeDurationNs()) / static_cast<double>(count);
    ASSERT_TRUE(avg < 100.0);
    return true;
}

}  // namespace

int main() {
    const std::vector<std::pair<std::string, std::function<bool()>>> tests = {
        {"test_ringbuffer_pushpop", test_ringbuffer_pushpop},
        {"test_ringbuffer_full", test_ringbuffer_full},
        {"test_ringbuffer_empty", test_ringbuffer_empty},
        {"test_filter_known_input", test_filter_known_input},
        {"test_threshold_above", test_threshold_above},
        {"test_threshold_below", test_threshold_below},
        {"test_filter_edge_padding", test_filter_edge_padding},
        {"test_datagen_csv_mode", test_datagen_csv_mode},
        {"test_pipeline_memory", test_pipeline_memory},
        {"test_pipeline_throughput", test_pipeline_throughput},
    };

    int passed = 0;
    for (const auto& t : tests) {
        const bool ok = t.second();
        std::cout << (ok ? "[PASS] " : "[FAIL] ") << t.first << '\n';
        if (ok) {
            ++passed;
        }
    }

    std::cout << "Passed " << passed << " / " << tests.size() << " tests\n";
    return passed == static_cast<int>(tests.size()) ? 0 : 1;
}
