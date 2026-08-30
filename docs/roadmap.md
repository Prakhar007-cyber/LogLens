# Roadmap

| #  | Milestone | Status |
|----|-----------|--------|
| 1  | Engine skeleton, tokenizer, in-memory index, tests | done |
| 2  | Write-ahead log + crash recovery | done |
| 3  | Immutable segments + background merge | done |
| 4  | Query language (term, AND/OR/NOT, fields, time range, top-K) | done |
| 5  | Length-prefixed TCP protocol with batching | done |
| 6  | Gateway: Express + Zod + JWT/API keys | done |
| 7  | Postgres (users, projects, saved queries, alerts) + Redis rate limiting | done |
| 8  | Live tail (WebSocket) + scheduled alert evaluation | done |
| 9  | React dashboard | done |
| 10 | Docker, docker-compose, GitHub Actions (sanitizers, lint) | done |
| 11 | Benchmarks on real hardware + design doc | done |

## Next

- Retention: drop whole segments older than a per-project TTL.
- Compress the segment doc block (zstd per 64 KB block); the index is ~1.38× raw today.
- Early-terminating "newest N" for unfiltered queries (currently the slowest query shape).
- Prefix queries using the sorted segment dictionary.
- Profile where the ~3.5 ms floor of selective queries goes.
