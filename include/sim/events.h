#pragma once

#include "sim/types.h"

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>

namespace sim {

struct MarketEvent {
    Timestamp ts{};
    OrderId id{};
    Price price{};
    Qty qty{};
    SymbolId sym{};
    enum class Kind : std::uint8_t { Add = 0, Cancel = 1, Trade = 2 } kind{};
    Side side{};
};
static_assert(sizeof(MarketEvent) == 40, "MarketEvent must remain compact (40 bytes)");

// Reads CSV lines of format:
//   ts,kind,sym,id,side,price,qty
// Example:
//   1000,A,AAPL,17,B,10050,100
//   1200,C,AAPL,17,B,0,0
//   1500,T,AAPL,0,S,10050,50
class EventReader {
public:
    EventReader(std::istream& in, SymbolTable& symbols) : in_(in), symbols_(symbols) {}

    // Returns std::nullopt at EOF.
    // Throws std::runtime_error containing the 1-based line number on invalid input.
    [[nodiscard]] std::optional<MarketEvent> next();

    [[nodiscard]] std::size_t lineNumber() const noexcept { return line_; }

private:
    std::istream& in_;
    SymbolTable& symbols_;
    std::string lineBuf_;
    std::size_t line_{0};
    Timestamp lastTs_{-1};
    bool hasLastTs_{false};
};

}  // namespace sim
