#pragma once

#include "sim/strategy.h"
#include "sim/types.h"

#include <cstdint>

namespace sim {

struct RiskLimits {
    Qty maxOrderQty{1'000};
    Qty maxPosition{5'000};           // absolute projected position per symbol
    Price maxPriceDeviationTicks{50}; // collar around current mid price
    std::int64_t maxOpenOrders{200};
    std::int64_t maxLossTicks{1'000'000};  // kill switch if total PnL < -maxLossTicks
};

enum class RiskResult : std::uint8_t {
    Ok = 0,
    OrderTooLarge = 1,
    PositionLimit = 2,
    PriceCollar = 3,
    TooManyOrders = 4,
    LossLimit = 5,
    BadOrder = 6,
    Count = 7
};

class RiskChecker {
public:
    explicit RiskChecker(RiskLimits limits) noexcept : limits_(limits) {}

    // Checks a StrategyOrder before it leaves for the venue.
    // pendingSameSideSigned: signed sum of in-flight + resting strategy qty on o.side
    //   (+qty for Buy, -qty for Sell).
    [[nodiscard]] RiskResult check(const StrategyOrder& o, Qty currentPos,
                                   Qty pendingSameSideSigned, double mid,
                                   std::int64_t openOrders,
                                   double totalPnlTicks) const noexcept;

    [[nodiscard]] bool shouldKill(double totalPnlTicks) const noexcept {
        return killed_ || totalPnlTicks < -static_cast<double>(limits_.maxLossTicks);
    }

    void kill() noexcept { killed_ = true; }
    [[nodiscard]] bool isKilled() const noexcept { return killed_; }
    [[nodiscard]] const RiskLimits& limits() const noexcept { return limits_; }

private:
    RiskLimits limits_;
    bool killed_{false};
};

}  // namespace sim
