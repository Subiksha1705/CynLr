# PRD: CynLr Software Engineer Evaluation 1
**Line Scan Camera Defect Detection Pipeline — C++17, Windows (VS2017+) / macOS**

---

## 1. OBJECTIVE

Build a minimal, high-performance C++ pipeline that:
- Simulates a line scan camera (Data Generation Block)
- Applies a 9-tap Gaussian filter and threshold to each pixel in real-time (Filter & Threshold Block)
- Runs both blocks as **parallel threads** communicating via a **lock-free SPSC ring buffer**
- Processes successive pixels in **< 100ns throughput** (time between two consecutive outputs ≤ 100ns)
- Uses **≤ m bytes** active memory at any time (where m = number of columns, user input)
- Compiles and runs cleanly on **Windows with Visual Studio 2017 or later** (primary target)

---

## 2. FILE STRUCTURE

```
cynlr_pipeline/
├── CMakeLists.txt
├── main.cpp
├── RingBuffer.hpp        # Lock-free SPSC circular queue
├── DataGenBlock.hpp      # Line scan camera simulation (random or CSV)
├── FilterBlock.hpp       # 9-tap Gaussian filter + threshold → binary output
├── Profiler.hpp          # Per-module timing + memory utilities
├── test_input.csv        # Sample 2D array (≥10 rows × m columns)
└── README.md             # Design overview (answers 4 architecture questions)
```

---

## 3. USER INPUTS (runtime CLI args)

```
./cynlr_pipeline <m> <TV> <T_ns> [--test <csv_file>]
```

| Param    | Type   | Constraint      | Description                                   |
|----------|--------|-----------------|-----------------------------------------------|
| `m`      | int    | > 0             | Number of columns (width of 2D array)         |
| `TV`     | double | 0.0 – 255.0     | Threshold value for binary classification     |
| `T_ns`   | int    | ≥ 500           | Process cycle time T in nanoseconds           |
| `--test` | string | valid path      | Optional: path to CSV file (test mode)        |

On invalid args, print usage and exit with code 1.

---

## 4. COMPONENT SPECS

### 4.1 RingBuffer.hpp

```cpp
template<typename T, std::size_t N>
class RingBuffer {
    // N must be a power of 2 (compile-time assert)
    // head_ and tail_ are std::atomic<std::size_t>, cache-line padded
    // push/pop use acquire/release memory order
public:
    bool push(const T& item);   // returns false if full (non-blocking)
    bool pop(T& item);          // returns false if empty (non-blocking)
    bool empty() const;
    bool full() const;
};
```

**Key constraints:**
- `N = 64` (compile-time constant, power of 2 enforced via `static_assert`)
- **No mutex, no condition variable** anywhere in push/pop
- Use `alignas(64)` on head_ and tail_ to prevent false sharing
- Stores `struct Pixel { uint8_t a; uint8_t b; }` (two consecutive raw bytes per slot)
- Index masking: `idx & (N-1)` — never use modulo

### 4.2 DataGenBlock.hpp

**Responsibilities:**
- Every T nanoseconds, generate **2 consecutive uint8 values** packaged as one `Pixel` and push to RingBuffer
- Spin-wait (or yield) on push failure if buffer is full — do not drop data
- Mode 1 (Random): `std::mt19937` seeded with `std::random_device{}()`, `std::uniform_int_distribution<uint8_t>`
- Mode 2 (CSV Test): Parse `test_input.csv` row by row, 2 columns per tick; wrap back to row 0 after last row (or stop after one pass — configurable via constructor flag)
- Runs in its own `std::thread`
- Signals completion via `std::atomic<bool> done_`

```cpp
struct Pixel { uint8_t a; uint8_t b; };

class DataGenBlock {
public:
    DataGenBlock(RingBuffer<Pixel,64>& buf, int m, int T_ns, const std::string& csv = "");
    void start();                    // launches internal thread
    void stop();                     // sets running_ = false
    void join();                     // joins thread
    bool isDone() const;             // true when all data sent (CSV mode)
private:
    void threadLoop();               // timing loop
    void generateRandom(Pixel& p);
    bool generateFromCSV(Pixel& p);  // returns false when CSV exhausted
    // Members: buf ref, m, T_ns, csv_path, running_ atomic, thread_, rng, dist, csv data
};
```

