# Trading System Simulator (`sim`)

A deterministic, low-latency **C++20** market-replay and strategy-execution simulator built around a data-oriented limit order book, pre-trade risk engine, simulated venue latency model, and lock-free SPSC I/O pipeline. Designed to exercise and measure core quantitative systems engineering: cache-friendly memory layouts, zero hot-path heap allocations, bitwise determinism, exact PnL accounting, and differential fuzz testing.

---

## Quick Start

```powershell
# 1. Configure & build (Release, C++20)
cmake -S . -B build
cmake --build build --config Release

# 2. Run the full Catch2 test suite (19 tests incl. 200-seed book fuzzing & SPSC concurrency)
ctest --test-dir build -C Release --output-on-failure

# 3. Generate 1M seeded synthetic events and replay with MarketMaker (threaded SPSC I/O)
.\build\Release\gen_data.exe --events 1000000 --seed 42 --symbols 4 --out data\generated\run1.csv
.\build\Release\replay.exe --strategy mm --input data\generated\run1.csv --seed 42 --out data\generated\out_mm --threaded
```

### Example Output
```text
Strategy=mm [threaded] | Events=1000000 | Throughput=2012128 ev/s | p50=511ns p99=2047ns p99.9=16383ns
Orders=457066/553564 | Fills=9723 (fill_rate=2.13%) | TotalPnL=-997195.00 (Realized=-996237.68, Unrealized=-957.32) | MaxDD=1000020.00 | SharpeLike=-15.28
```
*(Synthetic GBM random walks have zero predictive edge; honest negative PnL under spread/adverse-selection noise is expected.)*

---

## Architecture

```text
  CSV Market Data  -->  [Reader Thread (optional --threaded)]  -->  Lock-Free SPSC Queue (alignas(64))
                                                                                |
                                                                                v
               +-------------- [ Engine Loop: Single-Threaded, Deterministic ] ---------------+
               |  For each market event (ts_i) in monotone nanosecond order:                  |
               |    1. Advance simulated clock: now = ts_i                                    |
               |    2. Interleave due venue arrivals & fill returns via (arrive, seq) heaps   |
               |    3. Apply market event (Add / Cancel / Trade) to flat-ladder OrderBook     |
               |    4. Notify Strategy via const BookView + fixed-capacity OrderSink (64)     |
               |    5. Validate StrategyOrders in RiskChecker -> enqueue with LatencyModel    |
               |    6. Update Portfolio (integer cash + average-cost realized/unrealized PnL) |
               +------------------------------------------------------------------------------+
                                                                                |
                                                                                v
                                  [Reporter / LatencyHistogram]  -->  fills.csv, equity.csv, summary.txt
```

### Key Design Decisions (See [docs/DESIGN.md](docs/DESIGN.md))
- **Simulated Nanosecond Clock & Custom PRNG:** All latency jitter and requote throttles use simulated timestamps and a custom `SplitMix64` + Box-Muller generator (`include/sim/rng.h`), avoiding cross-STL divergence in `std::normal_distribution`.
- **Single-Writer Deterministic Core:** Zero mutexes inside the simulation loop; concurrency is isolated to an optional reader thread connected via a lock-free `SpscQueue<MarketEvent, 65536>` (`acquire`/`release` atomics + cache-line padding), producing **byte-identical** outputs (`SHA-256` verified on `fills.csv` and `summary.txt`).
- **Data-Oriented `OrderBook` (`v0.2`):** Replaced node-based `std::map + std::list + std::unordered_map` (`v0.1`) with a contiguous intrusive order pool, flat open-addressing hash map (`OrderId -> nodeIdx`), and a 16,384-tick direct-indexed price ladder with automatic overflow fallback.
- **Pre-Trade Risk & Kill Switch:** Tracks in-flight + resting same-side exposure so rapid order bursts cannot breach `maxPosition`; trips a kill switch cancelling all resting orders when PnL falls below `-maxLossTicks`.

