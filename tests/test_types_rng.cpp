#include "sim/rng.h"
#include "sim/types.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <stdexcept>

TEST_CASE("Side sign helper returns +1 for Buy and -1 for Sell", "[types]") {
    REQUIRE(sim::sign(sim::Side::Buy) == +1);
    REQUIRE(sim::sign(sim::Side::Sell) == -1);
}

TEST_CASE("SymbolTable interns symbols deterministically", "[types]") {
    sim::SymbolTable syms;
    REQUIRE(syms.size() == 0);

    const auto aapl = syms.intern("AAPL");
    const auto msft = syms.intern("MSFT");
    const auto aapl_again = syms.intern("AAPL");

    REQUIRE(aapl == 0);
    REQUIRE(msft == 1);
    REQUIRE(aapl_again == aapl);
    REQUIRE(syms.size() == 2);
    REQUIRE(syms.name(aapl) == "AAPL");
    REQUIRE(syms.name(msft) == "MSFT");
    REQUIRE_THROWS_AS(syms.name(99), std::out_of_range);
}

TEST_CASE("SplitMix64 is bitwise deterministic for identical seeds", "[rng]") {
    sim::SplitMix64 rng1(123456789ULL);
    sim::SplitMix64 rng2(123456789ULL);

    for (int i = 0; i < 1000; ++i) {
        REQUIRE(rng1.next() == rng2.next());
    }

    sim::SplitMix64 u1(42ULL);
    sim::SplitMix64 u2(42ULL);
    for (int i = 0; i < 1000; ++i) {
        const double x = u1.uniform();
        REQUIRE(x >= 0.0);
        REQUIRE(x < 1.0);
        REQUIRE(x == u2.uniform());
    }
}

TEST_CASE("SplitMix64 normal distribution has zero mean and unit variance", "[rng]") {
    sim::SplitMix64 rng(987654321ULL);
    constexpr int kSamples = 100000;
    double sum = 0.0;
    double sumSq = 0.0;
    for (int i = 0; i < kSamples; ++i) {
        const double z = rng.normal();
        sum += z;
        sumSq += z * z;
    }
    const double mean = sum / kSamples;
    const double var = (sumSq / kSamples) - mean * mean;
    REQUIRE(std::abs(mean) < 0.02);
    REQUIRE(var == Catch::Approx(1.0).margin(0.03));
}
