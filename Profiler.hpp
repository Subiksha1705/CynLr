#pragma once

#include <chrono>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

#if defined(__APPLE__) || defined(__linux__)
#include <sys/resource.h>
#endif

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#endif

namespace Profiler {

inline uint64_t now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::high_resolution_clock::now().time_since_epoch())
                                     .count());
}

inline uint64_t elapsed_ns(uint64_t start_ns) {
    return now_ns() - start_ns;
}

inline uint64_t memory_kb() {
#ifdef __linux__
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.rfind("VmRSS:", 0) == 0) {
            std::istringstream iss(line);
            std::string label;
            uint64_t kb = 0;
            std::string unit;
            iss >> label >> kb >> unit;
            return kb;
        }
    }
    return 0;
#elif defined(__APPLE__)
    struct rusage ru {};
    if (getrusage(RUSAGE_SELF, &ru) != 0) {
        return 0;
    }
    return static_cast<uint64_t>(ru.ru_maxrss / 1024);
#elif defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)) == 0) {
        return 0;
    }
    return static_cast<uint64_t>(pmc.WorkingSetSize / 1024);
#else
    return 0;
#endif
}

struct ModuleStats {
    std::string name;
    uint64_t total_elements = 0;
    uint64_t duration_ns = 0;
    double avg_throughput_ns = 0.0;
    uint64_t peak_memory_kb = 0;
};

struct PipelineStats {
    ModuleStats datagen;
    ModuleStats filter;
    uint64_t pipeline_wall_ns = 0;
    bool throughput_ok = false;
    bool memory_ok = false;
    uint64_t active_memory_bytes = 0;
    uint64_t memory_budget_bytes = 0;
};

inline void printStats(const PipelineStats& s) {
    std::cout << "===== CynLr Pipeline Profiling =====\n";

    std::cout << "[DataGenBlock]\n";
    std::cout << "  Elements generated : " << s.datagen.total_elements << "\n";
    std::cout << "  Duration           : " << s.datagen.duration_ns << " ns\n";
    std::cout << "  Avg cycle time     : " << std::fixed << std::setprecision(2) << s.datagen.avg_throughput_ns
              << " ns/pixel-pair\n\n";

    std::cout << "[FilterBlock]\n";
    std::cout << "  Elements processed : " << s.filter.total_elements << "\n";
    std::cout << "  Avg throughput     : " << std::fixed << std::setprecision(2) << s.filter.avg_throughput_ns
              << " ns/element   " << (s.throughput_ok ? "PASS" : "FAIL") << " (< 100ns)\n";
    std::cout << "  Peak memory        : " << s.filter.peak_memory_kb << " KB\n\n";

    std::cout << "[Pipeline]\n";
    std::cout << "  Wall time          : " << s.pipeline_wall_ns << " ns\n";
    std::cout << "  Memory constraint  : " << (s.memory_ok ? "PASS" : "FAIL") << " (budget="
              << s.memory_budget_bytes << " bytes, active=" << s.active_memory_bytes << " bytes)\n";
    std::cout << "  Throughput         : " << (s.throughput_ok ? "PASS" : "FAIL") << " ("
              << std::fixed << std::setprecision(2) << s.filter.avg_throughput_ns << " ns < 100 ns)\n";
    std::cout << "=====================================\n";
}

}  // namespace Profiler
