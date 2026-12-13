#pragma once

#include "sim/events.h"
#include "sim/latency.h"
#include "sim/order_book.h"
#include "sim/portfolio.h"
#include "sim/report.h"
#include "sim/risk.h"
#include "sim/rng.h"
#include "sim/strategy.h"
#include "sim/types.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <queue>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sim {

struct EngineStats {
    std::uint64_t eventsProcessed{0};
    std::uint64_t ordersSubmitted{0};
    std::uint64_t ordersAccepted{0};
    std::uint64_t cancelsSubmitted{0};
    std::uint64_t fillsCount{0};
    bool killSwitchTriggered{false};
    std::array<std::uint64_t, static_cast<std::size_t>(RiskResult::Count)> rejectCounts{};

    [[nodiscard]] std::uint64_t rejectCount(RiskResult r) const noexcept {
        return rejectCounts[static_cast<std::size_t>(r)];
    }
};

// Single-threaded, deterministic simulation engine using static polymorphism for Strategy.
template <typename Strategy>
class Engine {
public:
    static constexpr OrderId kStrategyOrderBit = (1ULL << 63);

    Engine(Strategy strat, RiskLimits limits, LatencyModel latency, std::size_t nSymbols,
           std::uint64_t seed = 42, std::int64_t initialCashTicks = 0,
           std::uint64_t equitySampleEvery = 1000)
        : strat_(std::move(strat)),
          risk_(limits),
          lat_(latency),
          rng_(seed),
          books_(nSymbols),
          portfolio_(nSymbols, initialCashTicks),
          marks_(nSymbols, 0.0),
          hasMark_(nSymbols, false),
          pendingBuyQty_(nSymbols, 0),
          pendingSellQty_(nSymbols, 0),
          equitySampleEvery_(equitySampleEvery) {
        fillBuf_.reserve(64);
        equityCurve_.reserve(4096);
    }

    template <typename Source>
    void run(Source& events) {
        const auto runStart = std::chrono::steady_clock::now();
        while (auto ev = events.next()) {
            const bool sampleLat = ((stats_.eventsProcessed & 15ULL) == 0ULL);
            const auto t0 =
                sampleLat ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

            stepTo(ev->ts);
            applyMarketEvent(*ev);
            updateMark(ev->sym);

            if (!risk_.isKilled() && risk_.shouldKill(currentTotalPnl())) {
                triggerKillSwitch();
            }

            strat_.onBook(BookView(books_[ev->sym]), ev->sym, now_, sink_);
            routeStrategyOrders();
            ++stats_.eventsProcessed;

            if (sampleLat) {
                const auto t1 = std::chrono::steady_clock::now();
                const auto ns = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
                latencyHist_.record(ns);
            }

            if (equitySampleEvery_ > 0 && (stats_.eventsProcessed % equitySampleEvery_) == 0) {
                recordEquityPoint();
            }
        }
        flush();
        recordEquityPoint();
        const auto runEnd = std::chrono::steady_clock::now();
        lastWallSeconds_ = std::chrono::duration<double>(runEnd - runStart).count();
    }

    [[nodiscard]] const EngineStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const Portfolio& portfolio() const noexcept { return portfolio_; }
    [[nodiscard]] const Strategy& strategy() const noexcept { return strat_; }
    [[nodiscard]] const OrderBook& book(SymbolId sym) const noexcept { return books_[sym]; }
    [[nodiscard]] const std::vector<StrategyFill>& fills() const noexcept { return recordedFills_; }
    [[nodiscard]] const std::vector<EquityPoint>& equityCurve() const noexcept {
        return equityCurve_;
    }
    [[nodiscard]] const LatencyHistogram& latencyHistogram() const noexcept { return latencyHist_; }
    [[nodiscard]] double lastWallSeconds() const noexcept { return lastWallSeconds_; }
    [[nodiscard]] ReportSummary summary() const {
        return Reporter::computeSummary(
            equityCurve_, latencyHist_, stats_.eventsProcessed, stats_.ordersSubmitted,
            stats_.ordersAccepted, stats_.fillsCount, portfolio_.totalPnl(marks_),
            portfolio_.totalRealizedPnl(), portfolio_.totalUnrealizedPnl(marks_), lastWallSeconds_);
    }
    [[nodiscard]] const std::vector<double>& marks() const noexcept { return marks_; }
    [[nodiscard]] Timestamp now() const noexcept { return now_; }

    void triggerKillSwitch() {
        risk_.kill();
        stats_.killSwitchTriggered = true;
        // Cancel all resting strategy orders immediately at the venue.
        for (const auto& [venueId, info] : liveOrders_) {
            if (info.resting) {
                books_[info.sym].cancel(venueId);
            }
        }
        liveOrders_.clear();
        clientToVenue_.clear();
        std::fill(pendingBuyQty_.begin(), pendingBuyQty_.end(), 0);
        std::fill(pendingSellQty_.begin(), pendingSellQty_.end(), 0);
        // Clear any queued orders not yet delivered to venue.
        pendingToVenue_ = decltype(pendingToVenue_){};
    }

private:
    struct PendingOrder {
        Timestamp arrive{};
        std::uint64_t seq{};
        StrategyOrder order{};
        OrderId venueId{};

