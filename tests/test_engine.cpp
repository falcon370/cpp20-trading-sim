#include "sim/engine.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <sstream>
#include <vector>

namespace {

struct VectorSource {
    std::vector<sim::MarketEvent> events;
    std::size_t idx{0};

    std::optional<sim::MarketEvent> next() {
        if (idx >= events.size()) return std::nullopt;
        return events[idx++];
    }
};

// Trivial scripted strategy: buys 10 when ask <= 100, sells 10 when bid >= 110.
class BuyLowSellHighStrategy {
public:
    void onBook(const sim::BookView& book, sim::SymbolId sym, sim::Timestamp,
                sim::OrderSink& out) {
        if (!bought_ && book.bestAsk() && *book.bestAsk() <= 100) {
            bought_ = true;
            out.send({sim::StrategyOrder::Action::New, sym, sim::Side::Buy, 100, 10, 1});
        } else if (bought_ && !sold_ && book.bestBid() && *book.bestBid() >= 110) {
            sold_ = true;
            out.send({sim::StrategyOrder::Action::New, sym, sim::Side::Sell, 110, 10, 2});
        }
    }

    void onFill(const sim::StrategyFill& fill, sim::Timestamp now, sim::OrderSink&) {
        receivedFillTimes.push_back(now);
        receivedFills.push_back(fill);
    }

    std::vector<sim::Timestamp> receivedFillTimes;
    std::vector<sim::StrategyFill> receivedFills;

private:
    bool bought_{false};
    bool sold_{false};
};

}  // namespace

TEST_CASE("Engine executes scripted buy-rise-sell round trip with exact latency and PnL",
          "[engine]") {
    VectorSource src;
    src.events = {
        // t=1000: resting bid 99 and ask 100 -> strategy sends Buy 10 @ 100 (arrives t=1020)
        {1000, 1, 99, 50, 0, sim::MarketEvent::Kind::Add, sim::Side::Buy},
        {1000, 2, 100, 50, 0, sim::MarketEvent::Kind::Add, sim::Side::Sell},
        // t=1010: before order arrival (1020), resting ask is still untouched
        {1010, 3, 98, 10, 0, sim::MarketEvent::Kind::Add, sim::Side::Buy},
        // t=2000: price rises to bid 110 / ask 111 -> strategy sends Sell 10 @ 110 (arrives t=2020)
        {2000, 4, 111, 50, 0, sim::MarketEvent::Kind::Add, sim::Side::Sell},
        {2000, 5, 110, 50, 0, sim::MarketEvent::Kind::Add, sim::Side::Buy},
    };

    sim::RiskLimits lim;
    lim.maxPriceDeviationTicks = 50;
    sim::LatencyModel lat{/*toVenue=*/20, /*toStrat=*/30, /*jitter=*/0};

    sim::Engine<BuyLowSellHighStrategy> engine(BuyLowSellHighStrategy{}, lim, lat, 1, 42);
    engine.run(src);

    REQUIRE(engine.stats().eventsProcessed == 5);
    REQUIRE(engine.stats().fillsCount == 2);
    REQUIRE(engine.portfolio().position(0) == 0);
    REQUIRE(engine.portfolio().realizedPnl(0) == Catch::Approx(100.0));
    REQUIRE(engine.portfolio().cash() == 100);

    // Verify exact venue fill timestamps (t + 20) and strategy delivery timestamps (t + 20 + 30).
    const auto& fills = engine.fills();
    REQUIRE(fills[0].ts == 1020);
    REQUIRE(fills[1].ts == 2020);
    REQUIRE(engine.strategy().receivedFillTimes.size() == 2);
    REQUIRE(engine.strategy().receivedFillTimes[0] == 1050);
    REQUIRE(engine.strategy().receivedFillTimes[1] == 2050);
}

TEST_CASE("Engine kill switch cancels resting strategy orders and blocks new orders", "[engine]") {
    struct NaiveBuyer {
        int sent{0};
        void onBook(const sim::BookView& book, sim::SymbolId sym, sim::Timestamp,
                    sim::OrderSink& out) {
            if (sent == 0 && book.bestAsk()) {
                ++sent;
                // Buy 10 at 100 (fills immediately) and rest another buy at 95.
                out.send({sim::StrategyOrder::Action::New, sym, sim::Side::Buy, 100, 10, 1});
                out.send({sim::StrategyOrder::Action::New, sym, sim::Side::Buy, 95, 10, 2});
            } else if (sent == 1 && book.bestAsk() && *book.bestAsk() <= 80) {
                ++sent;
                out.send({sim::StrategyOrder::Action::New, sym, sim::Side::Buy, 80, 10, 3});
            }
        }
        void onFill(const sim::StrategyFill&, sim::Timestamp, sim::OrderSink&) {}
    };

    VectorSource src;
    src.events = {
        {1000, 1, 99, 50, 0, sim::MarketEvent::Kind::Add, sim::Side::Buy},
        {1000, 2, 100, 50, 0, sim::MarketEvent::Kind::Add, sim::Side::Sell},
        // Crash market to 79/80 -> unrealized loss on 10 shares = -205 ticks (breaches maxLoss=100)
        {2000, 1, 0, 0, 0, sim::MarketEvent::Kind::Cancel, sim::Side::Buy},
        {2000, 2, 0, 0, 0, sim::MarketEvent::Kind::Cancel, sim::Side::Sell},
        {2000, 3, 79, 50, 0, sim::MarketEvent::Kind::Add, sim::Side::Buy},
        {2000, 4, 80, 50, 0, sim::MarketEvent::Kind::Add, sim::Side::Sell},
    };

    sim::RiskLimits lim;
    lim.maxLossTicks = 100;
    sim::LatencyModel lat{10, 10, 0};

    sim::Engine<NaiveBuyer> engine(NaiveBuyer{}, lim, lat, 1, 42);
    engine.run(src);

    REQUIRE(engine.stats().killSwitchTriggered);
    // Resting strategy order id=2 at 95 must have been cancelled by the kill switch.
    REQUIRE(engine.book(0).depth(sim::Side::Buy, 95) == 0);
    // Order #3 after crash must be rejected with LossLimit.
    REQUIRE(engine.stats().rejectCount(sim::RiskResult::LossLimit) >= 1);
}

TEST_CASE("Engine runs deterministically with seeded jitter", "[engine][determinism]") {
    auto runOnce = [](std::uint64_t seed) {
        VectorSource src;
        src.events = {
            {1000, 1, 99, 50, 0, sim::MarketEvent::Kind::Add, sim::Side::Buy},
            {1000, 2, 100, 50, 0, sim::MarketEvent::Kind::Add, sim::Side::Sell},
            {50000, 3, 111, 50, 0, sim::MarketEvent::Kind::Add, sim::Side::Sell},
            {50000, 4, 110, 50, 0, sim::MarketEvent::Kind::Add, sim::Side::Buy},
        };
        sim::LatencyModel lat{20'000, 20'000, 5'000};
        sim::Engine<BuyLowSellHighStrategy> engine(BuyLowSellHighStrategy{}, sim::RiskLimits{}, lat,
                                                   1, seed);
        engine.run(src);
        return engine.fills();
    };

    const auto f1 = runOnce(42);
    const auto f2 = runOnce(42);
    const auto f3 = runOnce(99);

    REQUIRE(f1 == f2);
    REQUIRE(f1.size() == 2);
    REQUIRE(f1[0].ts != f3[0].ts);
}
