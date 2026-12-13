#include "sim/engine.h"
#include "sim/report.h"
#include "sim/strategies.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <vector>

TEST_CASE("MarketMaker skews quotes against inventory and throttles requotes", "[strategy]") {
    sim::OrderBook book;
    std::vector<sim::OrderBook::Fill> fills;
    book.add(1, sim::Side::Buy, 1000, 100, fills);
    book.add(2, sim::Side::Sell, 1002, 100, fills);  // mid = 1001.0

    sim::MarketMaker::Config cfg;
    cfg.halfSpreadTicks = 2;
    cfg.quoteSize = 10;
    cfg.maxInventory = 50;
    cfg.skewPerUnit = 0.2;  // 10 shares long -> fair shifts down by 2 ticks
    cfg.minRequoteNs = 1000;

    sim::MarketMaker mm(1, cfg);
    sim::OrderSink sink;

    mm.onBook(sim::BookView(book), 0, 1000, sink);
    REQUIRE(sink.size() == 2);
    REQUIRE(sink.begin()[0].side == sim::Side::Buy);
    REQUIRE(sink.begin()[0].price == 999);  // floor(1001) - 2
    REQUIRE(sink.begin()[1].side == sim::Side::Sell);
    REQUIRE(sink.begin()[1].price == 1003);  // ceil(1001) + 2

    // Within throttle window -> no orders emitted.
    sink.clear();
    mm.onBook(sim::BookView(book), 0, 1500, sink);
    REQUIRE(sink.empty());

    // Simulate long fill of 10 shares -> fair drops from 1001 to 999 -> quotes shift down by 2.
    mm.onFill({1500, 1, 0, sim::Side::Buy, 999, 10}, 1500, sink);
    REQUIRE(mm.inventory(0) == 10);

    mm.onBook(sim::BookView(book), 0, 2000, sink);
    REQUIRE(sink.size() == 4);  // 2 cancels + 2 new skewed quotes
    REQUIRE(sink.begin()[2].price == 997);
    REQUIRE(sink.begin()[3].price == 1001);
}

TEST_CASE("EmaCrossover enters on price dip and flattens on convergence", "[strategy]") {
    sim::EmaCrossover::Config cfg;
    cfg.fastWindow = 2.0;
    cfg.slowWindow = 10.0;
    cfg.entryThreshold = 2.0;
    cfg.exitThreshold = 0.5;
    cfg.clip = 10;
    cfg.minTradeIntervalNs = 0;

    sim::EmaCrossover ema(1, cfg);
    sim::OrderSink sink;
    std::vector<sim::OrderBook::Fill> fills;

    auto feedMid = [&](sim::Price mid, sim::Timestamp ts) {
        sim::OrderBook b;
        b.add(1, sim::Side::Buy, mid - 1, 50, fills);
        b.add(2, sim::Side::Sell, mid + 1, 50, fills);
        sink.clear();
        ema.onBook(sim::BookView(b), 0, ts, sink);
    };

    feedMid(100, 1000);  // init
    feedMid(100, 2000);
    REQUIRE(sink.empty());

    // Sharp dip to 90 -> fast EMA drops far below slow EMA -> Buy entry.
    feedMid(90, 3000);
    REQUIRE(sink.size() == 1);
    REQUIRE(sink.begin()[0].side == sim::Side::Buy);
    ema.onFill({3000, 1, 0, sim::Side::Buy, 91, 10}, 3000, sink);
    REQUIRE(ema.position(0) == 10);
}

TEST_CASE("LatencyHistogram and Reporter compute accurate percentiles and max drawdown",
          "[report]") {
    sim::LatencyHistogram hist;
    for (std::uint64_t i = 1; i <= 100; ++i) {
        hist.record(i * 10);  // 10ns .. 1000ns
    }
    REQUIRE(hist.count() == 100);
    REQUIRE(hist.minNs() == 10);
    REQUIRE(hist.maxNs() == 1000);
    REQUIRE(hist.percentile(0.50) <= hist.percentile(0.99));
    REQUIRE(hist.percentile(0.99) <= 1000);

    std::vector<sim::EquityPoint> curve = {
        {1, 100.0, 0.0, 100.0},
        {2, 150.0, 50.0, 100.0},
        {3, 90.0, 50.0, 40.0},   // drawdown = 150 - 90 = 60
        {4, 120.0, 50.0, 70.0},
    };
    const auto summary = sim::Reporter::computeSummary(curve, hist, 1000, 50, 40, 20, 120.0, 50.0,
                                                       70.0, 0.01);
    REQUIRE(summary.maxDrawdownTicks == Catch::Approx(60.0));
    REQUIRE(summary.fillRate == Catch::Approx(0.5));
}
