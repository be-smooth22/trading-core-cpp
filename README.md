# Deterministic Low-Latency Trading Core (C++20)

ITCH feed handler, price-time matching engine, and a single-writer event log that
makes every run replayable bit-for-bit. Built and measured on an Apple M5 Pro;
Linux-only paths (io_uring, CPU pinning, NUMA, huge pages) are implemented
behind `#ifdef __linux__` but **not run here** (see RESULTS.md).

```
 UDP (MoldUDP64)        feed thread                                  matching thread
 ┌────────────┐   ┌──────────────────────────────┐   SPSC ring    ┌──────────────────┐
 │ kqueue /   │──▶│ Mold framing ─▶ seq tracker   │──▶ 64 B slots ─▶│ ITCH decode      │
 │ io_uring   │   │  (gap-fill / snapshot FSM)    │  (padded idx)  │ ─▶ order book    │
 └────────────┘   └──────────────────────────────┘                └──────────────────┘
                                                                           │
 gateway orders ──▶ EventLog (write-ahead, single writer) ──▶ Engine ──▶ fills, digest
                           ▲                                   │
                           └──────── tcreplay replay ──────────┘  same log ⇒ same digest
```

## Resume bullets, measured (details and caveats in RESULTS.md)

- ITCH-style binary feed decoder + UDP receiver (io_uring on Linux, kqueue here) with
  sequence-gap detection, snapshot recovery and zero-copy views: **200.7 M msgs/s
  (6.5 GB/s)** decoding 13.4 M real NASDAQ TotalView-ITCH 5.0 messages, single thread.
- Price-time matching engine (intrusive per-level lists, pooled allocation, no malloc on
  the hot path): **p50 26 ns / p99 250 ns / p99.9 416 ns per order over 10 M orders**
  (36.6 M orders/s un-instrumented).
- Single-writer event log: any bug reproduces bit-for-bit by replay (`tcreplay`;
  an injected bug fails at event 24,800 on record *and* on replay with the same digest);
  property-based tests (RapidCheck) on book invariants.
- Fixed false sharing across the SPSC ring (head/tail on one line → `alignas(128)`):
  **1.40x p99 round-trip gain (291 → 208 ns), 3.3x throughput (155 → 509 M items/s)**.
  NUMA pinning and `madvise(MADV_HUGEPAGE)` are Linux-only paths, not exercised here.

## Build, test, bench (5 commands)

```sh
make                 # cmake + ninja, Release, -O3 -march=native, fetches RapidCheck
make test            # googletest unit tests, RapidCheck properties, replay bit-exactness
make bench           # decoder, ring, 10M-order book latency, UDP feed demo, SVG plot
scripts/fetch_itch.sh                    # optional: 160 MB prefix of a real NASDAQ day
./build/tcreplay record --out run.log --inject-bug && ./build/tcreplay replay --in run.log --inject-bug
```

Dependencies: cmake, ninja, googletest (`/opt/homebrew`), Apple clang 21 (or any C++20
compiler). RapidCheck is fetched with `FetchContent`. Linux: `liburing` and `libnuma` are
picked up if present.

## Layout

| Path | What |
|---|---|
| `include/tc/itch.hpp` | ITCH 5.0 message views (zero-copy, big-endian on access), MoldUDP64 framing, encoder |
| `include/tc/receiver.hpp`, `src/receiver.cpp` | `UdpReceiver` with kqueue (macOS), io_uring multishot + provided buffers (Linux, untested), recvmmsg fallback |
| `include/tc/gapfill.hpp` | `SequenceTracker`: Synced → GapFill (retransmit) / SnapshotWait (snapshot, buffer live, drain from the right seq) |
| `include/tc/book.hpp` | order book / matching engine: pool, intrusive level FIFOs, 3-level price bitmap, open-addressing id map, invariant checker, bug-injection hook |
| `include/tc/ring.hpp` | SPSC ring, `Padded=false` (false sharing) / `Padded=true` (`alignas(128)`) |
| `include/tc/eventlog.hpp`, `src/eventlog.cpp` | append-only write-ahead log, reader |
| `include/tc/engine.hpp` | deterministic engine: matching book + feed book + logical clock + output digest |
| `include/tc/affinity.hpp`, `src/affinity.cpp` | `pin_this_thread` (pthread affinity + NUMA on Linux; QoS/affinity-tag hint on macOS), huge-page arena |
| `tools/` | `gen_itch`, `bench_decoder`, `bench_book`, `bench_ring`, `tcreplay`, `feed_demo` |
| `tests/` | gtest unit tests, `prop_book.cpp` RapidCheck properties |
| `results/` | JSON/CSV/SVG from the runs quoted in RESULTS.md |

## Design notes (the things worth defending in an interview)

**Why intrusive lists.** A price level is a FIFO of orders. With `std::list`/`std::deque`
every add and cancel is a heap allocation and a pointer chase to a node that lives
somewhere else. Here an `Order` is a 32-byte pool slot whose `prev`/`next` are 32-bit pool
indices: cancel is "hash-lookup, unlink two neighbours, push on the free list", and the
nodes are packed four per 128 B line. No allocator is touched after construction. Price
levels are a dense array indexed by tick (O(1) lookup), and a 64-ary bitmap gives the new
best bid/ask in three `clz`s when the touch empties, so there is no tree to rebalance.

**p99 vs p50.** p50 is what the pipeline costs when everything is in cache; p99 is what a
customer sees when a crossing order sweeps several levels, when the id map probes across a
cluster, or when the OS steals the core. The benchmark reports both plus p99.9 and the full
histogram; the p50 here is averaged over 16-order blocks because the macOS clock ticks every
41.67 ns (RESULTS.md explains), while p99/p99.9 are true per-order samples.

**The false-sharing story.** The first ring kept `head`, `tail` and their cached copies in
one 32-byte struct. The producer writes `head`, the consumer writes `tail`: every push
invalidated the line the consumer was spinning on and vice versa, so each side stalled on
a coherence miss per operation. Putting each index on its own 128-byte line
(`alignas(128)`, the M-series line size) is a one-line change that triples throughput and
takes 1.4x off the p99 round trip. `bench_ring` keeps both layouts so the effect is
reproducible, and `test_ring` asserts the padded layout.

**Replay.** The engine never reads a wall clock: time arrives as `Tick` records, orders as
`Order` records, market data as `Feed` records, and each is appended to the log *before* it
is applied (single writer, so the log is the total order). The engine's digest folds in every
fill, every status and the book state at ticks. `tcreplay replay` on the same log yields the
same digest; with `--inject-bug` a deliberately broken partial-cancel path fails the invariant
checker at the same event index on both runs. The log format is host-endian and
per-machine on purpose; it is a crash-dump, not a wire format.

**Gap fill vs snapshot.** Holes up to `max_gapfill` (64 here) are repaired by retransmit
requests while live messages are buffered; larger holes request a snapshot, drop every
buffered message the snapshot already covers, and drain the rest in sequence. New holes found
mid-recovery are requested too (watermark), so overlapping losses never deadlock. `feed_demo`
drops 0.5 % of packets on loopback, some in bursts, and the receiver-side book digest equals
the sender's.

## License

MIT, Shubhanshu Mishra.
