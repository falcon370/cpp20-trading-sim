#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sim {

using Timestamp = std::int64_t;  // nanoseconds since start of day
using Price = std::int64_t;      // integer ticks
using Qty = std::int64_t;        // integer shares/contracts
using OrderId = std::uint64_t;
using SymbolId = std::uint32_t;  // compact integer mapped once at load time

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };

[[nodiscard]] constexpr int sign(Side s) noexcept {
    return s == Side::Buy ? +1 : -1;
}

// Maps ticker strings to compact SymbolId integers once at load time
// so the hot path never touches std::string.
class SymbolTable {
public:
    SymbolId intern(std::string_view symbol);
    [[nodiscard]] const std::string& name(SymbolId id) const;
    [[nodiscard]] std::size_t size() const noexcept { return names_.size(); }

private:
    std::unordered_map<std::string, SymbolId> ids_;
    std::vector<std::string> names_;
};

}  // namespace sim
