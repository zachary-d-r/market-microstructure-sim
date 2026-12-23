# Benchmarks

Three tools compare `OrderBook` (`BasicOrderBook<StandardStorage>`) with
`OptimizedOrderBook` (`BasicOrderBook<PooledStorage>`) on the same input:

| Tool | Measures | CSV layout |
| --- | --- | --- |
| `benchmark_replay` | Whole-stream throughput (events/s, avg ns/event) | one row per measured run per book |
| `benchmark_latency` | Per-event latency distribution (mean, median, p50 to p99.99) | one summary row per book, plus a `clock` row |
| `analyze_workload` | What the stream does to each book: event mix, rejections, depth, trades | long format, one row per metric per book |

`benchmark_locality` (vector vs list traversal) does not use a book and is unchanged.

All three share `benchmarks/bench_support.{hpp,cpp}` (library `mmsim_bench`):
option parsing, stream generation, replay counting, workload analysis and CSV
export. That code is unit-tested in `tests/test_bench_support.cpp`.

## Methodology

**Identical input.** Each tool calls `EventGenerator::generateEvents()`
exactly once with the configured `GeneratorConfig`. That returns a
`GeneratedWorkload` with two phases:
- `initialEvents`: `initialDepth` passive limit orders that populate the book.
- `measuredEvents`: the `events` events that are timed and analysed.

Both books get the same `GeneratedWorkload`. The generator is deterministic
for a given config, so the same flags reproduce both phases exactly (this is
tested). Sequence numbers continue from one phase into the next, and order
ids are unique across both.

**Identical initial state.** Every run, for every book, goes through the
same steps:
1. Construct a brand-new book. A pooled book is built as
   `OptimizedOrderBook(std::in_place, capacity)`, so its pool is allocated here.
2. Replay `initialEvents` into it with `bench::populateBook`. Every
   population event must be accepted without trading, or the tool stops with
   an error, because the book would not be in the intended state. That
   happens, for example, when `--capacity` is below `--initial-depth`.
3. Start the clock and replay `measuredEvents`.

Construction, population and destruction are all outside the timed region.

**Same work, or a warning.** The default capacity is
`initialDepth + events`, one slot per submission the book could see. At that
size the pool can never fill, so both books must accept, reject and trade
identically. `benchmark_replay` checks accepted, rejected and trade counts
plus the final resting-order and price-level counts. `benchmark_latency`
checks rejections. If they differ, the tool prints a
warning: the books did different work and the timings are not comparable.
Raise `--capacity`. The smallest safe capacity is the largest resting-order
count the stream reaches, plus one. `analyze_workload` prints that as
"Maximum active orders" (see `docs/pooled_storage.md`).

**Throughput (`benchmark_replay`).**
- Untimed warm-up runs come first (`--warmup`, default 2 per book).
- Then measured runs (`--runs`, default 10 per book). Each iteration
  alternates which book goes first, so neither one always runs on a warmer
  cache or turbo state.
- The timed region is the loop of `ReplayEngine::processEvent` calls only.
- Reported per book: per-run elapsed time, throughput and ns/event, plus
  mean, median, min, max and standard deviation (with two or more runs).
- The comparison uses the ratio of median throughputs (pooled / standard).

**Latency (`benchmark_latency`).**
- Each `processEvent` call is bracketed by two `steady_clock::now()` calls.
- The clock's own overhead (back-to-back `now()` pairs, 1,000,000 samples)
  is reported separately. It is *not* subtracted, so per-event numbers include
  about one clock-pair of overhead.
- Warm-up runs are discarded. One measured run per book is reported, with
  standard book first, then pooled.
- `--runs` is ignored here.

**Workload analysis (`analyze_workload`).** Not a timing tool. Each book is
analysed in two phases on the same book: first the initial population, then
the measured events. The measured-phase depth statistics therefore start from
the populated book (shown as "Resting orders at start") and do not include
the population. The initial phase is skipped when `--initial-depth` is 0.
- Event-type counts and proportions come from the stream.
- Accepted and rejected counts come from each book (`OrderResult::orderAccepted`).
- Depth (resting orders and price levels) is sampled after every event.
  "Empty book events" counts events after which no orders rest.
- Trades, traded quantity, events producing trades and the maximum trades per
  event come from `OrderResult::trades`.

**Build.** Timings only mean something from the `benchmark` preset
(`build/benchmark`). It is Release with `-O3 -DNDEBUG` on every target,
including `mmsim_lob` and `mmsim_bench`. Sanitizers, tests, LTO,
`-march=native` and fast-math are all off. Benchmarks built in other presets
compile and run, but CMake prints a note that the timings are not
representative.

**Noise.** Close other heavy programs and keep the machine on AC power. Prefer
`--runs 10` or more and compare medians. On Linux, pinning with
`taskset -c 2` can help. On macOS, results vary with thermal state, so repeat
and compare.

