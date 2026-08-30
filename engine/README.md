# LogLens engine (C++20)

Storage and query engine: WAL, inverted index, immutable segments with
background merging, a query language, and a length-prefixed TCP server.
Design rationale: [../docs/design.md](../docs/design.md).

## Build and test

Requirements: CMake ≥ 3.20, Ninja, a C++20 compiler (GCC 12+, Clang 15+;
on Windows, MSYS2 UCRT64 GCC). GoogleTest, Google Benchmark and nlohmann/json
are fetched by CMake.

```bash
cmake -S engine -B engine/build -G Ninja -DLOGLENS_WERROR=ON
cmake --build engine/build
ctest --test-dir engine/build --output-on-failure
```

Sanitizers (Linux/macOS; MinGW ships no ASan/TSan runtime):

```bash
cmake -S engine -B engine/build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DLOGLENS_SANITIZE="address;undefined"
cmake -S engine -B engine/build-tsan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DLOGLENS_SANITIZE=thread
# on kernels with high ASLR entropy TSan needs: sudo sysctl vm.mmap_rnd_bits=28
```

## Binaries

| Binary | Purpose |
|---|---|
| `loglens-engine` | the server. `--data-dir`, `--port 7070`, `--metrics-port 9464`, `--memtable-mb 64`, `--fsync always\|interval\|never`, `--max-segments 8`. Every flag has a `LOGLENS_*` env equivalent. |
| `loglens-loadgen` | TCP ingest load generator: throughput and ACK latency |
| `loglens-benchtool` | in-process ingest, size, query and recovery benchmark (see `../bench`) |
| `bench/loglens_bench` | Google Benchmark microbenchmarks (`-DLOGLENS_BUILD_BENCH=ON`) |

## Source map

| File | Purpose |
|---|---|
| `log_entry.h` | `LogEntry`, `Level`, monotonic `DocId`, field limits |
| `codec.h` | little-endian encoding, varints, bounds-checked `Reader`, CRC-32C |
| `io.h` | file abstraction: fsync, pread, truncate, directory sync |
| `tokenizer.h` | lowercasing tokenizer that keeps `user-svc`, `db.query`, `10.0.0.1` whole |
| `posting_list.h` | sorted posting lists: merge/galloping intersect, union, difference |
| `shared_mutex.h` | readers-writer lock (SRWLOCK on Windows, see design §9) |
| `inverted_index.h` | mutable in-memory index (memtable) |
| `wal.h` | WAL writer/reader, batch encoding |
| `segment.h` | immutable segment writer, reader and merge |
| `query.h` | query parser and AST |
| `search.h` | source abstraction, evaluator, top-K / histogram / tail executor |
| `sharded_queue.h`, `thread_pool.h` | ingest queue (group commit) and query fan-out |
| `engine.h` | ties it together: recovery, group commit, flush, merge, metrics |
| `protocol.h`, `net.h`, `server.h`, `client.h` | wire protocol, sockets, server, client |
