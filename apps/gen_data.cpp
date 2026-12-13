#include "sim/rng.h"
#include "sim/types.h"

#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct LiveOrder {
    sim::OrderId id;
    std::size_t symIdx;
    sim::Side side;
};

struct Config {
    std::uint64_t numEvents = 100000;
    std::uint64_t seed = 42;
    std::size_t numSymbols = 1;
    std::string outPath = "data/sample/sample_events.csv";
};

bool parseArgs(int argc, char** argv, Config& cfg) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--events" && i + 1 < argc) {
            cfg.numEvents = std::stoull(argv[++i]);
        } else if (arg == "--seed" && i + 1 < argc) {
            cfg.seed = std::stoull(argv[++i]);
        } else if (arg == "--symbols" && i + 1 < argc) {
            cfg.numSymbols = std::stoull(argv[++i]);
        } else if (arg == "--out" && i + 1 < argc) {
            cfg.outPath = argv[++i];
        } else {
            std::cerr << "Usage: gen_data [--events N] [--seed S] [--symbols K] [--out path]\n";
            return false;
        }
    }
    return cfg.numSymbols > 0;
}

}  // namespace

int main(int argc, char** argv) {
    Config cfg;
    if (!parseArgs(argc, argv, cfg)) {
        return 1;
    }

    std::ofstream out(cfg.outPath, std::ios::binary);
    if (!out) {
        std::cerr << "Failed to open output file: " << cfg.outPath << "\n";
        return 1;
    }

    // Large write buffer for high-speed generation of 10^6 - 10^7 events.
    std::vector<char> ioBuf(1 << 20);
    out.rdbuf()->pubsetbuf(ioBuf.data(), static_cast<std::streamsize>(ioBuf.size()));

    std::vector<std::string> symbols;
    symbols.reserve(cfg.numSymbols);
    static const char* kDefaultTickers[] = {"AAPL", "MSFT", "NVDA", "GOOG", "META", "AMZN"};
    for (std::size_t i = 0; i < cfg.numSymbols; ++i) {
        if (i < 6) {
            symbols.emplace_back(kDefaultTickers[i]);
        } else {
            symbols.push_back("SYM" + std::to_string(i));
        }
    }

    std::vector<double> mids(cfg.numSymbols, 10000.0);  // 100.00 in 1-cent ticks
    std::vector<LiveOrder> live;
    live.reserve(4096);

    sim::SplitMix64 rng(cfg.seed);
    sim::Timestamp ts = 34'200'000'000'000LL;  // 09:30:00.000000000 in ns
    sim::OrderId nextId = 1;

    constexpr double kMeanInterArrivalNs = 5000.0;  // 5 microseconds mean
    constexpr double kSigmaPerEvent = 0.00015;      // GBM volatility step

    out << "ts,kind,sym,id,side,price,qty\n";

    std::string line;
    line.reserve(64);

    for (std::uint64_t i = 0; i < cfg.numEvents; ++i) {
        // Exponential inter-arrival time (Poisson process).
        double u = rng.uniform();
        while (u <= 0.0) u = rng.uniform();
        const auto dt = static_cast<sim::Timestamp>(std::llround(-kMeanInterArrivalNs * std::log(u)));
        ts += (dt > 0 ? dt : 1);

        const std::size_t symIdx = static_cast<std::size_t>(rng.next() % cfg.numSymbols);

        // Advance mid price via geometric Brownian motion step.
        mids[symIdx] *= std::exp(kSigmaPerEvent * rng.normal());
        if (mids[symIdx] < 100.0) mids[symIdx] = 100.0;

        const double actionRoll = rng.uniform();
        if (!live.empty() && actionRoll < 0.30) {
            // Cancel a random live order via O(1) swap-pop.
            const std::size_t pick = static_cast<std::size_t>(rng.next() % live.size());
            const LiveOrder victim = live[pick];
            live[pick] = live.back();
            live.pop_back();

            line.clear();
            line += std::to_string(ts);
            line += ",C,";
            line += symbols[victim.symIdx];
            line += ',';
            line += std::to_string(victim.id);
            line += ',';
            line += (victim.side == sim::Side::Buy ? 'B' : 'S');
            line += ",0,0\n";
            out.write(line.data(), static_cast<std::streamsize>(line.size()));
            continue;
        }

        const sim::Side side = (rng.next() & 1ULL) ? sim::Side::Buy : sim::Side::Sell;
        const sim::Qty qty = static_cast<sim::Qty>((rng.next() % 20ULL + 1ULL) * 10ULL);
        const auto midTicks = static_cast<sim::Price>(std::llround(mids[symIdx]));

        sim::Price px = midTicks;
        if (actionRoll < 0.90) {
            // Resting limit order offset 1..10 ticks away from mid.
            const auto offset = static_cast<sim::Price>(1 + (rng.next() % 10ULL));
            px = (side == sim::Side::Buy) ? (midTicks - offset) : (midTicks + offset);
        } else {
            // Occasional marketable crossing order (+1..3 ticks through mid).
            const auto cross = static_cast<sim::Price>(1 + (rng.next() % 3ULL));
            px = (side == sim::Side::Buy) ? (midTicks + cross) : (midTicks - cross);
        }
        if (px < 1) px = 1;

        const sim::OrderId id = nextId++;
        if (live.size() < 4096) {
            live.push_back({id, symIdx, side});
        }

        line.clear();
        line += std::to_string(ts);
        line += ",A,";
        line += symbols[symIdx];
        line += ',';
        line += std::to_string(id);
        line += ',';
        line += (side == sim::Side::Buy ? 'B' : 'S');
        line += ',';
        line += std::to_string(px);
        line += ',';
        line += std::to_string(qty);
        line += '\n';
        out.write(line.data(), static_cast<std::streamsize>(line.size()));
    }

    out.flush();
    std::cout << "Generated " << cfg.numEvents << " events (seed=" << cfg.seed
              << ", symbols=" << cfg.numSymbols << ") -> " << cfg.outPath << "\n";
    return 0;
}
