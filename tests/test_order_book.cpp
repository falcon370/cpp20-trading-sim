#include "sim/order_book.h"
#include "sim/rng.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

namespace {

// Obviously-correct O(N) reference order book for differential fuzz testing.
class RefBook {
public:
    struct Entry {
        sim::OrderId id;
        sim::Side side;
        sim::Price px;
        sim::Qty qty;
        std::uint64_t seq;
    };

    void add(sim::OrderId id, sim::Side side, sim::Price px, sim::Qty qty,
             std::vector<sim::OrderBook::Fill>& out) {
        if (qty <= 0 || px <= 0) return;
        sim::Qty rem = qty;

        while (rem > 0) {
            std::size_t bestIdx = orders_.size();
            for (std::size_t i = 0; i < orders_.size(); ++i) {
                const Entry& e = orders_[i];
                if (e.side == side) continue;
                const bool crosses = (side == sim::Side::Buy) ? (e.px <= px) : (e.px >= px);
                if (!crosses) continue;

                if (bestIdx == orders_.size()) {
                    bestIdx = i;
                } else {
                    const Entry& b = orders_[bestIdx];
                    const bool betterPx =
                        (side == sim::Side::Buy) ? (e.px < b.px) : (e.px > b.px);
                    const bool samePxEarlier = (e.px == b.px && e.seq < b.seq);
                    if (betterPx || samePxEarlier) {
                        bestIdx = i;
                    }
                }
            }

            if (bestIdx == orders_.size()) break;

            Entry& maker = orders_[bestIdx];
            const sim::Qty m = std::min(rem, maker.qty);
            out.push_back(sim::OrderBook::Fill{maker.id, id, maker.px, m});
            rem -= m;
            maker.qty -= m;
            if (maker.qty == 0) {
                orders_.erase(orders_.begin() + static_cast<std::ptrdiff_t>(bestIdx));
            }
        }

        if (rem > 0) {
            orders_.push_back(Entry{id, side, px, rem, nextSeq_++});
        }
    }

    bool cancel(sim::OrderId id) {
        for (std::size_t i = 0; i < orders_.size(); ++i) {
            if (orders_[i].id == id) {
                orders_.erase(orders_.begin() + static_cast<std::ptrdiff_t>(i));
                return true;
            }
        }
        return false;
    }

