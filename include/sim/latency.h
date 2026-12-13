#pragma once

#include "sim/rng.h"
#include "sim/types.h"

namespace sim {

struct LatencyModel {
    Timestamp strategyToVenueNs{20'000};  // 20 microseconds one-way
    Timestamp venueToStrategyNs{20'000};
    Timestamp jitterNs{0};                // uniform jitter in [0, jitterNs) from seeded RNG

    [[nodiscard]] Timestamp sampleToVenue(SplitMix64& rng) const noexcept {
        return sample(rng, strategyToVenueNs);
    }

    [[nodiscard]] Timestamp sampleToStrategy(SplitMix64& rng) const noexcept {
        return sample(rng, venueToStrategyNs);
    }

private:
    [[nodiscard]] Timestamp sample(SplitMix64& rng, Timestamp base) const noexcept {
        if (jitterNs <= 0) return base;
        return base + static_cast<Timestamp>(rng.uniform() * static_cast<double>(jitterNs));
    }
};

}  // namespace sim
