# LogLens design notes

This document explains how the engine stores and finds logs, why it is built
that way, and what it does *not* do yet. Every claim about behaviour is
backed by a test in `engine/tests/` (named in brackets) or a measurement in
[`bench/results/`](../bench/results).

- [1. Big picture](#1-big-picture)
- [2. Write path and group commit](#2-write-path-and-group-commit)
- [3. Write-ahead log](#3-write-ahead-log)
- [4. Memtable and tokenizer](#4-memtable-and-tokenizer)
- [5. Segment format](#5-segment-format)
- [6. Recovery](#6-recovery)
- [7. Merging](#7-merging)
- [8. Query execution](#8-query-execution)
- [9. Concurrency model](#9-concurrency-model)
- [10. Network protocol](#10-network-protocol)
- [11. Gateway](#11-gateway)
- [12. Known limitations](#12-known-limitations)

---

## 1. Big picture

```
          batches (TCP)                         queries (TCP, JSON)
               │                                        │
               ▼                                        ▼
   ┌──────────────────────┐                ┌────────────────────────┐
   │ sharded ingest queue │                │  snapshot of sources   │
   └──────────┬───────────┘                │  (copy of shared_ptrs) │
              ▼ one writer thread          └───────────┬────────────┘
   ┌──────────────────────┐   append+fsync             │ fan-out on thread pool
   │      group commit    │──────────────► wal-N.log   ▼
   └──────────┬───────────┘           ┌────────┬───────┬────────────┐
              ▼                       │segment │segment│  memtables │
   ┌──────────────────────┐  freeze   │ (disk) │(disk) │  (RAM)     │
   │   active memtable    │──────────►└────────┴───────┴────────────┘
   └──────────────────────┘  flush ▶ immutable segment ▶ merge ▶ bigger segment
```

It is a small **log-structured** design, the same family as LSM trees and
Lucene: writes go to an append-only log and an in-memory index; the
in-memory index is periodically frozen into an immutable file; small files
are merged into bigger ones in the background. Nothing on disk is ever
modified in place, which is what makes crash safety tractable.

Every document gets a **monotonic 64-bit id**. That single decision does a
lot of work:

- posting lists are append-only and therefore always sorted;
- each segment covers a contiguous id range `[base, base+count)`, so merging
  adjacent segments is a concatenation, not a sort;
- recovery can tell exactly which WAL records are already in a segment
  (`id < end of last segment`);
- live tail is a cursor (`after_id`) that can never skip or repeat a line.

## 2. Write path and group commit

1. A connection thread decodes an INGEST frame and pushes the batch into a
   **sharded, bounded queue** (`sharded_queue.h`), then blocks on a future.
2. One **writer thread** drains *every* shard at once, encodes each batch as a
   WAL record, writes them all with **one `write()`**, and calls **one
   `fsync()`** for the whole group.
3. Only then are the batches added to the memtable and the futures resolved,
   which sends the ACK.

So an ACK means: *the data is on stable storage and visible to queries*.

**Why group commit:** fsync on an NVMe SSD costs milliseconds. One fsync per
batch would cap ingest at a few hundred batches per second. With group commit
the cost is shared by everything that arrived during the previous fsync. In
the 1M-line benchmark 1,000 batches needed only ~115 fsyncs.

**Why sharded and bounded:** producers hash to a shard, so connections rarely
contend on one mutex; the bound gives backpressure (a slow disk slows
producers down instead of growing memory). A lock-free MPSC ring would remove
the mutex entirely, but with ~1,000 lines per push the lock is taken rarely;
fsync, not the queue, is the bottleneck.

**Fsync policies** (`--fsync`): `always` (default, durable ACKs), `interval`
(fsync at most every 50 ms: higher throughput, but up to 50 ms of ACKed data
can be lost on power failure, though not on a process crash), and `never`
(tests and benchmarks).

## 3. Write-ahead log

```
+-----------+-----------+-----------------------------------------------+
| len : u32 | crc : u32 | payload: u64 first_id, u32 count, entries...  |
+-----------+-----------+-----------------------------------------------+
entry = i64 ts | u8 level | u16+bytes project | u16+bytes service | u32+bytes message
```

- **Length + CRC-32C framing.** A crash in the middle of `write()` leaves a
  *torn* record at the tail. The reader stops at the first record whose length
  runs past EOF or whose CRC does not match, and recovery truncates the file
  there. [`Wal.TornTailAtEveryByteOffset` cuts the file at every byte offset
  and checks exactly the complete records come back.]
- **Never replay past corruption.** If a record in the middle is corrupt, the
  records after it are not trusted, because they might depend on it.
  [`Wal.CorruptedRecordStopsReplay`]
- **Each record carries its first doc id.** Replay can skip records already in
  a segment and detect gaps. [`Engine.CrashBetweenSegmentWriteAndWalDeleteDoesNotDuplicate`]
- **One WAL file per memtable.** When the memtable is frozen the WAL rotates
  (`wal-<seq>.log`). After that memtable becomes a segment, its WAL files are
  deleted. The WAL therefore holds only data that is not yet in a segment, and
  its size stays bounded.
- Decoding is bounds-checked (`codec::Reader`): corrupt lengths can never
  cause an out-of-bounds read. [`Wal.DecodeRejectsGarbageWithoutCrashing`]

*Why CRC-32C:* it catches torn and bit-flipped records, it is the checksum
LevelDB, RocksDB and ext4 use, and a table-driven implementation is far
faster than the disk. It is not a cryptographic hash and does not need to be.

## 4. Memtable and tokenizer

The memtable (`InvertedIndex`) is a hash map `term → sorted vector<DocId>`,
plus maps for `service` and `project`, six level lists, the documents, and a
dense timestamp array. One readers-writer lock protects it: queries share it,
the writer takes it exclusively once per group commit.

**Tokenizer:** lowercase ASCII; a token is a run of `[A-Za-z0-9_.-]` with
leading and trailing `.`/`-` trimmed. Keeping `.`, `-` and `_` inside tokens
means `user-svc`, `db.query`, `req_id` and `10.0.0.12` are each one
searchable token, which is what people paste into a log search box. The
trade-off: `user` does not match `user-svc`, and non-ASCII words are not
indexed (they act as separators).

**No positions are stored**, so phrase queries are not supported: `"a b"`
means `a AND b`. Positions would roughly double the postings size.

## 5. Segment format

```
[magic "LLSEG001"]
[doc block]    per doc: u32 crc32c(body) + body (same encoding as the WAL entry)
[offset table] u64 file offset of each doc                         ┐
[ts table]     i64 timestamp of each doc                           │ "meta" region,
[dictionary]   sorted keys: varint len, key, varint count,         │ read into RAM
               varint postings offset, varint postings length      │ at open,
[postings]     per key: varint deltas between consecutive ids      ┘ CRC-checked
[footer]       section offsets, base id, count, min/max ts,
               crc32c(meta), version, magic "LLSEGEND"   (88 bytes)
```

- **One sorted dictionary for everything.** Keys carry a one-byte namespace:
  `t`+term, `l`+level, `s`+service, `p`+project. Lookup is a binary search.
- **Delta + varint postings.** Ids in a list are increasing, so the gaps are
  small and most take one byte instead of eight.
  [`Segment.PostingsAreCompressed`]
- **What lives in RAM.** The dictionary, the compressed postings and 16 bytes
  per doc (offset + timestamp) are loaded at open. Matching, counting, time
  filtering and the histogram never touch the disk. Only the final top-K
  documents are read, with positional reads. For 1M lines that is about
  16 MB of tables plus the postings.
- **Checksums at two levels.** The meta region is verified at open; each
  document has its own CRC, verified when it is read. Verifying the whole
  doc block at open would make startup read every byte of every segment.
  [`Segment.DetectsCorruption`]
- **Atomic creation.** Write to `name.tmp`, `fsync`, `rename` to `name.seg`,
  then fsync the directory (POSIX). A crash leaves either no segment or a
  complete one; stray `.tmp` files are deleted at startup.
- **Safe deletion.** Segments are reference-counted. A merged-away segment is
  only *marked* obsolete; its file is removed when the last in-flight query
  releases it. [`Segment.ObsoleteFileDeletedWhenLastReferenceDrops`]

**Size, honestly.** With the synthetic dataset a 1M-line segment is 232 MB
against 169 MB of raw text, about 1.38×. The doc block stores messages
uncompressed (~185 MB), and each line has many unique high-cardinality tokens
(request ids, user ids, IPs, latencies), which produces ~1.3M dictionary keys
per 1M lines. The obvious next steps are block compression of the doc block
(e.g. zstd per 64 KB block) and not indexing pure-hex request ids.

## 6. Recovery

On startup:

1. Delete `*.tmp` files (half-written segments).
2. Open every `*.seg`, sort by `(base_id, -count)`, and keep a chain of
   segments that tile the id space. A segment whose range is *covered* by a
   larger one is a leftover from a merge that crashed before deleting its
   inputs, so it is discarded. A gap or a partial overlap is real corruption
   and startup fails loudly. [`Engine.RecoveryDropsSegmentsCoveredByMergedOne`]
3. Replay WAL files in sequence order into fresh memtables starting at
   `end of last segment`. Records below that id are skipped, torn tails are
   truncated, and a gap in ids stops replay. [`Engine.RecoversFromWalAfterCrash`,
   `Engine.TornWalTailIsTruncatedOnRecovery`]

**What a crash at each point leaves behind:**

| Crash point | Outcome after restart |
|---|---|
| during WAL `write()` | torn record truncated; that batch was never ACKed |
| after fsync, before ACK | batch replayed; the client may retry, giving a duplicate (at-least-once) |
| while writing `seg.tmp` | `.tmp` deleted, WAL replayed |
| after segment rename, before WAL delete | WAL records skipped by id, no duplicates |
| after merged rename, before inputs deleted | covered inputs discarded |

**A performance bug the benchmark found.** The first version replayed the
whole WAL into one memtable. With 1M lines that memtable held 1.3M unique
terms, and indexing slowed from ~128k to ~49k lines/s as its hash maps
outgrew the caches. Recovery took **21.4 s**. Replay now freezes a memtable
whenever it passes the normal size limit, exactly like live ingest. The
background flusher turns them into segments after startup. All replayed WAL
files are attached to the *last* memtable, so they are deleted only when every
replayed line is in a segment. Recovery of the same 1M-line WAL now takes
**~5.9 s**. [`Engine.RecoveryRotatesMemtablesAndKeepsWalUntilAllFlushed`]
In normal operation the WAL holds at most about one memtable of data
(64 MB by default), so the 1M-line figure is a deliberate worst case:
"the flusher never ran".

## 7. Merging

Flushing creates one segment per memtable. More segments mean more
dictionary lookups per query, so a background thread merges once there are
more than `max_segments` (default 8).

- **Policy:** among all runs of `fan_in` (default 4) *adjacent* segments, merge
  the run with the smallest total size. Merging small segments first keeps
  write amplification low, in the spirit of size-tiered compaction. Only
  adjacent segments can merge, because segments must keep tiling the id space.
- **Doc blocks are copied byte-for-byte.** Records are self-contained, so
  merging copies the blocks in 4 MB chunks and shifts the offset table. No
  decoding or re-encoding is needed.
- **Postings:** a k-way merge over the sorted dictionaries. Inputs cover
  increasing id ranges, so the merged list for a key is simply the
  concatenation. [`Segment.MergeEqualsSingleBuild`, `Engine.CompactionPreservesResults`]
- Merging 1M lines into one segment took ~2.1 s in the benchmark.

There are no deletes. Logs are append-only, and retention would drop whole
segments by time range (not implemented, see §12).

## 8. Query execution

```
query    := or_expr?
or_expr  := and_expr ( OR and_expr )*
and_expr := unary ( [AND] unary )*          juxtaposition = AND
unary    := ( NOT | '-' ) unary | primary
primary  := '(' or_expr ')' | level:[op]VALUE | service:VALUE | word | "quoted"
```

Recursive-descent parser with errors that carry a character position (shown
in the UI). Inputs are bounded: 4,096 characters and 64 levels of nesting.
Keywords are uppercase so `and`, `or` and `not` stay searchable words.
`level:>=warn` expands to a set of levels at parse time.

Per query:

1. **Snapshot.** Copy the `shared_ptr`s to all segments and memtables (a few
   pointers, under a short mutex). For a memtable that is still growing, the
   query records its current size and clips every lookup to ids below it, so
   one query sees one consistent prefix. [`Search.MemtableSnapshotIsStableWhileGrowing`]
2. **Prune** sources by id range (tail mode) or by `[min_ts, max_ts]` against
   the requested time range. [`Search.PrunesSourcesOutsideTimeRange`]
3. **Evaluate** each remaining source in parallel on the thread pool:
   - AND: evaluate positive children, intersect **smallest list first**, then
     *subtract* NOT children instead of building their complement.
   - Intersection uses a linear merge, or **galloping** (exponential search)
     when one list is 32× or more longer than the other:
     O(small · log large).
   - OR: union. Bare NOT: `all \ child`.
4. Intersect with the **project** posting list: tenancy is enforced in the
   engine, not by rewriting the query string.
5. One pass over the matches: check the timestamp (from the in-RAM table),
   count, add to the histogram bucket, and keep the **top-K newest** in a
   bounded heap (O(n log k)).
6. Merge per-source results and read only the final K documents.

Correctness is checked against a brute-force oracle: 400 random nested
queries over 3,000 documents, on both a memtable and a segment.
[`QueryEval.RandomQueriesMatchOracle`]

**Latency, honestly:** most single-segment queries over 1M lines take ~3.5–5 ms
at p50. "Match all, newest 100" is the slowest (~18 ms) because it
materialises a 1M-element list before the heap. A recency-ordered shortcut,
walking segments newest-first and stopping early, would fix the common "no
filter" case. Where the ~3.5 ms floor of selective queries goes (decoding
postings, 100 positional reads, JSON) has not been profiled yet.

## 9. Concurrency model

| Lock | Protects | Held during |
|---|---|---|
| memtable `SharedMutex` | one memtable | writer: one group's `add_batch`; readers: one lookup |
| `writer_mu_` | WAL handle, active memtable pointer | one group commit, memtable rotation |
| `state_mu_` | lists of memtables and segments, published snapshot | pointer copies only (never I/O) |
| `flush_mu_` / `merge_mu_` | one flush / one merge at a time | the whole flush / merge |
| `bg_mu_` | background thread wake-ups | condition-variable waits |

Lock order is always `writer_mu_ → state_mu_ → bg_mu_`. An early version had
the flusher's wait predicate take `state_mu_` while holding `bg_mu_`, which
inverts the order. It now reads an atomic mirror of the frozen-memtable
count instead.

**A platform bug found by repetition:** the concurrent index test passed
hundreds of times, then crashed with heap corruption about once in 50
full-suite runs on Windows. A gdb backtrace showed two writers inside
`add_locked` at once. MinGW's `std::shared_mutex` is built on winpthreads'
`pthread_rwlock`, which lost exclusivity under contention. `SharedMutex` now
uses the native Windows SRWLOCK there and `std::shared_mutex` elsewhere. CI
runs the suite under ThreadSanitizer, and the concurrency tests repeat
(`ctest --repeat until-fail:3`).

## 10. Network protocol

```
| length: u32 LE (= 1 + payload) | type: u8 | payload |
```

INGEST (`0x01`) is binary and reuses the WAL entry encoding, because it is the
hot path. QUERY (`0x02`) and STATS (`0x03`) use JSON: they are small,
debuggable with a hex dump, and the gateway is JavaScript. Responses are
`type | 0x80`, or `0xFF` with `{"code","error"}`. A connection carries one
request at a time; clients get concurrency from a connection pool. Frame
length is capped at 32 MB and checked before allocating. An invalid frame
closes the connection, because the stream cannot be resynchronised.
Application errors (for example a bad query) do not close it.
[`Server.*`, plus `gateway/test/engine.integration.test.ts`, which runs the
TypeScript client against the real binary]

gRPC was the alternative. It was not used because it adds a large dependency
and code generation to both sides, while the protocol has four messages.

## 11. Gateway

- **Auth:** bcrypt (cost 10) password hashes; HS256 JWTs with the algorithm
  pinned on verify; the same error for unknown email and wrong password.
- **API keys:** `ll_` + 32 random bytes. Only a SHA-256 hash is stored, and the
  plaintext is shown once. A fast hash is fine here, unlike for passwords,
  because the key has 256 bits of entropy. It also turns the lookup into an
  indexed equality match.
- **Tenancy:** every project route checks membership and returns 404 (not 403)
  to non-members, so project ids cannot be probed. Ingest stamps the *key's*
  project on every line, and search passes the project as a separate field
  that the engine intersects.
- **Rate limiting:** a fixed-window counter in Redis (`INCR` plus `PEXPIRE NX`
  in a `MULTI`), per API key for ingest, per user for the API and per IP for
  auth. It is shared across gateway replicas. The trade-off against a sliding
  window: a client can burst up to 2× at a window boundary. If Redis is down
  the limiter fails **open**, because ingest availability matters more than
  strict limits.
- **Live tail:** WebSocket; the server polls the engine with an `after_id`
  cursor every second. This reuses the normal query path, survives engine
  restarts, and cannot drop or duplicate lines. The cost is up to one poll
  interval of latency and one query per socket per second. Engine-side
  push subscriptions are the scalable alternative.
- **Alerts:** "count of `query` in the last N seconds `<op>` threshold",
  evaluated every 30 s. A Redis `SET NX PX` lock means one replica evaluates
  per tick. Only state *transitions* create an event and call the webhook.
- **Validation:** Zod schemas on every body. Stored queries (saved queries and
  alert rules) are validated by the engine's own parser before being saved.

## 12. Known limitations

- Single node: no replication, so durability is one disk's.
- No retention or TTL yet. The design would drop whole segments whose
  `max_ts` is older than the retention window.
- No phrase or positional queries, no prefix or wildcard queries. (Prefix is
  easy on segments with the sorted dictionary, harder on the hash-map
  memtable.)
- The doc block is not compressed: the index is ~1.38× raw on the synthetic
  dataset.
- Flushing copies the memtable (`export_sorted`) before writing, so peak
  memory during a flush is about 2× one memtable.
- Doc ids travel as JSON numbers, which are exact only up to 2^53 in
  JavaScript. That is about 9 quadrillion lines, fine for this project, and
  noted anyway.
- Benchmarks were run on a Windows laptop. Linux numbers, where `fdatasync`
  and `pread` behave differently, have not been measured.