    bool reduce(sim::OrderId id, sim::Qty qty) {
        if (qty <= 0) return false;
        for (std::size_t i = 0; i < orders_.size(); ++i) {
            if (orders_[i].id == id) {
                if (qty >= orders_[i].qty) {
                    orders_.erase(orders_.begin() + static_cast<std::ptrdiff_t>(i));
                } else {
                    orders_[i].qty -= qty;
                }
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] std::optional<sim::Price> bestBid() const {
        std::optional<sim::Price> best;
        for (const auto& e : orders_) {
            if (e.side == sim::Side::Buy && (!best || e.px > *best)) best = e.px;
        }
        return best;
    }

    [[nodiscard]] std::optional<sim::Price> bestAsk() const {
        std::optional<sim::Price> best;
        for (const auto& e : orders_) {
            if (e.side == sim::Side::Sell && (!best || e.px < *best)) best = e.px;
        }
        return best;
    }

    [[nodiscard]] sim::Qty depth(sim::Side side, sim::Price px) const {
        sim::Qty sum = 0;
        for (const auto& e : orders_) {
            if (e.side == side && e.px == px) sum += e.qty;
        }
        return sum;
    }

    [[nodiscard]] std::size_t orderCount() const { return orders_.size(); }

private:
    std::vector<Entry> orders_;
    std::uint64_t nextSeq_{0};
};

}  // namespace

TEST_CASE("OrderBook enforces strict price-time priority, partial fills, cancel, and reduce",
          "[order_book]") {
    sim::OrderBook book;
    std::vector<sim::OrderBook::Fill> fills;

    book.add(1, sim::Side::Sell, 101, 50, fills);
    book.add(2, sim::Side::Sell, 100, 30, fills);
    book.add(3, sim::Side::Sell, 100, 40, fills);
    book.add(4, sim::Side::Buy, 98, 25, fills);
    REQUIRE(fills.empty());
    REQUIRE(book.bestAsk() == 100);
    REQUIRE(book.bestBid() == 98);
    REQUIRE(book.depth(sim::Side::Sell, 100) == 70);
    REQUIRE(book.depthWithin(sim::Side::Sell, 1) == 120);

    sim::BookView view(book);
    REQUIRE(view.mid() == 99.0);

    // Incoming buy sweeps id=2 (30 @ 100), id=3 (40 @ 100), and partially fills id=1 (10 @ 101).
    book.add(5, sim::Side::Buy, 101, 80, fills);
    REQUIRE(fills.size() == 3);
    REQUIRE(fills[0] == sim::OrderBook::Fill{2, 5, 100, 30});
    REQUIRE(fills[1] == sim::OrderBook::Fill{3, 5, 100, 40});
    REQUIRE(fills[2] == sim::OrderBook::Fill{1, 5, 101, 10});
    REQUIRE(book.bestAsk() == 101);
    REQUIRE(book.depth(sim::Side::Sell, 101) == 40);

    // Reduce resting order id=1 by 15 -> 25 left.
    REQUIRE(book.reduce(1, 15));
    REQUIRE(book.depth(sim::Side::Sell, 101) == 25);

    // Cancel remaining id=1 -> ask side empty, mid() becomes NaN.
    REQUIRE(book.cancel(1));
    REQUIRE_FALSE(book.bestAsk().has_value());
    REQUIRE(std::isnan(view.mid()));
}

TEST_CASE("OrderBook matches naive RefBook across 200 random seeds", "[order_book][fuzz]") {
    std::vector<sim::OrderBook::Fill> fastFills;
    std::vector<sim::OrderBook::Fill> refFills;
    fastFills.reserve(64);
    refFills.reserve(64);

    for (std::uint64_t seed = 1; seed <= 200; ++seed) {
        sim::SplitMix64 rng(seed);
        sim::OrderBook fast;
        RefBook ref;
        std::vector<sim::OrderId> liveIds;
        liveIds.reserve(256);
        sim::OrderId nextId = 1;

        for (int step = 0; step < 500; ++step) {
            fastFills.clear();
            refFills.clear();

            const double r = rng.uniform();
            if (!liveIds.empty() && r < 0.25) {
                const std::size_t idx = static_cast<std::size_t>(rng.next() % liveIds.size());
                const sim::OrderId id = liveIds[idx];
                const bool fRes = fast.cancel(id);
                const bool rRes = ref.cancel(id);
                INFO("seed=" << seed << " step=" << step << " op=cancel id=" << id);
                REQUIRE(fRes == rRes);
                liveIds[idx] = liveIds.back();
                liveIds.pop_back();
            } else if (!liveIds.empty() && r < 0.35) {
                const std::size_t idx = static_cast<std::size_t>(rng.next() % liveIds.size());
                const sim::OrderId id = liveIds[idx];
                const sim::Qty dec = static_cast<sim::Qty>(1 + (rng.next() % 50));
                const bool fRes = fast.reduce(id, dec);
                const bool rRes = ref.reduce(id, dec);
                INFO("seed=" << seed << " step=" << step << " op=reduce id=" << id);
                REQUIRE(fRes == rRes);
            } else {
                const sim::OrderId id = nextId++;
                const sim::Side side = (rng.next() & 1ULL) ? sim::Side::Buy : sim::Side::Sell;
                const sim::Price px = static_cast<sim::Price>(95 + (rng.next() % 11));  // 95..105
                const sim::Qty qty = static_cast<sim::Qty>(1 + (rng.next() % 100));
                fast.add(id, side, px, qty, fastFills);
                ref.add(id, side, px, qty, refFills);
                liveIds.push_back(id);
            }

            INFO("seed=" << seed << " step=" << step);
            REQUIRE(fastFills == refFills);
            REQUIRE(fast.bestBid() == ref.bestBid());
            REQUIRE(fast.bestAsk() == ref.bestAsk());
            REQUIRE(fast.orderCount() == ref.orderCount());
            if (fast.bestBid()) {
                REQUIRE(fast.depth(sim::Side::Buy, *fast.bestBid()) ==
                        ref.depth(sim::Side::Buy, *ref.bestBid()));
            }
            if (fast.bestAsk()) {
                REQUIRE(fast.depth(sim::Side::Sell, *fast.bestAsk()) ==
                        ref.depth(sim::Side::Sell, *ref.bestAsk()));
            }
        }
    }
}
