# CynLr Line Scan Pipeline - Design Overview

## Q1: Optimal Architecture & Design Pattern?
Producer-Consumer pipeline with Active Object style lifecycle.
`DataGenBlock` runs as producer thread, `FilterBlock` runs as consumer thread, and both are orchestrated by `main.cpp`.
This directly maps camera-like generation to real-time processing.

## Q2: Communication Mechanism?
Lock-free SPSC ring buffer (`RingBuffer<Pixel,64>`).
- Atomic `head_` and `tail_` with acquire/release ordering
- `alignas(64)` for head/tail to reduce false sharing
- Fixed-size power-of-2 ring with mask-based indexing (`idx & (N-1)`)
- Non-blocking `push`/`pop` in data path (no mutex/condition variable)

## Q3: Can it SCALE with more blocks?
Yes.
- Add another `RingBuffer<T,N>` between downstream blocks
- Add another block class with `start/stop/join`
- Wire in `main.cpp` without modifying existing block internals

## Q4: Is the code agnostic to changes (Modularity)?
Yes.
- `m`, `TV`, `T_ns`, and CSV path are runtime parameters
- Data generation mode is interchangeable (random or CSV)
- Filter logic is encapsulated in `FilterBlock`
- Ring buffer is templated and reusable

## Pipeline Diagram

[DataGenBlock] --push--> [RingBuffer<Pixel,64>] --pop--> [FilterBlock] --> [0/1 Output]

- Thread 1: Generates pixel pairs every `T_ns`
- Thread 2: Unpacks elements, applies 9-tap Gaussian + threshold

## Build

### Windows (VS2017+)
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
cmake --build . -j4
./cynlr_pipeline 10 128.0 1000 --test ../test_input.csv
./cynlr_tests
```
