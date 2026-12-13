#pragma once

#include "sim/types.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace sim {

struct Position {
    Qty qty{0};            // signed: > 0 long, < 0 short
    double costBasis{0.0}; // signed open cost basis: qty * avgEntryPrice
    double realized{0.0};  // realized PnL in tick-quantity units
};

// Average-cost portfolio accounting in tick-quantity units.
// Maintains exact invariant: realized + unrealized == equity - initialEquity
// across longs, shorts, partial closes, and flips through zero.
class Portfolio {
public:
    explicit Portfolio(std::size_t nSymbols, std::int64_t initialCashTicks = 0);

    void onFill(SymbolId sym, Side side, Price px, Qty qty);

    [[nodiscard]] std::int64_t cash() const noexcept { return cashTicks_; }
    [[nodiscard]] std::int64_t initialCash() const noexcept { return initialCashTicks_; }
    [[nodiscard]] Qty position(SymbolId sym) const noexcept { return pos_[sym].qty; }
    [[nodiscard]] const Position& positionInfo(SymbolId sym) const noexcept { return pos_[sym]; }

    [[nodiscard]] double avgEntryPrice(SymbolId sym) const noexcept;
    [[nodiscard]] double realizedPnl(SymbolId sym) const noexcept { return pos_[sym].realized; }
    [[nodiscard]] double unrealizedPnl(SymbolId sym, double markPx) const noexcept;
    [[nodiscard]] double totalRealizedPnl() const noexcept;
    [[nodiscard]] double totalUnrealizedPnl(std::span<const double> marks) const noexcept;
    [[nodiscard]] double equity(std::span<const double> marks) const noexcept;
    [[nodiscard]] double totalPnl(std::span<const double> marks) const noexcept;

private:
    std::vector<Position> pos_;
    std::int64_t initialCashTicks_{0};
    std::int64_t cashTicks_{0};
};

}  // namespace sim
