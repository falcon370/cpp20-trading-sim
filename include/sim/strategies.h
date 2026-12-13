#pragma once

#include "sim/order_book.h"
#include "sim/strategy.h"
#include "sim/types.h"

#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <vector>

namespace sim {

// Inventory-skewed two-sided market maker with requote throttling.
class MarketMaker {
public:
    struct Config {
        Price halfSpreadTicks{2};
        Qty quoteSize{10};
        Qty maxInventory{100};
        double skewPerUnit{0.05};
        Timestamp minRequoteNs{50'000};
    };

    MarketMaker(std::size_t nSymbols, Config cfg) : cfg_(cfg), state_(nSymbols) {}

    void onBook(const BookView& book, SymbolId sym, Timestamp now, OrderSink& out) {
        const double mid = book.mid();
        if (std::isnan(mid)) return;

        SymState& st = state_[sym];
        if (st.lastQuoteNs >= 0 && (now - st.lastQuoteNs) < cfg_.minRequoteNs) {
            return;
        }
        st.lastQuoteNs = now;

        // Long inventory -> lower fair value to encourage sells and discourage buys.
        const double fair = mid - cfg_.skewPerUnit * static_cast<double>(st.inventory);
        const Price bid = static_cast<Price>(std::floor(fair)) - cfg_.halfSpreadTicks;
        const Price ask = static_cast<Price>(std::ceil(fair)) + cfg_.halfSpreadTicks;

        if (st.bidId != 0) {
            out.send({StrategyOrder::Action::Cancel, sym, Side::Buy, 0, 0, st.bidId});
            st.bidId = 0;
        }
        if (st.askId != 0) {
            out.send({StrategyOrder::Action::Cancel, sym, Side::Sell, 0, 0, st.askId});
            st.askId = 0;
        }

        if (bid > 0 && st.inventory < cfg_.maxInventory) {
            st.bidId = nextClientId_++;
            out.send({StrategyOrder::Action::New, sym, Side::Buy, bid, cfg_.quoteSize, st.bidId});
        }
        if (ask > 0 && st.inventory > -cfg_.maxInventory) {
            st.askId = nextClientId_++;
            out.send({StrategyOrder::Action::New, sym, Side::Sell, ask, cfg_.quoteSize, st.askId});
        }
    }

    void onFill(const StrategyFill& fill, Timestamp, OrderSink&) noexcept {
        SymState& st = state_[fill.sym];
        st.inventory += static_cast<Qty>(sign(fill.side)) * fill.qty;
    }

    [[nodiscard]] Qty inventory(SymbolId sym) const noexcept { return state_[sym].inventory; }

private:
    struct SymState {
        Qty inventory{0};
        OrderId bidId{0};
        OrderId askId{0};
        Timestamp lastQuoteNs{-1};
    };

    Config cfg_;
    std::vector<SymState> state_;
    OrderId nextClientId_{1};
};

// Mean-reversion EMA crossover signal strategy.
class EmaCrossover {
public:
    struct Config {
        double fastWindow{10.0};
        double slowWindow{40.0};
        double entryThreshold{1.5};
        double exitThreshold{0.3};
        Qty clip{10};
        Timestamp minTradeIntervalNs{50'000};
    };

    EmaCrossover(std::size_t nSymbols, Config cfg)
        : alphaFast_(2.0 / (cfg.fastWindow + 1.0)),
          alphaSlow_(2.0 / (cfg.slowWindow + 1.0)),
          cfg_(cfg),
          state_(nSymbols) {}

    void onBook(const BookView& book, SymbolId sym, Timestamp now, OrderSink& out) {
        const double mid = book.mid();
        if (std::isnan(mid)) return;

        SymState& st = state_[sym];
        if (!st.initialized) {
            st.fast = mid;
            st.slow = mid;
            st.initialized = true;
            return;
        }

        st.fast += alphaFast_ * (mid - st.fast);
        st.slow += alphaSlow_ * (mid - st.slow);

        if (st.lastActionNs >= 0 && (now - st.lastActionNs) < cfg_.minTradeIntervalNs) {
            return;
        }

        const auto bestBid = book.bestBid();
        const auto bestAsk = book.bestAsk();
        if (!bestBid || !bestAsk) return;

        const double z = st.fast - st.slow;
        if (z < -cfg_.entryThreshold && st.position < cfg_.clip) {
            st.lastActionNs = now;
            out.send({StrategyOrder::Action::New, sym, Side::Buy, *bestAsk, cfg_.clip,
                      nextClientId_++});
        } else if (z > cfg_.entryThreshold && st.position > -cfg_.clip) {
            st.lastActionNs = now;
            out.send({StrategyOrder::Action::New, sym, Side::Sell, *bestBid, cfg_.clip,
                      nextClientId_++});
        } else if (std::abs(z) < cfg_.exitThreshold && st.position != 0) {
            st.lastActionNs = now;
            const Side flattenSide = st.position > 0 ? Side::Sell : Side::Buy;
            const Price px = st.position > 0 ? *bestBid : *bestAsk;
            out.send({StrategyOrder::Action::New, sym, flattenSide, px, std::llabs(st.position),
                      nextClientId_++});
        }
    }

    void onFill(const StrategyFill& fill, Timestamp, OrderSink&) noexcept {
        state_[fill.sym].position += static_cast<Qty>(sign(fill.side)) * fill.qty;
    }

    [[nodiscard]] Qty position(SymbolId sym) const noexcept { return state_[sym].position; }

private:
    struct SymState {
        double fast{0.0};
        double slow{0.0};
        Qty position{0};
        Timestamp lastActionNs{-1};
        bool initialized{false};
    };

    double alphaFast_;
    double alphaSlow_;
    Config cfg_;
    std::vector<SymState> state_;
    OrderId nextClientId_{1};
};

}  // namespace sim
