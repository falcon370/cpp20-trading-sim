#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <optional>
#include <thread>
#include <type_traits>

namespace sim {

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)  // intentional cache-line padding to prevent false sharing
#endif

// Lock-free Single-Producer Single-Consumer (SPSC) bounded ring buffer.
// Cache-line aligned indices + shadow index caching minimize cross-core MESI traffic.
template <typename T, std::size_t Capacity>
class SpscQueue {
    static_assert((Capacity & (Capacity - 1)) == 0 && Capacity >= 2,
                  "SpscQueue Capacity must be a power of 2 >= 2");
    static_assert(std::is_trivially_copyable_v<T>, "SpscQueue element must be trivially copyable");

public:
    bool tryPush(const T& item) noexcept {
        const std::size_t w = writeIdx_.load(std::memory_order_relaxed);
        const std::size_t nextW = w + 1;
        if (nextW - cachedReadIdx_ > Capacity) {
            cachedReadIdx_ = readIdx_.load(std::memory_order_acquire);
            if (nextW - cachedReadIdx_ > Capacity) {
                return false;
            }
        }
        buf_[w & kMask] = item;
        writeIdx_.store(nextW, std::memory_order_release);
        return true;
    }

    bool tryPop(T& out) noexcept {
        const std::size_t r = readIdx_.load(std::memory_order_relaxed);
        if (r == cachedWriteIdx_) {
            cachedWriteIdx_ = writeIdx_.load(std::memory_order_acquire);
            if (r == cachedWriteIdx_) {
                return false;
            }
        }
        out = buf_[r & kMask];
        readIdx_.store(r + 1, std::memory_order_release);
        return true;
    }

    void close() noexcept { closed_.store(true, std::memory_order_release); }
    [[nodiscard]] bool isClosed() const noexcept {
        return closed_.load(std::memory_order_acquire);
    }

private:
    static constexpr std::size_t kMask = Capacity - 1;

    alignas(64) std::atomic<std::size_t> writeIdx_{0};
    std::size_t cachedReadIdx_{0};

    alignas(64) std::atomic<std::size_t> readIdx_{0};
    std::size_t cachedWriteIdx_{0};

    alignas(64) std::atomic<bool> closed_{false};
    alignas(64) std::array<T, Capacity> buf_{};
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

// Consumer-side EventSource adapter backed by an SpscQueue fed by a reader thread.
template <typename T, std::size_t Capacity>
class SpscEventSource {
public:
    explicit SpscEventSource(SpscQueue<T, Capacity>& q) noexcept : q_(q) {}

    [[nodiscard]] std::optional<T> next() noexcept {
        T item{};
        while (true) {
            if (q_.tryPop(item)) {
                return item;
            }
            if (q_.isClosed()) {
                // Drain any final item written before close().
                if (q_.tryPop(item)) return item;
                return std::nullopt;
            }
            std::this_thread::yield();
        }
    }

private:
    SpscQueue<T, Capacity>& q_;
};

}  // namespace sim
