#include "sim/report.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <stdexcept>

namespace sim {

std::uint64_t LatencyHistogram::percentile(double p) const noexcept {
    if (count_ == 0) return 0;
    const double clampedP = std::clamp(p, 0.0, 1.0);
    const auto target = static_cast<std::uint64_t>(std::ceil(clampedP * static_cast<double>(count_)));
    std::uint64_t acc = 0;
    for (std::size_t b = 0; b < buckets_.size(); ++b) {
        acc += buckets_[b];
        if (acc >= target) {
            if (b == 0) return 0;
            const std::uint64_t upper = (b >= 63) ? maxNs_ : ((1ULL << b) - 1ULL);
            return std::min(upper, maxNs_);
        }
    }
    return maxNs_;
}

ReportSummary Reporter::computeSummary(const std::vector<EquityPoint>& curve,
                                       const LatencyHistogram& latHist,
                                       std::uint64_t eventsProcessed, std::uint64_t ordersSubmitted,
                                       std::uint64_t ordersAccepted, std::uint64_t fillsCount,
                                       double totalPnl, double realizedPnl, double unrealizedPnl,
                                       double wallSeconds) {
    ReportSummary s;
    s.eventsProcessed = eventsProcessed;
    s.ordersSubmitted = ordersSubmitted;
    s.ordersAccepted = ordersAccepted;
    s.fillsCount = fillsCount;
    s.fillRate =
        ordersAccepted > 0 ? static_cast<double>(fillsCount) / static_cast<double>(ordersAccepted)
                           : 0.0;
    s.totalPnlTicks = totalPnl;
    s.realizedPnlTicks = realizedPnl;
    s.unrealizedPnlTicks = unrealizedPnl;
    s.p50Ns = latHist.percentile(0.50);
    s.p99Ns = latHist.percentile(0.99);
    s.p999Ns = latHist.percentile(0.999);
    s.wallSeconds = wallSeconds;
    s.eventsPerSec = wallSeconds > 0.0 ? static_cast<double>(eventsProcessed) / wallSeconds : 0.0;

    if (!curve.empty()) {
        double peak = curve.front().equity;
        double maxDd = 0.0;
        for (const auto& pt : curve) {
            if (pt.equity > peak) peak = pt.equity;
            const double dd = peak - pt.equity;
            if (dd > maxDd) maxDd = dd;
        }
        s.maxDrawdownTicks = maxDd;

        if (curve.size() >= 2) {
            const std::size_t n = curve.size() - 1;
            double sum = 0.0;
            double sumSq = 0.0;
            for (std::size_t i = 1; i < curve.size(); ++i) {
                const double r = curve[i].equity - curve[i - 1].equity;
                sum += r;
                sumSq += r * r;
            }
            const double mean = sum / static_cast<double>(n);
            const double var = std::max(0.0, (sumSq / static_cast<double>(n)) - mean * mean);
            const double sd = std::sqrt(var);
            if (sd > 1e-12) {
                s.sharpeLike = (mean / sd) * std::sqrt(static_cast<double>(n));
            }
        }
    }

    return s;
}

void Reporter::writeFiles(const std::string& outDir, const SymbolTable& symbols,
                          const std::vector<StrategyFill>& fills,
                          const std::vector<EquityPoint>& curve, const ReportSummary& summary) {
    namespace fs = std::filesystem;
    fs::create_directories(outDir);

    {
        std::ofstream fOut(fs::path(outDir) / "fills.csv", std::ios::binary);
        if (!fOut) throw std::runtime_error("Failed to open fills.csv for writing");
        fOut << "ts,client_id,sym,side,price,qty\n";
        for (const auto& f : fills) {
            fOut << f.ts << ',' << f.clientId << ',' << symbols.name(f.sym) << ','
                 << (f.side == Side::Buy ? 'B' : 'S') << ',' << f.price << ',' << f.qty << '\n';
        }
    }

    {
        std::ofstream eOut(fs::path(outDir) / "equity.csv", std::ios::binary);
        if (!eOut) throw std::runtime_error("Failed to open equity.csv for writing");
        eOut << "ts,equity,realized,unrealized\n";
        eOut << std::fixed << std::setprecision(4);
        for (const auto& pt : curve) {
            eOut << pt.ts << ',' << pt.equity << ',' << pt.realized << ',' << pt.unrealized << '\n';
        }
    }

    {
        std::ofstream sOut(fs::path(outDir) / "summary.txt", std::ios::binary);
        if (!sOut) throw std::runtime_error("Failed to open summary.txt for writing");
        sOut << std::fixed << std::setprecision(4);
        sOut << "events_processed: " << summary.eventsProcessed << "\n";
        sOut << "orders_submitted: " << summary.ordersSubmitted << "\n";
        sOut << "orders_accepted: " << summary.ordersAccepted << "\n";
        sOut << "fills_count: " << summary.fillsCount << "\n";
        sOut << "fill_rate: " << summary.fillRate << "\n";
        sOut << "total_pnl_ticks: " << summary.totalPnlTicks << "\n";
        sOut << "realized_pnl_ticks: " << summary.realizedPnlTicks << "\n";
        sOut << "unrealized_pnl_ticks: " << summary.unrealizedPnlTicks << "\n";
        sOut << "max_drawdown_ticks: " << summary.maxDrawdownTicks << "\n";
        sOut << "sharpe_like: " << summary.sharpeLike << "\n";
    }
}

}  // namespace sim
