# LogLens engine (C++20)

## Build and test

Requirements: CMake >= 3.20, Ninja, and a C++20 compiler (GCC 12+, Clang 15+ or MSVC 19.3x).
GoogleTest and Google Benchmark are downloaded automatically by CMake (FetchContent).

```bash
cmake -S engine -B engine/build -G Ninja -DLOGLENS_WERROR=ON
cmake --build engine/build
ctest --test-dir engine/build --output-on-failure
```

Microbenchmarks (always build in Release):

```bash
cmake -S engine -B engine/build-bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DLOGLENS_BUILD_TESTS=OFF -DLOGLENS_BUILD_BENCH=ON
cmake --build engine/build-bench
engine/build-bench/bench/loglens_bench
```

Sanitizers (Linux/macOS; MinGW does not ship ASan/TSan runtimes):

```bash
cmake -S engine -B engine/build-asan -G Ninja -DLOGLENS_SANITIZE="address;undefined"
cmake -S engine -B engine/build-tsan -G Ninja -DLOGLENS_SANITIZE=thread
```

## Source map

| File | Purpose |
|------|---------|
| `include/loglens/log_entry.h` | `LogEntry`, `Level`, monotonic `DocId` |
| `include/loglens/tokenizer.h` | Lowercasing tokenizer that keeps `user-svc`, `db.query`, `10.0.0.1` whole |
| `include/loglens/posting_list.h` | Sorted posting lists: intersect (merge + galloping), union, difference |
| `include/loglens/inverted_index.h` | Mutable in-memory index (memtable) with readers-writer lock |
