#include "sim/engine.h"
#include "sim/events.h"
#include "sim/strategies.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <new>
#include <vector>

namespace {

std::atomic<bool> g_countAllocs{false};
std::atomic<std::uint64_t> g_allocCount{0};

}  // namespace

void* operator new(std::size_t sz) {
    if (g_countAllocs.load(std::memory_order_relaxed)) {
        g_allocCount.fetch_add(1, std::memory_order_relaxed);
    }
    void* p = std::malloc(sz == 0 ? 1 : sz);
    if (!p) throw std::bad_alloc{};
    return p;
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {

struct PreloadedSource {
    const std::vector<sim::MarketEvent>& events;
    std::size_t idx{0};

    std::optional<sim::MarketEvent> next() noexcept {
        if (idx >= events.size()) return std::nullopt;
        return events[idx++];
    }
};

// Runtime polymorphism wrapper to benchmark virtual dispatch vs static Engine<Strategy>.
class IStrategy {
public:
    virtual ~IStrategy() = default;
    virtual void onBook(const sim::BookView& book, sim::SymbolId sym, sim::Timestamp now,
                        sim::OrderSink& out) = 0;
    virtual void onFill(const sim::StrategyFill& fill, sim::Timestamp now, sim::OrderSink& out) = 0;
};

template <typename Concrete>
class VirtualStrategyImpl final : public IStrategy {
public:
    explicit VirtualStrategyImpl(Concrete c) : impl_(std::move(c)) {}
    void onBook(const sim::BookView& book, sim::SymbolId sym, sim::Timestamp now,
                sim::OrderSink& out) override {
        impl_.onBook(book, sym, now, out);
    }
    void onFill(const sim::StrategyFill& fill, sim::Timestamp now, sim::OrderSink& out) override {
        impl_.onFill(fill, now, out);
    }

private:
    Concrete impl_;
};

class VirtualStrategyAdapter {
public:
    explicit VirtualStrategyAdapter(IStrategy* ptr) : ptr_(ptr) {}
    void onBook(const sim::BookView& book, sim::SymbolId sym, sim::Timestamp now,
                sim::OrderSink& out) {
        ptr_->onBook(book, sym, now, out);
    }
    void onFill(const sim::StrategyFill& fill, sim::Timestamp now, sim::OrderSink& out) {
        ptr_->onFill(fill, now, out);
    }

private:
    IStrategy* ptr_;
};

// Pure no-op strategy to measure raw OrderBook + Engine hot-path allocations & speed.
struct NoopStrategy {
    void onBook(const sim::BookView&, sim::SymbolId, sim::Timestamp, sim::OrderSink&) noexcept {}
    void onFill(const sim::StrategyFill&, sim::Timestamp, sim::OrderSink&) noexcept {}
};

}  // namespace

int main(int argc, char** argv) {
    std::string inputPath = "data/generated/run1.csv";
    if (argc >= 2) {
        inputPath = argv[1];
    }

    std::ifstream in(inputPath, std::ios::binary);
    if (!in) {
        std::cerr << "Failed to open benchmark dataset: " << inputPath << "\n";
        return 1;
    }

    sim::SymbolTable symbols;
    sim::EventReader reader(in, symbols);
    std::vector<sim::MarketEvent> events;
    events.reserve(1'000'000);
    while (auto ev = reader.next()) {
        events.push_back(*ev);
    }
    const std::size_t nSym = symbols.size();
    std::cout << "Loaded " << events.size() << " events (" << nSym << " symbols) into RAM.\n\n";

    // 1. Pure OrderBook + Engine zero-alloc benchmark (NoopStrategy)
    {
        PreloadedSource src{events, 0};
        sim::Engine<NoopStrategy> eng(NoopStrategy{}, sim::RiskLimits{}, sim::LatencyModel{}, nSym,
                                      42, 0, 10000);
        // Warmup first 1,000 events so ladders initialize, then count allocations on remainder.
        std::vector<sim::MarketEvent> warm(events.begin(),
                                           events.begin() + std::min<std::size_t>(1000, events.size()));
        PreloadedSource warmSrc{warm, 0};
        eng.run(warmSrc);

        PreloadedSource rest{events, warm.size()};
        g_allocCount.store(0, std::memory_order_relaxed);
        g_countAllocs.store(true, std::memory_order_relaxed);
        eng.run(rest);
        g_countAllocs.store(false, std::memory_order_relaxed);

        const auto s = eng.summary();
        const std::uint64_t allocs = g_allocCount.load(std::memory_order_relaxed);
        std::cout << "[OrderBook+Engine (Noop, static)]  " << std::fixed << std::setprecision(0)
                  << s.eventsPerSec << " ev/s | p50=" << s.p50Ns << "ns p99=" << s.p99Ns
                  << "ns p99.9=" << s.p999Ns << "ns | hot-path allocs=" << allocs << "\n";
    }

    // 2. Static polymorphism: Engine<MarketMaker>
    {
        PreloadedSource src{events, 0};
        sim::MarketMaker mm(nSym, sim::MarketMaker::Config{});
        sim::Engine<sim::MarketMaker> eng(std::move(mm), sim::RiskLimits{},
                                          sim::LatencyModel{20'000, 20'000, 5'000}, nSym, 42);
        eng.run(src);
        const auto s = eng.summary();
        std::cout << "[Engine<MarketMaker> (static)]     " << std::fixed << std::setprecision(0)
                  << s.eventsPerSec << " ev/s | p50=" << s.p50Ns << "ns p99=" << s.p99Ns
                  << "ns p99.9=" << s.p999Ns << "ns | fills=" << s.fillsCount << "\n";
    }

    // 3. Runtime polymorphism: Engine<VirtualStrategyAdapter> wrapping MarketMaker
    {
        PreloadedSource src{events, 0};
        VirtualStrategyImpl<sim::MarketMaker> vmm(sim::MarketMaker(nSym, sim::MarketMaker::Config{}));
        sim::Engine<VirtualStrategyAdapter> eng(VirtualStrategyAdapter(&vmm), sim::RiskLimits{},
                                                sim::LatencyModel{20'000, 20'000, 5'000}, nSym, 42);
        eng.run(src);
        const auto s = eng.summary();
        std::cout << "[Engine<VirtualMM> (virtual)]      " << std::fixed << std::setprecision(0)
                  << s.eventsPerSec << " ev/s | p50=" << s.p50Ns << "ns p99=" << s.p99Ns
                  << "ns p99.9=" << s.p999Ns << "ns | fills=" << s.fillsCount << "\n";
    }

    // 4. Static polymorphism: Engine<EmaCrossover>
    {
        PreloadedSource src{events, 0};
        sim::EmaCrossover ema(nSym, sim::EmaCrossover::Config{});
        sim::Engine<sim::EmaCrossover> eng(std::move(ema), sim::RiskLimits{},
                                           sim::LatencyModel{20'000, 20'000, 5'000}, nSym, 42);
        eng.run(src);
        const auto s = eng.summary();
        std::cout << "[Engine<EmaCrossover> (static)]    " << std::fixed << std::setprecision(0)
                  << s.eventsPerSec << " ev/s | p50=" << s.p50Ns << "ns p99=" << s.p99Ns
                  << "ns p99.9=" << s.p999Ns << "ns | fills=" << s.fillsCount << "\n";
    }

    return 0;
}
