# market-microstructure-sim

A C++20 exchange simulator: a price-time-priority limit order book (Part 1),
a market-making simulator that trades through it (Part 2), and a low-latency
event pipeline (Part 3).

**Status:** Part 1 scaffolding only. Nothing is implemented yet.

## Layout

```
CMakeLists.txt        Top-level build
CMakePresets.json     debug / release / asan / tsan presets
cmake/                Warnings, sanitizers, third-party deps (GoogleTest)
include/              Public headers (types.hpp, order_book.hpp)
src/                  Library sources and executables (main_replay.cpp)
tests/                GoogleTest unit tests
docs/                 Research journal and design notes
```

## Requirements

- CMake >= 3.24
- Ninja (`brew install ninja`)
- A C++20 compiler (Apple Clang 15+, Clang 16+, or GCC 12+)

GoogleTest is downloaded automatically at configure time.

## Build and test

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

Other presets:

| Preset    | Purpose                                   |
|-----------|-------------------------------------------|
| `debug`   | Day-to-day development                    |
| `release` | Optimized build for latency benchmarks    |
| `asan`    | AddressSanitizer + UndefinedBehaviorSanitizer |
| `tsan`    | ThreadSanitizer (Part 3)                  |

Run the replay binary with `./build/debug/replay`.

## Adding files

- New library source: add it to the `mmsim_lob` sources in `CMakeLists.txt`.
- New test file: add `mmsim_add_test(<name> <file>.cpp LIBS mmsim_lob)` in
  `tests/CMakeLists.txt`.
