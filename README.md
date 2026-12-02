# LogLens

Log ingestion and search platform. The core is a C++20 engine that does
WAL-backed ingestion, an inverted index, immutable on-disk segments and a
small query language. A TypeScript gateway and a React dashboard sit on top.

> Work in progress. See [docs/roadmap.md](docs/roadmap.md) for milestone status.

## Layout

| Path       | What                                             |
|------------|--------------------------------------------------|
| `engine/`  | C++20 core: ingestion, WAL, index, segments, query |
| `gateway/` | Node/Express/TypeScript API gateway              |
| `web/`     | React + Tailwind dashboard                       |
| `deploy/`  | Dockerfiles and docker-compose                   |
| `bench/`   | Load generator and benchmark scripts             |
| `docs/`    | Design notes                                     |
