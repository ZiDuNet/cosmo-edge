#pragma once

#include <atomic>
#include <cstdint>

namespace cosmo::media {

// Process-wide counters used by the lightweight runtime metrics API. Counters
// are monotonic; consumers derive rates from successive samples.
inline std::atomic<uint64_t>& DecodedFrameCounter() {
    static std::atomic<uint64_t> counter{0};
    return counter;
}

inline void RecordDecodedFrame(uint64_t frames = 1) {
    DecodedFrameCounter().fetch_add(frames, std::memory_order_relaxed);
}

inline uint64_t DecodedFrames() {
    return DecodedFrameCounter().load(std::memory_order_relaxed);
}

}  // namespace cosmo::media
