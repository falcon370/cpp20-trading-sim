#include "sim/engine.h"
#include "sim/events.h"
#include "sim/report.h"
#include "sim/spsc_queue.h"
#include "sim/strategies.h"
#include "sim/types.h"

#include <cstdint>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

struct CliArgs {
    std::string inputPath;
    std::string strategy{"mm"};
    std::string outDir;
    std::uint64_t seed{42};
    std::size_t maxSymbols{16};
    bool threaded{false};
};

bool parseArgs(int argc, char** argv, CliArgs& args) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--input" && i + 1 < argc) {
            args.inputPath = argv[++i];
        } else if (arg == "--strategy" && i + 1 < argc) {
            args.strategy = argv[++i];
        } else if (arg == "--out" && i + 1 < argc) {
            args.outDir = argv[++i];
        } else if (arg == "--seed" && i + 1 < argc) {
            args.seed = std::stoull(argv[++i]);
        } else if (arg == "--threaded") {
            args.threaded = true;
        } else {
            return false;
        }
    }
    return !args.inputPath.empty() && (args.strategy == "mm" || args.strategy == "ema");
}

template <typename Strategy>
void runWithStrategy(Strategy strat, const CliArgs& args, sim::EventReader& reader,
                     const sim::SymbolTable& symbols) {
    sim::RiskLimits limits;
    sim::LatencyModel latency{20'000, 20'000, 5'000};
    sim::Engine<Strategy> engine(std::move(strat), limits, latency, args.maxSymbols, args.seed);

    if (!args.threaded) {
        engine.run(reader);
    } else {
        auto queue = std::make_unique<sim::SpscQueue<sim::MarketEvent, 65536>>();
        std::exception_ptr readerErr;
        std::thread readerThread([&]() {
            try {
                while (auto ev = reader.next()) {
                    while (!queue->tryPush(*ev)) {
                        std::this_thread::yield();
                    }
                }
            } catch (...) {
                readerErr = std::current_exception();
            }
            queue->close();
        });

        sim::SpscEventSource<sim::MarketEvent, 65536> spscSrc(*queue);
        engine.run(spscSrc);
        readerThread.join();
        if (readerErr) std::rethrow_exception(readerErr);
    }

    const sim::ReportSummary s = engine.summary();
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "Strategy=" << args.strategy << (args.threaded ? " [threaded]" : " [single]")
              << " | Events=" << s.eventsProcessed << " | Throughput=" << std::setprecision(0)
              << s.eventsPerSec << " ev/s"
              << " | p50=" << s.p50Ns << "ns p99=" << s.p99Ns << "ns p99.9=" << s.p999Ns << "ns\n"
              << std::setprecision(2) << "Orders=" << s.ordersAccepted << "/" << s.ordersSubmitted
              << " | Fills=" << s.fillsCount << " (fill_rate=" << (s.fillRate * 100.0) << "%)"
              << " | TotalPnL=" << s.totalPnlTicks << " (Realized=" << s.realizedPnlTicks
              << ", Unrealized=" << s.unrealizedPnlTicks << ")"
              << " | MaxDD=" << s.maxDrawdownTicks << " | SharpeLike=" << s.sharpeLike << "\n";

    if (!args.outDir.empty()) {
        sim::Reporter::writeFiles(args.outDir, symbols, engine.fills(), engine.equityCurve(), s);
    }
}

}  // namespace

int main(int argc, char** argv) {
    CliArgs args;
    if (!parseArgs(argc, argv, args)) {
        std::cerr << "Usage: replay --strategy <mm|ema> --input <events.csv> [--seed 42] "
                     "[--out dir] [--threaded]\n";
        return 1;
    }

    std::ifstream in(args.inputPath, std::ios::binary);
    if (!in) {
        std::cerr << "Failed to open input file: " << args.inputPath << "\n";
        return 1;
    }

    std::vector<char> ioBuf(1 << 20);
    in.rdbuf()->pubsetbuf(ioBuf.data(), static_cast<std::streamsize>(ioBuf.size()));

    sim::SymbolTable symbols;
    sim::EventReader reader(in, symbols);

    try {
        if (args.strategy == "mm") {
            sim::MarketMaker mm(args.maxSymbols, sim::MarketMaker::Config{});
            runWithStrategy(std::move(mm), args, reader, symbols);
        } else {
            sim::EmaCrossover ema(args.maxSymbols, sim::EmaCrossover::Config{});
            runWithStrategy(std::move(ema), args, reader, symbols);
        }
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << "\n";
        return 1;
    }
    return 0;
}
