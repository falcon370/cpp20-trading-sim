#include "sim/risk.h"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("RiskChecker enforces every limit at its exact boundary", "[risk]") {
    sim::RiskLimits lim;
    lim.maxOrderQty = 100;
    lim.maxPosition = 250;
    lim.maxPriceDeviationTicks = 10;
    lim.maxOpenOrders = 5;
    lim.maxLossTicks = 5000;
    sim::RiskChecker rc(lim);

    const sim::StrategyOrder validBuy{sim::StrategyOrder::Action::New, 0, sim::Side::Buy, 1000,
                                      100, 1};

    SECTION("Order quantity boundary") {
        REQUIRE(rc.check(validBuy, 0, 0, 1000.0, 0, 0.0) == sim::RiskResult::Ok);
        auto tooBig = validBuy;
        tooBig.qty = 101;
        REQUIRE(rc.check(tooBig, 0, 0, 1000.0, 0, 0.0) == sim::RiskResult::OrderTooLarge);
    }

    SECTION("Position limit includes in-flight orders") {
        // currentPos=100, pendingBuy=+50, order=+100 -> projected=250 (allowed)
        REQUIRE(rc.check(validBuy, 100, 50, 1000.0, 1, 0.0) == sim::RiskResult::Ok);
        // currentPos=100, pendingBuy=+51, order=+100 -> projected=251 (blocked!)
        REQUIRE(rc.check(validBuy, 100, 51, 1000.0, 1, 0.0) == sim::RiskResult::PositionLimit);
    }

    SECTION("Price collar boundary") {
        auto edgePx = validBuy;
        edgePx.price = 1010;  // mid=1000, dev=10 -> allowed
        REQUIRE(rc.check(edgePx, 0, 0, 1000.0, 0, 0.0) == sim::RiskResult::Ok);
        edgePx.price = 1011;  // dev=11 -> blocked
        REQUIRE(rc.check(edgePx, 0, 0, 1000.0, 0, 0.0) == sim::RiskResult::PriceCollar);
    }

    SECTION("Max open orders boundary") {
        REQUIRE(rc.check(validBuy, 0, 0, 1000.0, 4, 0.0) == sim::RiskResult::Ok);
        REQUIRE(rc.check(validBuy, 0, 0, 1000.0, 5, 0.0) == sim::RiskResult::TooManyOrders);
    }

    SECTION("Loss limit and manual kill switch") {
        REQUIRE(rc.check(validBuy, 0, 0, 1000.0, 0, -5000.0) == sim::RiskResult::Ok);
        REQUIRE(rc.check(validBuy, 0, 0, 1000.0, 0, -5001.0) == sim::RiskResult::LossLimit);
        rc.kill();
        REQUIRE(rc.check(validBuy, 0, 0, 1000.0, 0, 0.0) == sim::RiskResult::LossLimit);
    }

    SECTION("Bad orders rejected; valid Cancels always allowed") {
        auto zeroQty = validBuy;
        zeroQty.qty = 0;
        REQUIRE(rc.check(zeroQty, 0, 0, 1000.0, 0, 0.0) == sim::RiskResult::BadOrder);

        sim::StrategyOrder cancel{sim::StrategyOrder::Action::Cancel, 0, sim::Side::Buy, 0, 0, 7};
        rc.kill();
        REQUIRE(rc.check(cancel, 0, 0, 1000.0, 99, -99999.0) == sim::RiskResult::Ok);
    }
}
