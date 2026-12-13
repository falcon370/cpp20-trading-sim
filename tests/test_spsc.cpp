#include "sim/engine.h"
#include "sim/spsc_queue.h"
#include "sim/strategies.h"

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <thread>
#include <vector>

TEST_CASE("SpscQueue transfers 500k sequential items across threads without loss or reordering",
          "[spsc]") {
    sim::SpscQueue<std::uint64_t, 1024> q;
    constexpr std::uint64_t kCount = 500'000;

    std::thread producer([&]() {
        for (std::uint64_t i = 1; i <= kCount; ++i) {
            while (!q.tryPush(i)) {
                std::this_thread::yield();
            }
        }
        q.close();
    });

    std::uint64_t expected = 1;
    std::uint64_t val = 0;
    while (true) {
        if (q.tryPop(val)) {
            REQUIRE(val == expected);
            ++expected;
        } else if (q.isClosed()) {
            while (q.tryPop(val)) {
                REQUIRE(val == expected);
                ++expected;
            }
            break;
        } else {
            std::this_thread::yield();
        }
    }

    producer.join();
    REQUIRE(expected == kCount + 1);
}

TEST_CASE("Threaded SPSC reader produces byte-identical engine results to single-threaded replay",
          "[spsc][determinism]") {
    std::vector<sim::MarketEvent> stream;
    stream.reserve(2000);
    sim::SplitMix64 rng(12345ULL);
    sim::Timestamp ts = 1'000'000;
    sim::OrderId nextId = 1;
    for (int i = 0; i < 2000; ++i) {
        ts += 5000;
        const sim::Side side = (rng.next() & 1ULL) ? sim::Side::Buy : sim::Side::Sell;
        const sim::Price px = static_cast<sim::Price>(9995 + (rng.next() % 11));
        const sim::Qty qty = static_cast<sim::Qty>(10 + (rng.next() % 50));
        stream.push_back(sim::MarketEvent{ts, nextId++, px, qty, 0, sim::MarketEvent::Kind::Add,
                                          side});
    }

    // Single-threaded run
    struct VecSrc {
        const std::vector<sim::MarketEvent>& v;
        std::size_t idx{0};
        std::optional<sim::MarketEvent> next() {
            return idx < v.size() ? std::optional<sim::MarketEvent>(v[idx++]) : std::nullopt;
        }
    };
    VecSrc singleSrc{stream, 0};
    sim::Engine<sim::MarketMaker> engSingle(sim::MarketMaker(1, sim::MarketMaker::Config{}),
                                            sim::RiskLimits{}, sim::LatencyModel{20'000, 20'000, 5'000},
                                            1, 42);
    engSingle.run(singleSrc);

    // Threaded SPSC run
    sim::SpscQueue<sim::MarketEvent, 1024> q;
    std::thread readerThread([&]() {
        for (const auto& ev : stream) {
            while (!q.tryPush(ev)) {
                std::this_thread::yield();
            }
        }
        q.close();
    });

    sim::SpscEventSource<sim::MarketEvent, 1024> spscSrc(q);
    sim::Engine<sim::MarketMaker> engThreaded(sim::MarketMaker(1, sim::MarketMaker::Config{}),
                                              sim::RiskLimits{},
                                              sim::LatencyModel{20'000, 20'000, 5'000}, 1, 42);
    engThreaded.run(spscSrc);
    readerThread.join();

    REQUIRE(engSingle.fills() == engThreaded.fills());
    REQUIRE(engSingle.equityCurve() == engThreaded.equityCurve());
    REQUIRE(engSingle.portfolio().cash() == engThreaded.portfolio().cash());
    REQUIRE(engSingle.portfolio().position(0) == engThreaded.portfolio().position(0));
}
