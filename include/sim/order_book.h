#pragma once

#include "sim/types.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <vector>

namespace sim {

// Data-oriented limit order book (v0.2):
// - Contiguous intrusive order pool (O(1) alloc/free, zero per-order heap allocations)
// - Flat open-addressing hash table for OrderId -> node index (zero node allocations)
// - Direct-indexed 16,384-tick price ladder centered on first order price for O(1) touch access
//   with automatic overflow map fallback for extreme out-of-range prices.
class OrderBook {
public:
    struct Fill {
        OrderId makerId{};
        OrderId takerId{};
        Price price{};
        Qty qty{};

        bool operator==(const Fill&) const = default;
    };

    explicit OrderBook(std::size_t initialOrderCap = 65536);

    void add(OrderId id, Side side, Price px, Qty qty, std::vector<Fill>& out);
    bool cancel(OrderId id);
    bool reduce(OrderId id, Qty qty);

    [[nodiscard]] std::optional<Price> bestBid() const noexcept;
    [[nodiscard]] std::optional<Price> bestAsk() const noexcept;
    [[nodiscard]] Qty depth(Side side, Price px) const noexcept;
    [[nodiscard]] Qty depthWithin(Side side, Price ticksFromBest) const noexcept;
    [[nodiscard]] std::size_t orderCount() const noexcept { return activeOrders_; }

private:
    static constexpr std::uint32_t kNullIdx = std::numeric_limits<std::uint32_t>::max();
    static constexpr std::size_t kLadderSize = 16384;

    struct OrderNode {
        OrderId id{};
        Price price{};
        Qty qty{};
        std::uint32_t prev{kNullIdx};
        std::uint32_t next{kNullIdx};
        Side side{Side::Buy};
        bool active{false};
    };

    struct Level {
        std::uint32_t head{kNullIdx};
        std::uint32_t tail{kNullIdx};
        Qty totalQty{0};

        [[nodiscard]] bool empty() const noexcept { return head == kNullIdx; }
    };

    struct HashSlot {
        OrderId key{0};
        std::uint32_t nodeIdx{kNullIdx};
        std::uint8_t state{0};  // 0 = empty, 1 = occupied, 2 = tombstone
    };

    using OverflowBidMap = std::map<Price, Level, std::greater<Price>>;
    using OverflowAskMap = std::map<Price, Level, std::less<Price>>;

    // Intrusive pool helpers
    std::uint32_t allocNode(OrderId id, Side side, Price px, Qty qty);
    void freeNode(std::uint32_t idx) noexcept;

    // Flat open-addressing hash map helpers (OrderId -> nodeIdx)
    void indexInsert(OrderId id, std::uint32_t nodeIdx);
    [[nodiscard]] std::uint32_t indexFind(OrderId id) const noexcept;
    void indexErase(OrderId id) noexcept;
    void indexRehash(std::size_t newCap);

    // Price-level list helpers
    void levelPushBack(Level& lvl, std::uint32_t nodeIdx) noexcept;
    void levelUnlink(Level& lvl, std::uint32_t nodeIdx) noexcept;

    [[nodiscard]] bool inLadder(Price px) const noexcept {
        return ladderInit_ && px >= basePx_ &&
               static_cast<std::size_t>(px - basePx_) < kLadderSize;
    }
    [[nodiscard]] std::size_t ladderOffset(Price px) const noexcept {
        return static_cast<std::size_t>(px - basePx_);
    }
    void ensureLadderInit(Price px);
    void advanceBestBid() noexcept;
    void advanceBestAsk() noexcept;

    void matchBuy(OrderId takerId, Price limitPx, Qty& remaining, std::vector<Fill>& out);
    void matchSell(OrderId takerId, Price limitPx, Qty& remaining, std::vector<Fill>& out);

    std::vector<OrderNode> pool_;
    std::uint32_t freeHead_{kNullIdx};
    std::size_t activeOrders_{0};

    std::vector<HashSlot> index_;
    std::size_t indexUsed_{0};      // occupied + tombstones
    std::size_t indexOccupied_{0};  // occupied only

    bool ladderInit_{false};
    Price basePx_{0};
    std::vector<Level> bidLadder_;
    std::vector<Level> askLadder_;
    std::size_t bestBidIdx_{kLadderSize};  // kLadderSize means none
    std::size_t bestAskIdx_{kLadderSize};

    OverflowBidMap overflowBids_;
    OverflowAskMap overflowAsks_;
};

// Non-owning read-only view exposed to strategies.
class BookView {
public:
    explicit BookView(const OrderBook& book) noexcept : book_(&book) {}

    [[nodiscard]] std::optional<Price> bestBid() const noexcept { return book_->bestBid(); }
    [[nodiscard]] std::optional<Price> bestAsk() const noexcept { return book_->bestAsk(); }

    [[nodiscard]] double mid() const noexcept {
        const auto bid = book_->bestBid();
        const auto ask = book_->bestAsk();
        if (!bid || !ask) {
            return std::numeric_limits<double>::quiet_NaN();
        }
        return 0.5 * (static_cast<double>(*bid) + static_cast<double>(*ask));
    }

    [[nodiscard]] Qty depth(Side side, Price px) const noexcept { return book_->depth(side, px); }

    [[nodiscard]] Qty depthWithin(Side side, Price ticksFromBest) const noexcept {
        return book_->depthWithin(side, ticksFromBest);
    }

private:
    const OrderBook* book_;
};

}  // namespace sim
