#pragma once

#include "sim/strategy.h"
#include "sim/types.h"

#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace sim {

// Preallocated log2-bucket histogram for nanosecond latencies (zero heap allocations).
class LatencyHistogram {
public:
    void record(std::uint64_t ns) noexcept {
        const std::size_t bucket = (ns == 0) ? 0 : static_cast<std::size_t>(std::bit_width(ns));
        const std::size_t clamped = bucket < buckets_.size() ? bucket : (buckets_.size() - 1);
        ++buckets_[clamped];
        ++count_;
        if (ns < minNs_) minNs_ = ns;
        if (ns > maxNs_) maxNs_ = ns;
    }

    [[nodiscard]] std::uint64_t count() const noexcept { return count_; }
    [[nodiscard]] std::uint64_t minNs() const noexcept { return count_ == 0 ? 0 : minNs_; }
    [[nodiscard]] std::uint64_t maxNs() const noexcept { return maxNs_; }

    // Upper-bound estimate in nanoseconds for percentile p in [0.0, 1.0].
    [[nodiscard]] std::uint64_t percentile(double p) const noexcept;

private:
    std::array<std::uint64_t, 65> buckets_{};
    std::uint64_t count_{0};
    std::uint64_t minNs_{std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t maxNs_{0};
};

struct EquityPoint {
    Timestamp ts{};
    double equity{};
    double realized{};
    double unrealized{};

    bool operator==(const EquityPoint&) const = default;
};

struct ReportSummary {
    std::uint64_t eventsProcessed{0};
    std::uint64_t ordersSubmitted{0};
    std::uint64_t ordersAccepted{0};
    std::uint64_t fillsCount{0};
    double fillRate{0.0};
    double totalPnlTicks{0.0};
    double realizedPnlTicks{0.0};
    double unrealizedPnlTicks{0.0};
    double maxDrawdownTicks{0.0};
    double sharpeLike{0.0};
    std::uint64_t p50Ns{0};
    std::uint64_t p99Ns{0};
    std::uint64_t p999Ns{0};
    double wallSeconds{0.0};
    double eventsPerSec{0.0};
};

class Reporter {
public:
    static ReportSummary computeSummary(const std::vector<EquityPoint>& curve,
                                        const LatencyHistogram& latHist,
                                        std::uint64_t eventsProcessed,
                                        std::uint64_t ordersSubmitted,
                                        std::uint64_t ordersAccepted, std::uint64_t fillsCount,
                                        double totalPnl, double realizedPnl, double unrealizedPnl,
                                        double wallSeconds);

    static void writeFiles(const std::string& outDir, const SymbolTable& symbols,
                           const std::vector<StrategyFill>& fills,
                           const std::vector<EquityPoint>& curve, const ReportSummary& summary);
};

}  // namespace sim
