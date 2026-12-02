# Roadmap

Each milestone ends with a runnable verification step.

| #  | Milestone                                   | Status      |
|----|---------------------------------------------|-------------|
| 1  | Engine skeleton, tokenizer, in-memory index, tests | in progress |
| 2  | Write-ahead log + crash recovery            | todo        |
| 3  | Immutable segments + background merge       | todo        |
| 4  | Query language (term, AND/OR/NOT, fields, time range, top-K) | todo |
| 5  | Length-prefixed TCP protocol with batching  | todo        |
| 6  | Gateway: Express + Zod + JWT/API keys       | todo        |
| 7  | Postgres (users, projects, saved queries, alerts) + Redis rate limiting | todo |
| 8  | Live tail (WebSocket) + scheduled alert evaluation | todo |
| 9  | React dashboard                             | todo        |
| 10 | Docker, docker-compose, GitHub Actions (sanitizers, lint) | todo |
| 11 | Benchmarks on real hardware + design doc    | todo        |