**Timing loop pattern (mandatory for all blocks):**
```cpp
while (running_.load()) {
    auto t0 = now_ns();
    doWork();                                      // generate + push
    uint64_t elapsed = now_ns() - t0;
    if (elapsed < static_cast<uint64_t>(T_ns_))
        std::this_thread::sleep_for(
            std::chrono::nanoseconds(T_ns_ - elapsed));
}
```

### 4.3 FilterBlock.hpp

**Responsibilities:**
- Pop pixels from RingBuffer one **element** at a time (unpack `Pixel.a` then `Pixel.b` sequentially)
- Maintain a **circular sliding window** of 9 elements: [K-4, K-3, K-2, K-1, K, K+1, K+2, K+3, K+4]
- **Look-ahead requirement:** To output the filtered value for element K, the block needs K+4 future elements. This means output is delayed by 4 elements. Buffer the first 8 received elements (indices 0–7) before producing the first output (for index 4). Pad virtual indices < 0 with zero.
- For element K: `filtered_K = dot(window[0..8], FILTER[0..8])`
- If `filtered_K >= TV` → output `1`, else `0`
- Collect outputs into a `std::vector<uint8_t> results_` (no `std::cout` inside loop)
- Print all results after processing is complete
- Runs in its own `std::thread`

**Filter constants (fixed, provided by CynLr — do NOT modify):**
```cpp
constexpr double FILTER[9] = {
    0.00025177,   // K-4
    0.008666992,  // K-3
    0.078025818,  // K-2
    0.24130249,   // K-1
    0.343757629,  // K   (center)
    0.24130249,   // K+1
    0.078025818,  // K+2
    0.008666992,  // K+3
    0.000125885   // K+4  ← NOTE: intentionally asymmetric per CynLr spec
};
```
> ⚠️ The filter is intentionally **asymmetric** (K-4 ≠ K+4). Use the values exactly as given.

**Edge handling:**
- Elements before index 0 are padded with 0
- Elements after the last element are also padded with 0
- Use a fixed-size `double window_[9] = {0}` in a circular manner

```cpp
class FilterBlock {
public:
    FilterBlock(RingBuffer<Pixel,64>& buf, double TV, int T_ns);
    void start();
    void stop();
    void join();
    uint64_t getProcessedCount() const;  // total elements processed (for profiling)
    const std::vector<uint8_t>& getResults() const;
    void printResults() const;           // call after join()
private:
    void threadLoop();
    double applyFilter() const;          // dot product of window_ and FILTER
    // window_[9], window_pos_ (circular index), elements_buffered_ counter
    // running_ atomic, processed_count_ atomic, results_, thread_
};
```

### 4.4 Profiler.hpp

```cpp
namespace Profiler {
    uint64_t now_ns();           // std::chrono::high_resolution_clock
    uint64_t elapsed_ns(uint64_t start_ns);
    uint64_t memory_kb();        // platform-specific (see below)

    struct ModuleStats {
        std::string name;
        uint64_t total_elements;
        uint64_t duration_ns;
        double   avg_throughput_ns;   // duration_ns / total_elements
        uint64_t peak_memory_kb;
    };

    struct PipelineStats {
        ModuleStats datagen;
        ModuleStats filter;
        uint64_t    pipeline_wall_ns;  // total wall time start→finish
        bool        throughput_ok;     // avg_throughput_ns < 100
        bool        memory_ok;         // peak_memory_kb <= m * 2 / 1024 + overhead
    };

    void printStats(const PipelineStats& s);
}
```

**Platform memory implementation:**
```cpp
// Linux:
uint64_t memory_kb() {
    // parse /proc/self/status for VmRSS line
}
// macOS:
uint64_t memory_kb() {
    struct rusage ru; getrusage(RUSAGE_SELF, &ru);
    return ru.ru_maxrss / 1024;  // macOS returns bytes
}
// Windows:
uint64_t memory_kb() {
    PROCESS_MEMORY_COUNTERS pmc;
    GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc));
    return pmc.WorkingSetSize / 1024;
}
```

---

## 5. MAIN.CPP LOGIC

