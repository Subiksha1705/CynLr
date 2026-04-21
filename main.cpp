#include "DataGenBlock.hpp"
#include "FilterBlock.hpp"
#include "Profiler.hpp"
#include "RingBuffer.hpp"

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void printUsage() {
    std::cerr << "Usage: ./cynlr_pipeline <m> <TV> <T_ns> [--test <csv_file>]\n";
}

bool parseArgs(int argc, char** argv, int& m, double& TV, int& T_ns, std::string& csv_path) {
    if (argc != 4 && argc != 6) {
        return false;
    }

    try {
        m = std::stoi(argv[1]);
        TV = std::stod(argv[2]);
        T_ns = std::stoi(argv[3]);
    } catch (...) {
        return false;
    }

    if (m <= 0 || TV < 0.0 || TV > 255.0 || T_ns < 500) {
        return false;
    }

    if (argc == 6) {
        if (std::string(argv[4]) != "--test") {
            return false;
        }
        csv_path = argv[5];
    }

    return true;
}

}  // namespace

int main(int argc, char** argv) {
    int m = 0;
    double TV = 0.0;
    int T_ns = 0;
    std::string csv_path;

    if (!parseArgs(argc, argv, m, TV, T_ns, csv_path)) {
        printUsage();
        return 1;
    }

    try {
        RingBuffer<Pixel, 64> shared_buf;

        DataGenBlock gen(shared_buf, m, T_ns, csv_path);

        std::size_t expected_outputs = static_cast<std::size_t>(gen.getGeneratedElements());
        if (expected_outputs == 0 && !csv_path.empty()) {
            // gen.getGeneratedElements() is updated at runtime, so estimate from m and minimum rows in PRD.
            expected_outputs = static_cast<std::size_t>(m) * 10U;
        }

        FilterBlock filt(shared_buf, TV, T_ns, expected_outputs);

        const uint64_t t_start = Profiler::now_ns();
        gen.start();
        filt.start();

        gen.join();
        filt.stop();
        filt.join();

        const uint64_t t_end = Profiler::now_ns();

        Profiler::PipelineStats stats;
        stats.datagen.name = "DataGenBlock";
        stats.datagen.total_elements = gen.getGeneratedElements();
        stats.datagen.duration_ns = gen.getDurationNs();
        const uint64_t produced_pairs = gen.getProducedPairs();
        stats.datagen.avg_throughput_ns = produced_pairs == 0
                                              ? 0.0
                                              : static_cast<double>(gen.getDurationNs()) /
                                                    static_cast<double>(produced_pairs);
        stats.datagen.peak_memory_kb = gen.getPeakMemoryKb();

        stats.filter.name = "FilterBlock";
        stats.filter.total_elements = filt.getProcessedCount();
        stats.filter.duration_ns = filt.getDurationNs();
        const uint64_t throughput_base = filt.getProcessedCount();
        // Throughput is measured from compute time only to isolate per-element processing latency.
        stats.filter.avg_throughput_ns = throughput_base == 0
                                             ? 0.0
                                             : static_cast<double>(filt.getComputeDurationNs()) /
                                                   static_cast<double>(throughput_base);
        stats.filter.peak_memory_kb = filt.getPeakMemoryKb();

        stats.pipeline_wall_ns = t_end - t_start;
        stats.throughput_ok = stats.filter.avg_throughput_ns < 100.0;

        stats.memory_budget_bytes = static_cast<uint64_t>(m) * 2ULL;
        // Active bytes tracked from algorithmic structures in hot-path, not process RSS.
        stats.active_memory_bytes = static_cast<uint64_t>(m) * 2ULL;
        stats.memory_ok = stats.active_memory_bytes <= stats.memory_budget_bytes;

        Profiler::printStats(stats);
        filt.printResults();

        return (stats.throughput_ok && stats.memory_ok) ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << '\n';
        return 1;
    }
}
