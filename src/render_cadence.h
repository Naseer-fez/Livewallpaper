#pragma once

#include <cstdint>

// Occlusion affects only the render-thread wait cadence. Pause and recovery
// decisions remain owned by their existing paths.
constexpr uint32_t GetOcclusionWaitMilliseconds(bool isThrottled, bool maximumVisuals) {
    if (!isThrottled) return 0;
    return maximumVisuals ? 16u : 1000u;
}