```
1.  Parse and validate CLI args → m, TV, T_ns, csv_path
    - Print usage + exit(1) on bad args

2.  RingBuffer<Pixel, 64> shared_buf;

3.  DataGenBlock gen(shared_buf, m, T_ns, csv_path);
4.  FilterBlock  filt(shared_buf, TV, T_ns);

5.  uint64_t t_start = Profiler::now_ns();

6.  gen.start();
    filt.start();

7.  gen.join();   // wait for generator to finish all data

8.  filt.stop();  // signal filter to drain and stop
    filt.join();

9.  uint64_t t_end = Profiler::now_ns();

10. Build PipelineStats:
    - datagen: total_elements = m * rows_generated, duration = gen timing
    - filter:  total_elements = filt.getProcessedCount(), avg_throughput
    - pipeline_wall_ns = t_end - t_start
    - throughput_ok = (filter.avg_throughput_ns < 100.0)
    - memory_ok = (peak_kb <= m * sizeof(uint8_t) * 2 / 1024 + small_overhead)

11. Profiler::printStats(stats);

12. filt.printResults();   // print 0/1 output array

13. return (stats.throughput_ok && stats.memory_ok) ? 0 : 1;
```

---

## 6. UNIT TESTS

Create `tests/` directory with `test_main.cpp`. Use no external test framework — implement a minimal `ASSERT_EQ` / `ASSERT_TRUE` macro.

**Required test cases:**

| Test | What to verify |
|------|---------------|
| `test_ringbuffer_pushpop` | Push N items, pop N items, verify values match |
| `test_ringbuffer_full` | Push 64 items; 65th push returns false |
| `test_ringbuffer_empty` | Pop on empty returns false |
| `test_filter_known_input` | Feed known sequence, verify filtered output manually |
| `test_threshold_above` | filtered_value > TV → output = 1 |
| `test_threshold_below` | filtered_value < TV → output = 0 |
| `test_filter_edge_padding` | First output uses zero-padded window |
| `test_datagen_csv_mode` | Feed known CSV, verify Pixel values match CSV contents |
| `test_pipeline_memory` | Run pipeline with m=100; verify peak memory ≤ m*2 bytes |
| `test_pipeline_throughput` | Run pipeline with T_ns=1000; verify avg throughput < 100ns |

Add to CMakeLists.txt:
```cmake
add_executable(cynlr_tests tests/test_main.cpp)
target_include_directories(cynlr_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_compile_options(cynlr_tests PRIVATE -O2)
```

---

## 7. PERFORMANCE CONSTRAINTS

| Metric | Requirement | How to achieve |
|--------|-------------|----------------|
| Pixel throughput | < 100ns between consecutive outputs | Lock-free ring buffer; no I/O in hot path |
| Memory | ≤ m bytes active (≈ m*2 bytes total for both uint8 per Pixel) | Ring buffer size 64; sliding window 9 doubles only |
| Process cycle | ≤ T per block | Timing loop with sleep_for remainder |
| Thread sync | Zero blocking | `std::atomic` only; no mutex in data path |
| No heap alloc in hot path | No `new` / `malloc` inside timing loop | Pre-allocate all buffers in constructors |
| No virtual dispatch in hot path | No `virtual` on filter/generate methods | Template or direct calls only |

---

## 8. README.md — DESIGN OVERVIEW (answers CynLr's 4 questions)

The README must be concise (≤ 1 page). Template:

```
# CynLr Line Scan Pipeline — Design Overview

## Q1: Optimal Architecture & Design Pattern?
Producer-Consumer Pipeline with Active Object pattern.
DataGenBlock (producer thread) → RingBuffer → FilterBlock (consumer thread).
Each block owns its thread and lifecycle (start/stop/join).
Chosen because it maps directly to the physical pipeline: camera → processor → output.

## Q2: Communication Mechanism?
Lock-free SPSC (Single Producer Single Consumer) Ring Buffer.
- std::atomic<size_t> head/tail with acquire/release ordering
- alignas(64) prevents false sharing between producer and consumer cache lines
- Fixed size N=64 (power-of-2 mask instead of modulo — branch-free indexing)
- Zero mutex contention: producer and consumer never block each other

## Q3: Can it SCALE with more blocks?
Yes. Adding Block 3 requires:
  1. Add RingBuffer<Pixel,64> ring2;
  2. Add Block3(ring2, params); block3.start(); block3.join();
  3. Zero changes to DataGenBlock or FilterBlock.
Each block depends only on RingBuffer<T,N> interface. N blocks = N-1 ring buffers,
all wired together in main.cpp. Existing code is untouched.

## Q4: Is the code agnostic to changes (Modularity)?
Yes.
- Filter constants, TV, T, m are all runtime parameters → change without recompile
- Swapping DataGenBlock (random ↔ CSV) requires zero changes to FilterBlock
- Swapping FilterBlock algorithm requires zero changes to DataGenBlock
- RingBuffer is fully templated: change T or N without touching block code

## Pipeline Diagram

[DataGenBlock]──push──▶[RingBuffer<Pixel,64>]──pop──▶[FilterBlock]──▶[0/1 Output]
      │                                                      │
  Thread 1                                              Thread 2
  Every T ns:                                       Every T ns:
  gen 2 random uint8                               pop 1 element,
  push as Pixel                                    9-tap Gaussian filter,
                                                   threshold → 0 or 1
```

