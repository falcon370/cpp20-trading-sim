#include "sim/risk.h"

#include <cmath>
#include <cstdlib>

namespace sim {

RiskResult RiskChecker::check(const StrategyOrder& o, Qty currentPos, Qty pendingSameSideSigned,
                              double mid, std::int64_t openOrders,
                              double totalPnlTicks) const noexcept {
    if (o.action == StrategyOrder::Action::Cancel) {
        return o.clientId == 0 ? RiskResult::BadOrder : RiskResult::Ok;
    }

    if (killed_ || totalPnlTicks < -static_cast<double>(limits_.maxLossTicks)) {
        return RiskResult::LossLimit;
    }
    if (o.qty <= 0 || o.price <= 0) {
        return RiskResult::BadOrder;
    }
    if (o.qty > limits_.maxOrderQty) {
        return RiskResult::OrderTooLarge;
    }
    if (openOrders >= limits_.maxOpenOrders) {
        return RiskResult::TooManyOrders;
    }
    if (!std::isnan(mid) && limits_.maxPriceDeviationTicks > 0) {
        if (std::abs(static_cast<double>(o.price) - mid) >
            static_cast<double>(limits_.maxPriceDeviationTicks)) {
            return RiskResult::PriceCollar;
        }
    }

    const Qty signedOrderQty = static_cast<Qty>(sign(o.side)) * o.qty;
    const Qty projected = currentPos + pendingSameSideSigned + signedOrderQty;
    if (std::llabs(projected) > limits_.maxPosition) {
        return RiskResult::PositionLimit;
    }
    return RiskResult::Ok;
}

}  // namespace sim