        bool operator>(const PendingOrder& rhs) const noexcept {
            return arrive != rhs.arrive ? arrive > rhs.arrive : seq > rhs.seq;
        }
    };

    struct PendingFill {
        Timestamp arrive{};
        std::uint64_t seq{};
        StrategyFill fill{};

        bool operator>(const PendingFill& rhs) const noexcept {
            return arrive != rhs.arrive ? arrive > rhs.arrive : seq > rhs.seq;
        }
    };

    struct LiveOrderInfo {
        OrderId clientId{};
        SymbolId sym{};
        Side side{};
        Qty remainingQty{};
        bool resting{false};
    };

    static bool isStrategyOrder(OrderId id) noexcept { return (id & kStrategyOrderBit) != 0; }

    void stepTo(Timestamp targetTs) {
        // Interleave due venue arrivals and due fill deliveries in strict timestamp order.
        while (true) {
            const bool hasOrder = !pendingToVenue_.empty() && pendingToVenue_.top().arrive <= targetTs;
            const bool hasFill = !pendingToStrategy_.empty() && pendingToStrategy_.top().arrive <= targetTs;
            if (!hasOrder && !hasFill) break;

            if (hasOrder && (!hasFill || pendingToVenue_.top().arrive <= pendingToStrategy_.top().arrive)) {
                PendingOrder po = pendingToVenue_.top();
                pendingToVenue_.pop();
                now_ = po.arrive;
                deliverOrderToVenue(po);
            } else {
                PendingFill pf = pendingToStrategy_.top();
                pendingToStrategy_.pop();
                now_ = pf.arrive;
                strat_.onFill(pf.fill, now_, sink_);
                routeStrategyOrders();
            }
        }
        now_ = targetTs;
    }

    void flush() {
        while (!pendingToVenue_.empty() || !pendingToStrategy_.empty()) {
            const bool hasOrder = !pendingToVenue_.empty();
            const bool hasFill = !pendingToStrategy_.empty();
            if (hasOrder && (!hasFill || pendingToVenue_.top().arrive <= pendingToStrategy_.top().arrive)) {
                PendingOrder po = pendingToVenue_.top();
                pendingToVenue_.pop();
                now_ = po.arrive;
                deliverOrderToVenue(po);
            } else {
                PendingFill pf = pendingToStrategy_.top();
                pendingToStrategy_.pop();
                now_ = pf.arrive;
                strat_.onFill(pf.fill, now_, sink_);
                routeStrategyOrders();
            }
        }
    }

    void adjustPendingExposure(SymbolId sym, Side side, Qty delta) noexcept {
        if (side == Side::Buy) {
            pendingBuyQty_[sym] += delta;
        } else {
            pendingSellQty_[sym] += delta;
        }
    }

    void deliverOrderToVenue(const PendingOrder& po) {
        if (po.order.action == StrategyOrder::Action::Cancel) {
            const auto cidIt = clientToVenue_.find(po.order.clientId);
            if (cidIt == clientToVenue_.end()) return;
            const OrderId venueId = cidIt->second;
            const auto liveIt = liveOrders_.find(venueId);
            if (liveIt == liveOrders_.end()) {
                clientToVenue_.erase(cidIt);
                return;
            }
            const LiveOrderInfo info = liveIt->second;
            if (info.resting) {
                books_[info.sym].cancel(venueId);
            }
            adjustPendingExposure(info.sym, info.side, -info.remainingQty);
            liveOrders_.erase(liveIt);
            clientToVenue_.erase(cidIt);
            updateMark(info.sym);
            return;
        }

        const auto liveIt = liveOrders_.find(po.venueId);
        if (liveIt == liveOrders_.end()) {
            // Cancelled before reaching the venue.
            return;
        }

        fillBuf_.clear();
        books_[po.order.sym].add(po.venueId, po.order.side, po.order.price, po.order.qty, fillBuf_);
        processVenueFills(po.order.sym);

        const auto postIt = liveOrders_.find(po.venueId);
        if (postIt != liveOrders_.end()) {
            postIt->second.resting = true;
        }
        updateMark(po.order.sym);
    }

    void applyMarketEvent(const MarketEvent& ev) {
        OrderBook& b = books_[ev.sym];
        fillBuf_.clear();
        if (ev.kind == MarketEvent::Kind::Add) {
            b.add(ev.id, ev.side, ev.price, ev.qty, fillBuf_);
            processVenueFills(ev.sym);
        } else if (ev.kind == MarketEvent::Kind::Cancel) {
            b.cancel(ev.id);
        } else if (ev.kind == MarketEvent::Kind::Trade) {
            if (ev.id != 0) {
                b.reduce(ev.id, ev.qty);
            }
        }
    }

