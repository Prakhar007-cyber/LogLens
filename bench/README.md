# Benchmarks

`run_benchmarks.sh` rebuilds the engine in Release and runs:

| Tool | What it measures |
|---|---|
| `loglens-benchtool` (in-process) | ingest throughput with 4 producers × 1,000-line batches and fsync on every group commit; index size after flush + full compaction; query latency p50/p99 (200 runs × 9 queries over a 1M-line segment); WAL replay time after a simulated crash; clean open time |
| `loglens-loadgen` (TCP) | end-to-end ingest throughput and batch-ACK latency against a running `loglens-engine` |
| `loglens_bench` (Google Benchmark) | tokenizer, memtable insert and posting-list intersection microbenchmarks |

Data is synthetic but shaped like real service logs: 12 services with a
skewed (roughly Zipfian) distribution, level mix 15% debug / 70% info /
10% warn / 4.5% error / 0.5% fatal, and messages with HTTP method, path,
status, latency, a random 12-hex request id, client IP and user id. That gives
about 13 tokens per line and many high-cardinality terms. Generation runs
before the timer starts. The generator is deterministic (`engine/tools/loggen.h`).

**Crash recovery** is measured as a worst case: the flusher is disabled, so
all 1M lines exist only in the WAL. The engine is then abandoned without a
flush (the equivalent of `kill -9` after the WAL write) and reopened.

Raw output of every run is in [`results/`](results). The README quotes the
median of three runs.
