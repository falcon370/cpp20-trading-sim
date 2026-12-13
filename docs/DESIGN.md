# Trading System Simulator (`sim`) — Architecture & Design Document

**Author:** Pranav Napolean  
**Language:** C++20  
**Purpose:** Deterministic, low-latency market-replay and strategy-execution simulator built as a portfolio capstone for quantitative developer internships (Optiver, Jane Street, Tower Research, Graviton).

---

## 1. Goals & Non-Goals

### Goals
- **Bitwise Determinism:** Identical input stream + seed produces byte-identical fills, PnL curves, and summary metrics across repeated runs and platforms.
- **High Throughput & Low Tail Latency:** $\ge 10^6$ market events/sec single-threaded; per-event processing $p_{99} < 5\,\mu\text{s}$ (measured via preallocated log-bucket histogram).
- **Zero Hot-Path Allocations:** Zero heap allocations per event after warmup, verified programmatically via a global counting `operator new` test.
- **Exact Accounting & Risk Safety:** Integer-tick money/prices, verified PnL invariant ($\text{realized} + \text{unrealized} = \Delta\text{equity}$), and pre-trade risk limits accounting for in-flight orders plus a kill switch.
- **Verification Discipline:** Randomized differential fuzz testing of the fast `OrderBook` against a naive reference implementation, plus ASan/UBSan/TSan and `-Wall -Wextra -Wpedantic -Wconversion` cleanliness.

### Non-Goals (Frozen Scope)
- No live exchange connectivity (FIX/ITCH/OUCH wire protocols) or real-money execution.
- No multi-asset portfolio optimization, options Greeks, or ML alpha research — synthetic random walks have no edge; the objective is **systems engineering, realistic fill mechanics, determinism, and speed**.
- No GUI; reporting outputs clean `report.csv` and `summary.txt` (with optional Python plotting script).

---

## 2. System Architecture

```text
  market data file  -->  [Reader / Parser]  -->  Sequenced, Timestamped Event Stream
                                                       |
                                                       v
               +-------------- [ Engine Loop: Single-Threaded, Deterministic ] ---------------+
               |  For each market event (ts_i) in non-decreasing timestamp order:             |
               |    1. Advance simulated clock: now = ts_i                                    |
               |    2. Deliver all due pending strategy actions (arrive <= now) to Venue      |
               |    3. Apply market event (Add / Cancel / Trade) to OrderBook[sym]            |
               |    4. Notify Strategy via const BookView + preallocated OrderSink            |
               |    5. Route emitted StrategyOrders -> RiskChecker -> Pending Min-Heap        |
               |    6. Deliver due Venue Fills -> Strategy::onFill + Portfolio PnL update     |
               +------------------------------------------------------------------------------+
                                                       |
                                                       v
                                  [Reporter / Metrics] --> report.csv, summary.txt
```

---

## 3. Explicit Key Design Decisions

1. **Simulated Time (Never Wall Clock):** Events carry `int64_t` nanosecond timestamps. All latency delays, requote throttles, and equity snapshots run off simulated time so runs are 100% reproducible regardless of CPU load or OS scheduler jitter.
2. **Single-Threaded Deterministic Core (Single-Writer Principle):** The core simulation loop runs on one thread with zero mutexes, zero race conditions, and deterministic tie-breaking (`(arrive_ts, seq_id)`). Concurrency is isolated strictly to *off-core I/O* (reader/parser thread $\to$ lock-free SPSC ring buffer $\to$ engine thread $\to$ reporter).
3. **Static Polymorphism (`template <typename Strategy> Engine`) — Benchmarked Against Virtual Dispatch:** Primary `Engine<Strategy>` uses compile-time polymorphism to eliminate indirect virtual calls on the hot path and allow inlining of `onBook`/`onFill`. We will also benchmark a `virtual IStrategy` wrapper in `bench/` to quantify the real nanosecond delta.
4. **Strict Ownership & Zero-Allocation Views:** `Engine` owns all `OrderBook` instances and `Portfolio`. Strategies receive a lightweight non-owning `BookView` (`const OrderBook*`) and append orders into a fixed-capacity stack/preallocated `OrderSink` (`std::array<StrategyOrder, 64>`).
5. **No Exceptions on the Hot Path:** Pre-trade rejections and malformed order actions return compact `enum class RiskResult : uint8_t` values. Exceptions are restricted strictly to startup, config, and file I/O parsing.
6. **Integer Ticks for Prices & Quantities:** `Price` and `Qty` are `int64_t` ticks/units. `double` is allowed only inside strategy math (EMA, skew) and offline reporting stats (Sharpe, drawdown).
7. **Cross-Platform Deterministic RNG:** Custom `SplitMix64` + Box-Muller normal generator in `rng.h`, avoiding `std::normal_distribution` / `std::uniform_real_distribution` whose output differs across `libstdc++`, `libc++`, and MSVC STL.
8. **Fill Simulation Honesty (Documented Bias):** Strategy limit orders are inserted into the live `OrderBook` with FIFO queue priority alongside replayed market events (Model B). Because historical/synthetic market participants do not react to our resting quotes (no adverse market impact), backtest PnL can still overstate live profitability—documented explicitly in reports.

---

## 4. Core Hot-Path Data Types

```cpp
using Timestamp = std::int64_t;   // nanoseconds since start of day
using Price     = std::int64_t;   // integer ticks
using Qty       = std::int64_t;
using OrderId   = std::uint64_t;
using SymbolId  = std::uint32_t;  // interned once at load time

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };

struct MarketEvent {
    Timestamp ts{};
    OrderId   id{};
    Price     price{};
    Qty       qty{};
    SymbolId  sym{};
    enum class Kind : std::uint8_t { Add, Cancel, Trade } kind{};
    Side      side{};
};
static_assert(sizeof(MarketEvent) <= 48); // 40 bytes on x86-64
```

---

## 5. Verification & Performance Plan

| Verification Layer | What It Proves |
| --- | --- |
| **Differential Book Fuzz Test** | $10^5$ random Add/Cancel/Reduce/Cross sequences match a naive `std::map` reference book on best bid/ask, depth, and exact fill streams after every single event. |
| **Portfolio Accounting Invariant** | Hand-computed long, short, average-cost partial close, and flip-through-zero unit tests + randomized fuzz verifying `realized + unrealized == equity - initial_equity` after every fill. |
| **Risk Boundary & Kill Switch Tests** | Every `RiskLimits` threshold tested at `limit` (allowed) and `limit + 1` (blocked), including in-flight pending quantity projection and kill-switch cancellation. |
| **Determinism & Zero-Alloc Test** | Two runs with identical seed diff cleanly (`0` byte delta); counting `operator new` asserts `0` allocations during the replay loop after warmup. |
| **Sanitizers & Benchmarks** | ASan + UBSan (and TSan for SPSC threaded I/O); Google Benchmark / CLI harness reporting throughput (events/sec) and latency (`p50`, `p99`, `p99.9`) before and after data-layout optimization. |
