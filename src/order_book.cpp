#include "sim/order_book.h"

#include <algorithm>

namespace sim {
namespace {

inline std::size_t hashOrderId(OrderId id) noexcept {
    std::uint64_t x = id;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return static_cast<std::size_t>(x ^ (x >> 31));
}

std::size_t nextPow2(std::size_t n) noexcept {
    std::size_t p = 64;
    while (p < n) p <<= 1;
    return p;
}

}  // namespace

OrderBook::OrderBook(std::size_t initialOrderCap) {
    pool_.reserve(initialOrderCap);
    index_.resize(nextPow2(initialOrderCap * 2));
}

std::uint32_t OrderBook::allocNode(OrderId id, Side side, Price px, Qty qty) {
    std::uint32_t idx = kNullIdx;
    if (freeHead_ != kNullIdx) {
        idx = freeHead_;
        freeHead_ = pool_[idx].next;
        pool_[idx] = OrderNode{id, px, qty, kNullIdx, kNullIdx, side, true};
    } else {
        idx = static_cast<std::uint32_t>(pool_.size());
        pool_.push_back(OrderNode{id, px, qty, kNullIdx, kNullIdx, side, true});
    }
    ++activeOrders_;
    return idx;
}

void OrderBook::freeNode(std::uint32_t idx) noexcept {
    pool_[idx].active = false;
    pool_[idx].next = freeHead_;
    pool_[idx].prev = kNullIdx;
    freeHead_ = idx;
    --activeOrders_;
}

void OrderBook::indexRehash(std::size_t newCap) {
    std::vector<HashSlot> old = std::move(index_);
    index_.assign(newCap, HashSlot{});
    indexUsed_ = 0;
    indexOccupied_ = 0;
    const std::size_t mask = newCap - 1;
    for (const auto& slot : old) {
        if (slot.state == 1) {
            std::size_t pos = hashOrderId(slot.key) & mask;
            while (index_[pos].state == 1) {
                pos = (pos + 1) & mask;
            }
            index_[pos] = slot;
            ++indexUsed_;
            ++indexOccupied_;
        }
    }
}

void OrderBook::indexInsert(OrderId id, std::uint32_t nodeIdx) {
    if ((indexUsed_ + 1) * 10 >= index_.size() * 7) {
        const std::size_t target =
            (indexOccupied_ * 2 >= index_.size() / 2) ? (index_.size() * 2) : index_.size();
        indexRehash(target);
    }
    const std::size_t mask = index_.size() - 1;
    std::size_t pos = hashOrderId(id) & mask;
    std::size_t firstTombstone = index_.size();
    while (index_[pos].state != 0) {
        if (index_[pos].state == 1 && index_[pos].key == id) {
            index_[pos].nodeIdx = nodeIdx;
            return;
        }
        if (index_[pos].state == 2 && firstTombstone == index_.size()) {
            firstTombstone = pos;
        }
        pos = (pos + 1) & mask;
    }
    if (firstTombstone != index_.size()) {
        index_[firstTombstone] = HashSlot{id, nodeIdx, 1};
    } else {
        index_[pos] = HashSlot{id, nodeIdx, 1};
        ++indexUsed_;
    }
    ++indexOccupied_;
}

std::uint32_t OrderBook::indexFind(OrderId id) const noexcept {
    const std::size_t mask = index_.size() - 1;
    std::size_t pos = hashOrderId(id) & mask;
    while (index_[pos].state != 0) {
        if (index_[pos].state == 1 && index_[pos].key == id) {
            return index_[pos].nodeIdx;
        }
        pos = (pos + 1) & mask;
    }
    return kNullIdx;
}

void OrderBook::indexErase(OrderId id) noexcept {
    const std::size_t mask = index_.size() - 1;
    std::size_t pos = hashOrderId(id) & mask;
    while (index_[pos].state != 0) {
        if (index_[pos].state == 1 && index_[pos].key == id) {
            index_[pos].state = 2;  // tombstone
            index_[pos].nodeIdx = kNullIdx;
            --indexOccupied_;
            return;
        }
        pos = (pos + 1) & mask;
    }
}

void OrderBook::levelPushBack(Level& lvl, std::uint32_t nodeIdx) noexcept {
    OrderNode& node = pool_[nodeIdx];
    node.prev = lvl.tail;
    node.next = kNullIdx;
    if (lvl.tail != kNullIdx) {
        pool_[lvl.tail].next = nodeIdx;
    } else {
        lvl.head = nodeIdx;
    }
    lvl.tail = nodeIdx;
    lvl.totalQty += node.qty;
}

void OrderBook::levelUnlink(Level& lvl, std::uint32_t nodeIdx) noexcept {
    const OrderNode& node = pool_[nodeIdx];
    if (node.prev != kNullIdx) {
        pool_[node.prev].next = node.next;
    } else {
        lvl.head = node.next;
    }
    if (node.next != kNullIdx) {
        pool_[node.next].prev = node.prev;
    } else {
        lvl.tail = node.prev;
    }
    lvl.totalQty -= node.qty;
}

void OrderBook::ensureLadderInit(Price px) {
    if (ladderInit_) return;
    basePx_ = px - static_cast<Price>(kLadderSize / 2);
    bidLadder_.assign(kLadderSize, Level{});
    askLadder_.assign(kLadderSize, Level{});
    ladderInit_ = true;
}

void OrderBook::advanceBestBid() noexcept {
    if (bestBidIdx_ == kLadderSize) return;
    while (bestBidIdx_ > 0 && bidLadder_[bestBidIdx_].empty()) {
        --bestBidIdx_;
    }
    if (bidLadder_[bestBidIdx_].empty()) {
        bestBidIdx_ = kLadderSize;
    }
}

void OrderBook::advanceBestAsk() noexcept {
    if (bestAskIdx_ == kLadderSize) return;
    while (bestAskIdx_ < kLadderSize && askLadder_[bestAskIdx_].empty()) {
        ++bestAskIdx_;
    }
}

void OrderBook::matchBuy(OrderId takerId, Price limitPx, Qty& remaining, std::vector<Fill>& out) {
    while (remaining > 0) {
        const auto askOpt = bestAsk();
        if (!askOpt || *askOpt > limitPx) break;

        const Price levelPx = *askOpt;
        const bool fromLadder = inLadder(levelPx);
        Level* lvl = fromLadder ? &askLadder_[ladderOffset(levelPx)] : &overflowAsks_.begin()->second;

        while (remaining > 0 && !lvl->empty()) {
            const std::uint32_t makerIdx = lvl->head;
            OrderNode& maker = pool_[makerIdx];
            const Qty matched = std::min(remaining, maker.qty);
            out.push_back(Fill{maker.id, takerId, levelPx, matched});

            remaining -= matched;
            maker.qty -= matched;
            lvl->totalQty -= matched;

            if (maker.qty == 0) {
                const OrderId makerId = maker.id;
                levelUnlink(*lvl, makerIdx);
                indexErase(makerId);
                freeNode(makerIdx);
            }
        }

        if (lvl->empty()) {
            if (fromLadder) {
                advanceBestAsk();
            } else {
                overflowAsks_.erase(overflowAsks_.begin());
            }
        }
    }
}

void OrderBook::matchSell(OrderId takerId, Price limitPx, Qty& remaining, std::vector<Fill>& out) {
    while (remaining > 0) {
        const auto bidOpt = bestBid();
        if (!bidOpt || *bidOpt < limitPx) break;

        const Price levelPx = *bidOpt;
        const bool fromLadder = inLadder(levelPx);
        Level* lvl = fromLadder ? &bidLadder_[ladderOffset(levelPx)] : &overflowBids_.begin()->second;

        while (remaining > 0 && !lvl->empty()) {
            const std::uint32_t makerIdx = lvl->head;
            OrderNode& maker = pool_[makerIdx];
            const Qty matched = std::min(remaining, maker.qty);
            out.push_back(Fill{maker.id, takerId, levelPx, matched});

            remaining -= matched;
            maker.qty -= matched;
            lvl->totalQty -= matched;

            if (maker.qty == 0) {
                const OrderId makerId = maker.id;
                levelUnlink(*lvl, makerIdx);
                indexErase(makerId);
                freeNode(makerIdx);
            }
        }

        if (lvl->empty()) {
            if (fromLadder) {
                advanceBestBid();
            } else {
                overflowBids_.erase(overflowBids_.begin());
            }
        }
    }
}

void OrderBook::add(OrderId id, Side side, Price px, Qty qty, std::vector<Fill>& out) {
    if (qty <= 0 || px <= 0) return;
    ensureLadderInit(px);

    Qty remaining = qty;
    if (side == Side::Buy) {
        matchBuy(id, px, remaining, out);
        if (remaining > 0) {
            const std::uint32_t nodeIdx = allocNode(id, Side::Buy, px, remaining);
            indexInsert(id, nodeIdx);
            if (inLadder(px)) {
                const std::size_t off = ladderOffset(px);
                levelPushBack(bidLadder_[off], nodeIdx);
                if (bestBidIdx_ == kLadderSize || off > bestBidIdx_) {
                    bestBidIdx_ = off;
                }
            } else {
                levelPushBack(overflowBids_[px], nodeIdx);
            }
        }
    } else {
        matchSell(id, px, remaining, out);
        if (remaining > 0) {
            const std::uint32_t nodeIdx = allocNode(id, Side::Sell, px, remaining);
            indexInsert(id, nodeIdx);
            if (inLadder(px)) {
                const std::size_t off = ladderOffset(px);
                levelPushBack(askLadder_[off], nodeIdx);
                if (bestAskIdx_ == kLadderSize || off < bestAskIdx_) {
                    bestAskIdx_ = off;
                }
            } else {
                levelPushBack(overflowAsks_[px], nodeIdx);
            }
        }
    }
}

bool OrderBook::cancel(OrderId id) {
    const std::uint32_t nodeIdx = indexFind(id);
    if (nodeIdx == kNullIdx) return false;

    const Side side = pool_[nodeIdx].side;
    const Price px = pool_[nodeIdx].price;

    if (inLadder(px)) {
        const std::size_t off = ladderOffset(px);
        if (side == Side::Buy) {
            levelUnlink(bidLadder_[off], nodeIdx);
            if (off == bestBidIdx_ && bidLadder_[off].empty()) {
                advanceBestBid();
            }
        } else {
            levelUnlink(askLadder_[off], nodeIdx);
            if (off == bestAskIdx_ && askLadder_[off].empty()) {
                advanceBestAsk();
            }
        }
    } else {
        if (side == Side::Buy) {
            auto it = overflowBids_.find(px);
            levelUnlink(it->second, nodeIdx);
            if (it->second.empty()) overflowBids_.erase(it);
        } else {
            auto it = overflowAsks_.find(px);
            levelUnlink(it->second, nodeIdx);
            if (it->second.empty()) overflowAsks_.erase(it);
        }
    }

    indexErase(id);
    freeNode(nodeIdx);
    return true;
}

bool OrderBook::reduce(OrderId id, Qty qty) {
    if (qty <= 0) return false;
    const std::uint32_t nodeIdx = indexFind(id);
    if (nodeIdx == kNullIdx) return false;

    OrderNode& node = pool_[nodeIdx];
    if (qty >= node.qty) {
        return cancel(id);
    }

    node.qty -= qty;
    if (inLadder(node.price)) {
        const std::size_t off = ladderOffset(node.price);
        if (node.side == Side::Buy) {
            bidLadder_[off].totalQty -= qty;
        } else {
            askLadder_[off].totalQty -= qty;
        }
    } else {
        if (node.side == Side::Buy) {
            overflowBids_.at(node.price).totalQty -= qty;
        } else {
            overflowAsks_.at(node.price).totalQty -= qty;
        }
    }
    return true;
}

std::optional<Price> OrderBook::bestBid() const noexcept {
    std::optional<Price> best;
    if (bestBidIdx_ != kLadderSize) {
        best = basePx_ + static_cast<Price>(bestBidIdx_);
    }
    if (!overflowBids_.empty()) {
        const Price ov = overflowBids_.begin()->first;
        if (!best || ov > *best) best = ov;
    }
    return best;
}

std::optional<Price> OrderBook::bestAsk() const noexcept {
    std::optional<Price> best;
    if (bestAskIdx_ != kLadderSize) {
        best = basePx_ + static_cast<Price>(bestAskIdx_);
    }
    if (!overflowAsks_.empty()) {
        const Price ov = overflowAsks_.begin()->first;
        if (!best || ov < *best) best = ov;
    }
    return best;
}

Qty OrderBook::depth(Side side, Price px) const noexcept {
    if (inLadder(px)) {
        const std::size_t off = ladderOffset(px);
        return side == Side::Buy ? bidLadder_[off].totalQty : askLadder_[off].totalQty;
    }
    if (side == Side::Buy) {
        const auto it = overflowBids_.find(px);
        return it == overflowBids_.end() ? 0 : it->second.totalQty;
    }
    const auto it = overflowAsks_.find(px);
    return it == overflowAsks_.end() ? 0 : it->second.totalQty;
}

Qty OrderBook::depthWithin(Side side, Price ticksFromBest) const noexcept {
    if (ticksFromBest < 0) return 0;
    const auto bestOpt = (side == Side::Buy) ? bestBid() : bestAsk();
    if (!bestOpt) return 0;

    Qty sum = 0;
    const Price best = *bestOpt;
    if (side == Side::Buy) {
        const Price lo = best - ticksFromBest;
        for (Price px = best; px >= lo; --px) {
            sum += depth(Side::Buy, px);
        }
    } else {
        const Price hi = best + ticksFromBest;
        for (Price px = best; px <= hi; ++px) {
            sum += depth(Side::Sell, px);
        }
    }
    return sum;
}

}  // namespace sim
