#include "sim/portfolio.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace sim {

Portfolio::Portfolio(std::size_t nSymbols, std::int64_t initialCashTicks)
    : pos_(nSymbols), initialCashTicks_(initialCashTicks), cashTicks_(initialCashTicks) {}

void Portfolio::onFill(SymbolId sym, Side side, Price px, Qty qty) {
    if (qty <= 0) {
        return;
    }

    Position& p = pos_[sym];
    const Qty signedQty = static_cast<Qty>(sign(side)) * qty;
    cashTicks_ -= signedQty * px;

    if (p.qty == 0 || ((p.qty > 0) == (signedQty > 0))) {
        // Opening a new position or increasing an existing position in the same direction.
        p.costBasis += static_cast<double>(signedQty) * static_cast<double>(px);
        p.qty += signedQty;
        return;
    }

    // Reducing an existing position or flipping through zero.
    const Qty absPos = std::llabs(p.qty);
    const Qty absFill = qty;
    const double avgEntry = p.costBasis / static_cast<double>(p.qty);
    const Qty closing = std::min(absPos, absFill);
    const double dir = (p.qty > 0) ? 1.0 : -1.0;

    p.realized += (static_cast<double>(px) - avgEntry) * static_cast<double>(closing) * dir;

    if (absFill < absPos) {
        // Partial close: keep remaining position at the same average entry price.
        p.qty += signedQty;
        p.costBasis = avgEntry * static_cast<double>(p.qty);
    } else if (absFill == absPos) {
        // Exact flat close.
        p.qty = 0;
        p.costBasis = 0.0;
    } else {
        // Flipped through zero: open remainder in the new direction at fill price px.
        const Qty remainder = absFill - absPos;
        p.qty = (signedQty > 0) ? remainder : -remainder;
        p.costBasis = static_cast<double>(p.qty) * static_cast<double>(px);
    }
}

double Portfolio::avgEntryPrice(SymbolId sym) const noexcept {
    const Position& p = pos_[sym];
    if (p.qty == 0) return 0.0;
    return p.costBasis / static_cast<double>(p.qty);
}

double Portfolio::unrealizedPnl(SymbolId sym, double markPx) const noexcept {
    const Position& p = pos_[sym];
    if (p.qty == 0) return 0.0;
    return static_cast<double>(p.qty) * markPx - p.costBasis;
}

double Portfolio::totalRealizedPnl() const noexcept {
    double sum = 0.0;
    for (const Position& p : pos_) {
        sum += p.realized;
    }
    return sum;
}

double Portfolio::totalUnrealizedPnl(std::span<const double> marks) const noexcept {
    double sum = 0.0;
    for (std::size_t i = 0; i < pos_.size(); ++i) {
        if (pos_[i].qty != 0) {
            sum += static_cast<double>(pos_[i].qty) * marks[i] - pos_[i].costBasis;
        }
    }
    return sum;
}

double Portfolio::equity(std::span<const double> marks) const noexcept {
    double eq = static_cast<double>(cashTicks_);
    for (std::size_t i = 0; i < pos_.size(); ++i) {
        if (pos_[i].qty != 0) {
            eq += static_cast<double>(pos_[i].qty) * marks[i];
        }
    }
    return eq;
}

double Portfolio::totalPnl(std::span<const double> marks) const noexcept {
    return equity(marks) - static_cast<double>(initialCashTicks_);
}

}  // namespace sim