## Options (all three tools)

```
--seed N  --events N
--limit-weight N  --cancel-weight N  --modify-weight N  --market-weight N
--buy-probability N  --min-price N  --max-price N  --min-quantity N  --max-quantity N
--passive-pricing on|off
--min-buy-price N  --max-buy-price N  --min-sell-price N  --max-sell-price N
--initial-depth N  --target-depth N
--book standard|pooled|both     (default both)
--capacity N                    (default: initial depth + number of events)
--warmup N  --runs N            (default 2 and 10)
--csv PATH                      (writes CSV; creates parent directories)
--help
```

Defaults for the workload flags are whatever `GeneratorConfig` defaults to;
the tools do not change them. The generator validates the combination. For
example, `--initial-depth` needs `--passive-pricing on`, and the buy range
must end below the sell range.

`--passive-pricing` also accepts `true`/`false` and `1`/`0`. `--target-depth 0`
turns state-dependent event selection off. Invalid values (unknown flags, non-numbers,
out-of-range numbers) are refused with an error and the usage text.

## Reproduction

Build (from the repository root):

```bash
cmake --preset benchmark
cmake --build --preset benchmark
```

Run with the default workload (seed 42, 1,000,000 events) and write CSV to
`results/` (which git ignores):

```bash
./build/benchmark/benchmarks/benchmark_replay  --csv results/replay.csv
./build/benchmark/benchmarks/benchmark_latency --csv results/latency.csv
./build/benchmark/benchmarks/analyze_workload  --csv results/workload.csv
```

### Final experiments: populated book with depth feedback

These use the same workload for all three tools: passive pricing, 1,000
resting orders before timing starts, a depth target of 1,000, and 1,000,000
measured events.

```bash
# An array, so it works in zsh (the macOS default) and bash.
W=(--seed 42 --events 1000000 --passive-pricing on --initial-depth 1000 --target-depth 1000)
./build/benchmark/benchmarks/analyze_workload  "${W[@]}" --csv results/workload_populated.csv
./build/benchmark/benchmarks/benchmark_replay  "${W[@]}" --warmup 2 --runs 10 --csv results/replay_populated.csv
./build/benchmark/benchmarks/benchmark_latency "${W[@]}" --warmup 2 --csv results/latency_populated.csv
```

To find the smallest pool that still matches `OrderBook`, read
"Maximum active orders" across both phases in the `analyze_workload` output.
Then rerun with `--capacity` set to that number plus 1.

Other examples:

```bash
# A different seed, a smaller stream, more measured runs
./build/benchmark/benchmarks/benchmark_replay --seed 7 --events 200000 --runs 20

# A deliberately small pool: shows extra rejections and the not-comparable warning
./build/benchmark/benchmarks/analyze_workload --capacity 4
./build/benchmark/benchmarks/benchmark_replay --capacity 4

# Only one implementation
./build/benchmark/benchmarks/benchmark_latency --book pooled --capacity 100000
```

Run the support-library tests (debug build):

```bash
cmake --preset debug
cmake --build --preset debug
ctest --preset debug -R 'Bench|EventGenerator'
```

## CSV columns

`benchmark_replay`:
`book,capacity,seed,initial_depth,events,run,elapsed_ms,throughput_events_per_sec,avg_ns_per_event,accepted,rejected,trades,final_active_orders,final_price_levels`

`benchmark_latency`:
`book,capacity,seed,initial_depth,events,rejected,samples,mean_ns,median_ns,min_ns,max_ns,stddev_ns,p50_ns,p90_ns,p95_ns,p99_ns,p99_9_ns,p99_99_ns`

`analyze_workload`: `book,capacity,seed,phase,events,metric,value`. Here
`phase` is `initial` or `measured`, and `events` is the size of that phase.
The metric names are:
- Book state at the start of the phase: `start_active_orders`, `start_price_levels`
- Event counts: `limit_submits`, `market_submits`, `cancels`, `modifies`
- Event shares: `limit_pct`, `market_pct`, `cancel_pct`, `modify_pct`
- Rejections: `limit_rejected`, `market_rejected`, `cancel_rejected`,
  `modify_rejected`, `rejected_total`
- Depth: `avg_active_orders`, `max_active_orders`, `avg_price_levels`,
  `max_price_levels`, `empty_book_events`, `final_active_orders`,
  `final_price_levels`
- Trades: `trades`, `traded_quantity`, `events_with_trades`,
  `max_trades_per_event`

In the replay and latency CSVs, `events` counts measured events only, and `initial_depth` is
the number of population events replayed before timing. `capacity` is empty
for the standard book. `benchmark_latency` uses `clock`
as the `book` value for its clock-overhead row. All CSV fields are quoted
per RFC 4180 when needed.
