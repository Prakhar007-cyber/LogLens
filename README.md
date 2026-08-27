# LogLens

A log ingestion and search platform built around a **C++20 storage engine**:
a write-ahead log for durability, an inverted index with immutable on-disk
segments and background merging, and a small query language. A TypeScript
gateway adds auth, multi-tenancy, rate limiting, live tail and alerts, and a
React dashboard sits on top.

```
level:>=warn (timeout OR "connection reset") -service:healthcheck
```

**Highlights**

- **Durable ingest:** every ACKed batch is fsynced to a CRC-framed WAL first.
  Group commit shares one fsync across concurrent batches (about 115 fsyncs
  for 1,000 batches). Torn writes are detected and truncated on restart.
- **Crash-safe storage:** segments are written to a temp file, fsynced and
  atomically renamed. Merges and flushes can crash at any point without
  losing or duplicating data, and each crash point has a test.
- **Query engine:** boolean queries over delta + varint compressed posting
  lists, galloping intersection, time-range pruning, and a top-K heap for
  "newest first". It is checked against a brute-force oracle on 400 random
  queries.
- **Measured, not guessed:** about 148k lines/s ingest with fsync on every
  commit, p50 query latency ~4.7 ms over 1M lines, and 1M-line crash recovery
  in ~5.9 s on a budget laptop. See [Benchmarks](#benchmarks).
- **Tested under sanitizers:** 70 engine tests run in CI under GCC, Clang,
  ASan+UBSan and TSan, plus 33 gateway tests. Three of those run the gateway's
  TCP client against the real engine binary.

## Architecture

```mermaid
flowchart LR
  subgraph clients[Clients]
    app[Services<br/>POST /api/v1/ingest]
    ui[React dashboard]
  end
  subgraph gw[Gateway · Node/TypeScript]
    rest[Express + Zod<br/>JWT · API keys]
    tail[WebSocket live tail]
    alerts[Alert scheduler]
  end
  subgraph eng[Engine · C++20]
    q[Sharded ingest queue] --> wal[(WAL)]
    q --> mem[Memtable<br/>inverted index]
    mem -- flush --> seg[(Immutable segments)]
    seg -- merge --> seg
    search[Query executor<br/>thread pool]
  end
  app --> rest
  ui -- /api via nginx --> rest
  ui -- ws --> tail
  rest -- "TCP frames" --> q
  rest -- "TCP frames" --> search
  tail --> search
  alerts --> search
  rest --- pg[(Postgres<br/>users · projects · keys<br/>saved queries · alerts)]
  rest --- redis[(Redis<br/>rate limits · alert lock)]
```

How the WAL, segment format, recovery, merging and query execution work, and
why, is covered in **[docs/design.md](docs/design.md)**.

## Quick start (Docker)

```bash
git clone https://github.com/Prakhar007-cyber/LogLens.git
cd LogLens
docker compose -f deploy/docker-compose.yml up --build -d
```

Open <http://localhost:3000>, create an account, go to **Ingestion**, create
an API key and send a line:

```bash
curl -X POST http://localhost:3000/api/v1/ingest \
  -H "X-API-Key: ll_..." -H "Content-Type: application/json" \
  -d '{"logs":[{"level":"error","service":"checkout","message":"payment declined: card expired"}]}'
```

Engine Prometheus metrics are served at <http://localhost:9464/metrics> and
gateway metrics at <http://localhost:8080/metrics>.

## Local development

Requirements: CMake ≥ 3.20, Ninja, a C++20 compiler (GCC 12+ / Clang 15+),
and Node 20+.

```bash
# engine
cmake -S engine -B engine/build -G Ninja && cmake --build engine/build
ctest --test-dir engine/build --output-on-failure
engine/build/loglens-engine --data-dir ./data            # :7070, metrics :9464

# gateway (no Postgres/Redis needed: in-memory mode for local hacking)
cd gateway && npm install
DATABASE_URL=memory REDIS_URL=memory JWT_SECRET=$(node -e "console.log('x'.repeat(40))") npm run dev

# dashboard (proxies /api to :8080)
cd web && npm install && npm run dev                     # http://localhost:5173
```

Use real Postgres and Redis by setting `DATABASE_URL` and `REDIS_URL` (see
[`gateway/.env.example`](gateway/.env.example)). Migrations run automatically
on startup.

## Query language

| Query | Meaning |
|---|---|
| `timeout` | lines containing the token (case-insensitive) |
| `upstream timeout` | both (implicit AND) |
| `deadlock OR declined` | either |
| `-debug`, `NOT debug` | exclude |
| `"connection reset"` | all words in the quotes (no phrase matching, see design §4) |
| `level:error`, `level:>=warn` | exact level or level range |
| `service:payments` | exact service |
| `(a OR b) c` | grouping; precedence NOT > AND > OR |

Time range, project and limit are request parameters rather than query syntax,
so tenancy cannot be bypassed from the search box.

## API overview

| Method & path | Auth | |
|---|---|---|
| `POST /api/auth/register`, `/login`, `GET /me` | – / JWT | accounts |
| `GET/POST /api/projects` | JWT | list / create projects |
| `GET/POST/DELETE /api/projects/:id/keys` | JWT | API keys (secret shown once) |
| `POST /api/v1/ingest` | API key | ≤ 1,000 lines per request, 202 when durable |
| `POST /api/projects/:id/search` | JWT | `{q, from, to, limit, buckets}` → hits + histogram |
| `GET/POST/PUT/DELETE /api/projects/:id/saved-queries` | JWT | saved queries |
| `GET/POST/PUT/DELETE /api/projects/:id/alerts`, `GET …/:id/events` | JWT | alert rules and their state changes |
| `GET /api/projects/:id/stats` | JWT | engine stats + 24 h volume |
| `WS /api/tail?token=&projectId=&q=` | JWT | live tail |
| `GET /healthz`, `/readyz`, `/metrics` | – | probes, Prometheus |

Errors always look like `{"error":{"code","message","details?"}}`. Query
syntax errors return 400 with the character position.

## Benchmarks

**Hardware:** Intel Core i3-1215U (2 P-cores + 4 E-cores, 8 threads), 16 GB
RAM, Micron 2400 512 GB NVMe SSD, Windows 11 Home 23H2 (build 22631), laptop.
**Build:** GCC 15.2 (MSYS2 UCRT64), Release (`-O3`). **Durability:**
`fsync=always`, so every ACK waits for fsync.
**Method:** [`bench/README.md`](bench/README.md), reproducible with
`bench/run_benchmarks.sh`. Figures are the median of 3 runs. Raw output is in
[`bench/results/`](bench/results/2026-12-02-i3-1215U-windows.md).
Dataset: 1,000,000 synthetic service log lines (169 MB as plain text).

| Metric | Result |
|---|---:|
| Ingest, in-process (4 producers × 1,000-line batches) | **148,500 lines/s** (25 MB/s); runs 132k–150k |
| Ingest over TCP, 4 connections (`loglens-loadgen`) | 131k–144k lines/s, batch ACK p50 28–30 ms |
| Ingest over TCP, 8 connections | 151k–152k lines/s, batch ACK p50 53–55 ms |
| Query latency, all 9 query shapes, 1M lines | **p50 4.7 ms**, p99 19.5 ms |
| Index size per 1M lines (one merged segment) | **232 MB** (1.38× raw text, see design §5) |
| Crash recovery: replay a 1M-line WAL (worst case, nothing flushed) | **5.9 s** |
| Restart with everything in segments | 0.21 s |
| Flush + merge 1M lines into one segment | 0.3 s + 2.1 s |

Per-query latency over the 1M-line segment (200 runs each, median of 3):

| Query | Matches | p50 ms | p99 ms |
|---|---:|---:|---:|
| `timeout` | 43,566 | 4.70 | 6.63 |
| `deadlock` | 13,854 | 3.61 | 5.24 |
| `upstream timeout service:payments` | 3,811 | 3.59 | 5.07 |
| `deadlock OR declined` | 25,297 | 4.43 | 5.70 |
| `level:>=warn -retrying` | 142,459 | 8.27 | 11.77 |
| `level:error` | 45,179 | 4.57 | 6.61 |
| *(empty)*, newest 100 of 1M | 1,000,000 | 17.61 | 23.64 |
| `500` within a 10% time window | 4,956 | 4.43 | 5.95 |
| `level:error` + 60-bucket histogram | 45,179 | 4.84 | 8.80 |

What these numbers say:

- Ingest is bound by fsync and indexing, not the network: TCP throughput
  matches the in-process figure.
- More connections raise throughput slightly but double per-batch latency,
  because each group commit carries more batches.
- The match-all query is the slowest shape; design §8 explains why and how
  to fix it.
- The recovery figure was **21.4 s** before replay learned to split
  memtables. That bug and its fix are in design §6.
- These were measured on Windows. Linux, the Docker target, has not been
  benchmarked.

## Testing

| Suite | Count | Runs |
|---|---:|---|
| Engine (GoogleTest) | 70 | codec, WAL torn-write at every byte offset, segment corruption, merge equivalence, crash-recovery matrix, query parser and oracle-checked evaluation, concurrency, TCP server |
| Gateway (Vitest + supertest) | 33 | auth, tenancy isolation, API keys, ingest validation, rate limits, alert state machine and webhooks, WebSocket tail, protocol compatibility with the real engine |
| Web (Vitest) | 4 | query lexer used for syntax highlighting |

CI ([`.github/workflows/ci.yml`](.github/workflows/ci.yml)) builds the engine
with GCC and Clang, with `-Werror`. It runs the tests under
AddressSanitizer + UndefinedBehaviorSanitizer and ThreadSanitizer, repeating
each test up to 3 times to catch flaky races. It also lints, typechecks and
tests the gateway and web app, and builds every Docker image.

## Repository layout

```
engine/    C++20 engine: include/ src/ tests/ bench/ (microbenchmarks) tools/ (loadgen, benchtool)
gateway/   Express + TypeScript API gateway, Postgres migrations, Vitest suite
web/       React + Vite + Tailwind dashboard (shadcn-style components)
deploy/    Dockerfiles, nginx config, docker-compose
bench/     benchmark method, script and raw results
docs/      design.md (WAL, segments, recovery, trade-offs), roadmap.md
```
