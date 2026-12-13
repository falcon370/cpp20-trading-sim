#pragma once

#include "sim/order_book.h"
#include "sim/types.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace sim {

struct StrategyOrder {
    enum class Action : std::uint8_t { New = 0, Cancel = 1 } action{Action::New};
    SymbolId sym{};
    Side side{};
    Price price{};
    Qty qty{};
    OrderId clientId{};  // for Cancel: clientId of the resting/in-flight order to cancel
};

// Fixed-capacity preallocated buffer so strategies never allocate on the hot path.
class OrderSink {
public:
    static constexpr std::size_t kCapacity = 64;

    bool send(const StrategyOrder& order) noexcept {
        if (n_ == kCapacity) return false;
        buf_[n_++] = order;
        return true;
    }

    [[nodiscard]] std::size_t size() const noexcept { return n_; }
    [[nodiscard]] bool empty() const noexcept { return n_ == 0; }
    [[nodiscard]] const StrategyOrder* begin() const noexcept { return buf_.data(); }
    [[nodiscard]] const StrategyOrder* end() const noexcept { return buf_.data() + n_; }
    void clear() noexcept { n_ = 0; }

private:
    std::array<StrategyOrder, kCapacity> buf_{};
    std::size_t n_{0};
};

struct StrategyFill {
    Timestamp ts{};
    OrderId clientId{};
    SymbolId sym{};
    Side side{};
    Price price{};
    Qty qty{};

    bool operator==(const StrategyFill&) const = default;
};

}  // namespace sim
