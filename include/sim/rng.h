#pragma once

#include <cmath>
#include <cstdint>

namespace sim {

// Deterministic SplitMix64 PRNG with custom Box-Muller normal generator.
// Avoids std::normal_distribution / std::uniform_real_distribution whose outputs
// vary across libstdc++, libc++, and MSVC STL.
class SplitMix64 {
public:
    explicit constexpr SplitMix64(std::uint64_t seed) noexcept : state_(seed) {}

    [[nodiscard]] constexpr std::uint64_t next() noexcept {
        std::uint64_t z = (state_ += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    // Uniform double in [0, 1) with 53 bits of precision.
    [[nodiscard]] double uniform() noexcept {
        return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
    }

    // Standard normal N(0, 1) via deterministic Box-Muller transform.
    [[nodiscard]] double normal() noexcept {
        if (hasSpare_) {
            hasSpare_ = false;
            return spare_;
        }
        constexpr double kTwoPi = 6.283185307179586476925286766559;
        double u1 = uniform();
        while (u1 <= 0.0) {
            u1 = uniform();
        }
        const double u2 = uniform();
        const double mag = std::sqrt(-2.0 * std::log(u1));
        spare_ = mag * std::sin(kTwoPi * u2);
        hasSpare_ = true;
        return mag * std::cos(kTwoPi * u2);
    }

private:
    std::uint64_t state_;
    bool hasSpare_{false};
    double spare_{0.0};
};

}  // namespace sim
