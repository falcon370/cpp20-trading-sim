#include "sim/events.h"

#include <array>
#include <charconv>
#include <istream>
#include <stdexcept>
#include <string_view>

namespace sim {
namespace {

template <typename IntT>
bool parseInt(std::string_view sv, IntT& out) noexcept {
    if (sv.empty()) return false;
    const char* first = sv.data();
    const char* last = sv.data() + sv.size();
    auto [ptr, ec] = std::from_chars(first, last, out);
    return ec == std::errc{} && ptr == last;
}

bool splitSevenFields(std::string_view line, std::array<std::string_view, 7>& fields) noexcept {
    std::size_t start = 0;
    for (std::size_t idx = 0; idx < 6; ++idx) {
        const std::size_t comma = line.find(',', start);
        if (comma == std::string_view::npos) return false;
        fields[idx] = line.substr(start, comma - start);
        start = comma + 1;
    }
    if (line.find(',', start) != std::string_view::npos) return false;  // extra trailing comma
    fields[6] = line.substr(start);
    return true;
}

[[noreturn]] void throwLineError(std::size_t line, std::string_view msg) {
    throw std::runtime_error("EventReader error on line " + std::to_string(line) + ": " +
                             std::string(msg));
}

}  // namespace

std::optional<MarketEvent> EventReader::next() {
    while (std::getline(in_, lineBuf_)) {
        ++line_;
        std::string_view sv(lineBuf_);
        if (!sv.empty() && sv.back() == '\r') {
            sv.remove_suffix(1);
        }
        if (sv.empty() || sv.front() == '#') {
            continue;
        }
        // Skip optional CSV header on the first non-empty line.
        if (line_ == 1 && sv.starts_with("ts,")) {
            continue;
        }

        std::array<std::string_view, 7> f{};
        if (!splitSevenFields(sv, f)) {
            throwLineError(line_, "expected exactly 7 comma-separated fields");
        }

        MarketEvent ev{};

        if (!parseInt(f[0], ev.ts) || ev.ts < 0) {
            throwLineError(line_, "invalid timestamp");
        }
        if (hasLastTs_ && ev.ts < lastTs_) {
            throwLineError(line_, "non-monotone timestamp");
        }

        if (f[1].size() != 1) {
            throwLineError(line_, "unknown event kind");
        }
        switch (f[1][0]) {
            case 'A':
                ev.kind = MarketEvent::Kind::Add;
                break;
            case 'C':
                ev.kind = MarketEvent::Kind::Cancel;
                break;
            case 'T':
                ev.kind = MarketEvent::Kind::Trade;
                break;
            default:
                throwLineError(line_, "unknown event kind");
        }

        if (f[2].empty()) {
            throwLineError(line_, "empty symbol");
        }
        ev.sym = symbols_.intern(f[2]);

        if (!parseInt(f[3], ev.id)) {
            throwLineError(line_, "invalid order id");
        }

        if (f[4].size() != 1) {
            throwLineError(line_, "invalid side");
        }
        if (f[4][0] == 'B') {
            ev.side = Side::Buy;
        } else if (f[4][0] == 'S') {
            ev.side = Side::Sell;
        } else {
            throwLineError(line_, "invalid side");
        }

        if (!parseInt(f[5], ev.price)) {
            throwLineError(line_, "invalid price");
        }
        if (!parseInt(f[6], ev.qty)) {
            throwLineError(line_, "invalid quantity");
        }

        if (ev.kind != MarketEvent::Kind::Cancel) {
            if (ev.price <= 0) {
                throwLineError(line_, "price must be positive");
            }
            if (ev.qty <= 0) {
                throwLineError(line_, "quantity must be positive");
            }
        } else if (ev.qty < 0 || ev.price < 0) {
            throwLineError(line_, "negative price or quantity on cancel");
        }

        lastTs_ = ev.ts;
        hasLastTs_ = true;
        return ev;
    }
    return std::nullopt;
}

}  // namespace sim
