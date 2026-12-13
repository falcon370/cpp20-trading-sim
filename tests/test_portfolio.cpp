#include "sim/portfolio.h"
#include "sim/rng.h"

#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_CASE("Portfolio passes all hand-computed PnL accounting scenarios", "[portfolio]") {
    SECTION("1. Buy 10 at 100, mark 105 -> unrealized +50, realized 0") {
        sim::Portfolio pf(1);
        pf.onFill(0, sim::Side::Buy, 100, 10);
        const std::array<double, 1> marks{105.0};
        REQUIRE(pf.position(0) == 10);
        REQUIRE(pf.realizedPnl(0) == Catch::Approx(0.0));
        REQUIRE(pf.unrealizedPnl(0, 105.0) == Catch::Approx(50.0));
        REQUIRE(pf.totalPnl(marks) == Catch::Approx(50.0));
    }

    SECTION("2. Buy 10 at 100, sell 10 at 110 -> realized +100, position 0") {
        sim::Portfolio pf(1);
        pf.onFill(0, sim::Side::Buy, 100, 10);
        pf.onFill(0, sim::Side::Sell, 110, 10);
        const std::array<double, 1> marks{110.0};
        REQUIRE(pf.position(0) == 0);
        REQUIRE(pf.realizedPnl(0) == Catch::Approx(100.0));
        REQUIRE(pf.unrealizedPnl(0, 110.0) == Catch::Approx(0.0));
        REQUIRE(pf.cash() == 100);
        REQUIRE(pf.totalPnl(marks) == Catch::Approx(100.0));
    }

    SECTION("3. Buy 10 at 100, buy 10 at 110, sell 10 at 120 -> avg 105, realized +150") {
        sim::Portfolio pf(1);
        pf.onFill(0, sim::Side::Buy, 100, 10);
        pf.onFill(0, sim::Side::Buy, 110, 10);
        REQUIRE(pf.avgEntryPrice(0) == Catch::Approx(105.0));

        pf.onFill(0, sim::Side::Sell, 120, 10);
        const std::array<double, 1> marks{120.0};
        REQUIRE(pf.position(0) == 10);
        REQUIRE(pf.avgEntryPrice(0) == Catch::Approx(105.0));
        REQUIRE(pf.realizedPnl(0) == Catch::Approx(150.0));
        REQUIRE(pf.unrealizedPnl(0, 120.0) == Catch::Approx(150.0));
        REQUIRE(pf.totalPnl(marks) == Catch::Approx(300.0));
    }

    SECTION("4. Sell 10 at 100 (short), buy back 10 at 90 -> realized +100") {
        sim::Portfolio pf(1);
        pf.onFill(0, sim::Side::Sell, 100, 10);
        pf.onFill(0, sim::Side::Buy, 90, 10);
        const std::array<double, 1> marks{90.0};
        REQUIRE(pf.position(0) == 0);
        REQUIRE(pf.realizedPnl(0) == Catch::Approx(100.0));
        REQUIRE(pf.totalPnl(marks) == Catch::Approx(100.0));
    }

    SECTION("5. Buy 10 at 100, sell 25 at 110 -> flip to short 15 at avg 110, realized +100") {
        sim::Portfolio pf(1);
        pf.onFill(0, sim::Side::Buy, 100, 10);
        pf.onFill(0, sim::Side::Sell, 110, 25);
        const std::array<double, 1> marks{104.0};
        REQUIRE(pf.position(0) == -15);
        REQUIRE(pf.avgEntryPrice(0) == Catch::Approx(110.0));
        REQUIRE(pf.realizedPnl(0) == Catch::Approx(100.0));
        REQUIRE(pf.unrealizedPnl(0, 104.0) == Catch::Approx(90.0));
        REQUIRE(pf.totalPnl(marks) == Catch::Approx(190.0));
    }
}

TEST_CASE("Portfolio preserves realized + unrealized == equity change on random multi-symbol fills",
          "[portfolio][fuzz]") {
    constexpr std::size_t kSymbols = 4;
    sim::Portfolio pf(kSymbols, 1'000'000);
    sim::SplitMix64 rng(777ULL);
    std::array<double, kSymbols> marks{100.0, 200.0, 50.0, 500.0};

    for (int step = 0; step < 5000; ++step) {
        const auto sym = static_cast<sim::SymbolId>(rng.next() % kSymbols);
        const sim::Side side = (rng.next() & 1ULL) ? sim::Side::Buy : sim::Side::Sell;
        const sim::Price px = static_cast<sim::Price>(50 + (rng.next() % 200));
        const sim::Qty qty = static_cast<sim::Qty>(1 + (rng.next() % 50));

        pf.onFill(sym, side, px, qty);
        marks[sym] = static_cast<double>(px) + (rng.uniform() - 0.5) * 10.0;

        const double realized = pf.totalRealizedPnl();
        const double unrealized = pf.totalUnrealizedPnl(marks);
        const double totalPnl = pf.totalPnl(marks);

        INFO("step=" << step);
        REQUIRE((realized + unrealized) == Catch::Approx(totalPnl).margin(1e-6));
    }
}