    void processVenueFills(SymbolId sym) {
        for (const auto& f : fillBuf_) {
            handlePotentialStrategyFill(sym, f.makerId, f.price, f.qty);
            handlePotentialStrategyFill(sym, f.takerId, f.price, f.qty);
        }
    }

    void handlePotentialStrategyFill(SymbolId sym, OrderId venueId, Price px, Qty qty) {
        if (!isStrategyOrder(venueId)) return;
        const auto it = liveOrders_.find(venueId);
        if (it == liveOrders_.end()) return;

        LiveOrderInfo& info = it->second;
        portfolio_.onFill(sym, info.side, px, qty);
        adjustPendingExposure(sym, info.side, -qty);
        info.remainingQty -= qty;

        const StrategyFill sf{now_, info.clientId, sym, info.side, px, qty};
        recordedFills_.push_back(sf);
        ++stats_.fillsCount;

        const Timestamp deliverAt = now_ + lat_.sampleToStrategy(rng_);
        pendingToStrategy_.push(PendingFill{deliverAt, nextSeq_++, sf});

        if (info.remainingQty <= 0) {
            if (info.clientId != 0) {
                clientToVenue_.erase(info.clientId);
            }
            liveOrders_.erase(it);
        }
    }

    void routeStrategyOrders() {
        for (const StrategyOrder& o : sink_) {
            if (o.action == StrategyOrder::Action::Cancel) {
                ++stats_.cancelsSubmitted;
                const RiskResult rr = risk_.check(o, 0, 0, 0.0, 0, 0.0);
                if (rr != RiskResult::Ok) {
                    ++stats_.rejectCounts[static_cast<std::size_t>(rr)];
                    continue;
                }
                const Timestamp arrive = now_ + lat_.sampleToVenue(rng_);
                pendingToVenue_.push(PendingOrder{arrive, nextSeq_++, o, 0});
                continue;
            }

            ++stats_.ordersSubmitted;
            const double totalPnl = currentTotalPnl();
            if (!risk_.isKilled() && risk_.shouldKill(totalPnl)) {
                triggerKillSwitch();
            }

            const Qty pendingSigned =
                (o.side == Side::Buy) ? pendingBuyQty_[o.sym] : -pendingSellQty_[o.sym];
            const double mid = BookView(books_[o.sym]).mid();
            const auto openCount = static_cast<std::int64_t>(liveOrders_.size());

            const RiskResult rr = risk_.check(o, portfolio_.position(o.sym), pendingSigned, mid,
                                              openCount, totalPnl);
            if (rr != RiskResult::Ok) {
                ++stats_.rejectCounts[static_cast<std::size_t>(rr)];
                continue;
            }

            ++stats_.ordersAccepted;
            const OrderId venueId = kStrategyOrderBit | (nextVenueId_++);
            liveOrders_.emplace(venueId, LiveOrderInfo{o.clientId, o.sym, o.side, o.qty, false});
            if (o.clientId != 0) {
                clientToVenue_[o.clientId] = venueId;
            }
            adjustPendingExposure(o.sym, o.side, o.qty);

            const Timestamp arrive = now_ + lat_.sampleToVenue(rng_);
            pendingToVenue_.push(PendingOrder{arrive, nextSeq_++, o, venueId});
        }
        sink_.clear();
    }

    void updateMark(SymbolId sym) noexcept {
        const double m = BookView(books_[sym]).mid();
        if (!std::isnan(m)) {
            marks_[sym] = m;
            hasMark_[sym] = true;
        }
    }

    [[nodiscard]] double currentTotalPnl() const noexcept {
        return portfolio_.totalPnl(marks_);
    }

    void recordEquityPoint() {
        equityCurve_.push_back(EquityPoint{now_, portfolio_.equity(marks_),
                                           portfolio_.totalRealizedPnl(),
                                           portfolio_.totalUnrealizedPnl(marks_)});
    }

    Strategy strat_;
    RiskChecker risk_;
    LatencyModel lat_;
    SplitMix64 rng_;
    std::vector<OrderBook> books_;
    Portfolio portfolio_;
    OrderSink sink_;
    std::vector<OrderBook::Fill> fillBuf_;
    std::vector<double> marks_;
    std::vector<bool> hasMark_;
    std::vector<Qty> pendingBuyQty_;
    std::vector<Qty> pendingSellQty_;

    std::priority_queue<PendingOrder, std::vector<PendingOrder>, std::greater<PendingOrder>>
        pendingToVenue_;
    std::priority_queue<PendingFill, std::vector<PendingFill>, std::greater<PendingFill>>
        pendingToStrategy_;
    std::unordered_map<OrderId, LiveOrderInfo> liveOrders_;
    std::unordered_map<OrderId, OrderId> clientToVenue_;
    std::vector<StrategyFill> recordedFills_;
    std::vector<EquityPoint> equityCurve_;
    LatencyHistogram latencyHist_;
    std::uint64_t equitySampleEvery_{1000};
    double lastWallSeconds_{0.0};

    Timestamp now_{0};
    std::uint64_t nextSeq_{1};
    OrderId nextVenueId_{1};
    EngineStats stats_{};
};

}  // namespace sim