---

## Benchmarks & Optimization Progression

**Methodology:** Fixed seeded dataset (`1,000,000` events, `4` symbols, `--seed 42`), Windows x86-64, MSVC 19.44 (`/O2`, C++20 Release). Latency measured via preallocated 65-bucket log2 `LatencyHistogram` sampled 1-in-16 events; hot-path allocations verified via global counting `operator new` in `bench_engine` after 1,000-event warmup.

| Version & Mode | Throughput (events/s) | p50 (ns) | p99 (ns) | p99.9 (ns) | Hot-Path Allocs |
| --- | ---: | ---: | ---: | ---: | ---: |
| `v0.1` `std::map + std::list` (`mm`, single-thread CSV) | 787,253 | 511 | 4,095–8,191 | 16,383 | per-order heap |
| `v0.2` intrusive pool + flat ladder (`mm`, single-thread CSV) | **1,038,068** | 511 | 4,095 | 16,383 | — |
| `v0.2` flat ladder + **SPSC `--threaded` CSV** (`mm`) | **2,012,128** | 511 | **2,047** | 16,383 | byte-identical to single |
| `v0.2` Engine-only (`Noop`, preloaded RAM) | **7.76M – 9.74M** | 127–255 | **511–1,023** | 2,047–4,095 | **`0`** (over 999K events) |
| `v0.2` Engine-only (`EmaCrossover`, preloaded RAM) | **4.77M – 5.79M** | 255 | **511–1,023** | 4,095–8,191 | — |
| `v0.2` Engine-only (`MarketMaker`, static vs. virtual) | **1.43M – 2.20M** | 511 | 4,095 | 8,191 | — |

Run benchmarks locally:
```powershell
.\build\Release\bench_engine.exe data\generated\run1.csv
```

---

## Testing & Verification Summary

- **19/19 Catch2 Tests Passing** with zero compiler warnings (`/W4 /permissive-` on MSVC; `-Wall -Wextra -Wpedantic -Wconversion -Wshadow` on GCC/Clang in `.github/workflows/ci.yml`):
  - **200-Seed Differential Book Fuzzing:** `100,000` random Add/Cancel/Reduce operations verified bit-for-bit against an $O(N)$ `RefBook` on fills, top-of-book, order counts, and depth.
  - **Portfolio Accounting Invariant:** Hand-computed long/short/average-cost/flip-through-zero unit tests + `5,000`-step multi-symbol fuzz asserting `realized + unrealized == equity - initial_equity`.
  - **Risk & Kill Switch:** Boundary tests (`limit` allowed, `limit + 1` blocked), in-flight position projection, and live order cancellation on kill-switch trip.
  - **Latency, Determinism & Concurrency:** Exact nanosecond arrival/delivery verification, `500,000`-item SPSC FIFO stress test, and byte-identical single-threaded vs. threaded replay verification.
- **Sanitizers & CI:** GitHub Actions matrix builds GCC-13 Release and Clang-17 Debug with `-DSIM_SANITIZE=ON` (`ASan + UBSan`).

---

## Limitations & Honest Caveats
- **Fill Model & Market Impact:** Strategy limit orders rest in the live `OrderBook` with FIFO queue priority, but replayed market events do not react to our quotes (no adverse market impact or queue-jumping by other participants). In real backtests, this tends to overstate passive fill profitability.
- **Synthetic Data:** `gen_data` generates a seeded GBM mid-price with Poisson order flow for deterministic systems testing and benchmarking, not alpha research.
- **Optional Plotting:** Run `python scripts/plot_report.py data/generated/out_mm/equity.csv` (requires `matplotlib`) to visualize equity and drawdown curves.

## Future Work
- Binary event log format (`mmap` zero-copy binary reader) to remove CSV parsing overhead completely.
- Per-level queue-position analytics and maker/taker fee schedules.
- Linux `perf stat` / `valgrind` / `TSan` automated benchmark regression script in CI.