---

## 9. TEST CSV FORMAT

```
test_input.csv (at least 10 rows, exactly m columns, values 0–255):

120,45,200,33,178,90,255,12,67,144
88,201,15,77,143,222,9,164,55,233
...
```

- Values are comma-separated `uint8` integers (no spaces, no quotes)
- Each row has exactly `m` values
- File should have ≥ 10 rows for meaningful testing

---

## 10. BUILD INSTRUCTIONS

### Windows (Visual Studio 2017 or later — primary target)
```bat
mkdir build && cd build
cmake .. -G "Visual Studio 15 2017 Win64" -DCMAKE_BUILD_TYPE=Release
cmake --build . --config Release
Release\cynlr_pipeline.exe 10 128.0 1000 --test ..\test_input.csv
Release\cynlr_tests.exe
```

### macOS / Linux
```bash
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
make -j4
./cynlr_pipeline 10 128.0 1000 --test ../test_input.csv
./cynlr_tests
```

### CMakeLists.txt requirements
```cmake
cmake_minimum_required(VERSION 3.14)
project(cynlr_pipeline CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(cynlr_pipeline main.cpp)
target_compile_options(cynlr_pipeline PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/O2 /W4>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-O2 -Wall -Wextra>
)
# Link pthreads on Linux/macOS only
if(UNIX)
    target_link_libraries(cynlr_pipeline pthread)
endif()
# Windows: link psapi for memory profiling
if(WIN32)
    target_link_libraries(cynlr_pipeline psapi)
endif()
```

---

## 11. PROFILING OUTPUT FORMAT

Every run must print to stdout:

```
===== CynLr Pipeline Profiling =====
[DataGenBlock]
  Elements generated : 1000
  Duration           : 1002345 ns
  Avg cycle time     : 1002 ns/pixel-pair

[FilterBlock]
  Elements processed : 1000
  Avg throughput     : 87.3 ns/element   ✓ (< 100ns)
  Peak memory        : 4 KB

[Pipeline]
  Wall time          : 1003210 ns
  Memory constraint  : PASS (m=10, used ≤ 20 bytes active)
  Throughput         : PASS (87.3 ns < 100 ns)
=====================================
```

Verification lines must print **PASS** or **FAIL** so evaluation is unambiguous.

---

## 12. WHAT NOT TO DO

- No external libraries (no Boost, no TBB, no OpenCV, no Google Test)
- No heap allocation inside any timing loop (`new` / `malloc` / `std::vector::push_back` in hot path)
- No `std::cout` inside FilterBlock's hot loop (buffer results, print after join)
- No `std::mutex` or `std::condition_variable` in the data path
- No virtual functions on hot-path methods
- No CUDA (that is Evaluation 3)
- Use `std::` only for portability — no Windows-specific APIs except in `Profiler::memory_kb()` behind `#ifdef _WIN32`

---

## 13. SUBMISSION CHECKLIST

- [ ] `RingBuffer.hpp` — lock-free, templated, cache-line aligned
- [ ] `DataGenBlock.hpp` — random + CSV modes, timing loop
- [ ] `FilterBlock.hpp` — 9-tap convolution, zero-padding, threshold, buffered output
- [ ] `Profiler.hpp` — per-module timing + platform memory
- [ ] `main.cpp` — CLI parsing, orchestration, profiling output
- [ ] `CMakeLists.txt` — builds on Windows (MSVC) and macOS/Linux (GCC/Clang)
- [ ] `test_input.csv` — ≥ 10 rows × m columns
- [ ] `tests/test_main.cpp` — 10 required unit tests passing
- [ ] `README.md` — design overview (4 architecture questions answered)
- [ ] Profiling output with PASS/FAIL printed on every run
- [ ] Throughput verified < 100ns in profiling output
- [ ] Memory verified ≤ m bytes active