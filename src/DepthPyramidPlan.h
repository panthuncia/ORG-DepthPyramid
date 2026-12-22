#pragma once

// How the pass splits a texture's reduction into dispatches. No graph or device: the module's GPU test runs the same plan.

#include <algorithm>
#include <array>
#include <cstdint>

#include <ORGDepthPyramid/DepthPyramid.h>

namespace org::depthpyramid::detail {

// SPD writes at most 12 mips in one dispatch.
inline constexpr uint32_t kDispatchMips = 12;
// Every SPD work group reduces its own 64x64 texels through six mips; the last one to finish makes the mips after those from a
// single 64x64 block, which holds the whole sixth mip only while the source is at most 4096 wide and high.
inline constexpr uint32_t kGroupTexels = 64;
inline constexpr uint32_t kGroupMips = 6;

// One dispatch: it reads the mip `source` and writes the `mips` after it.
struct Dispatch {
    uint32_t source = 0, mips = 0;
    uint32_t groupsX = 0, groupsY = 0;
    uint32_t validWidth = 0, validHeight = 0; // source texels past these read as 0
};

struct Plan {
    std::array<Dispatch, 2> dispatches{};
    uint32_t count = 0;
};

// The dispatches for a texture of `mips` generated mips (at most kMaxGeneratedMips). The padded size is mip 0's; the real size
// bounds what mip 0 holds. One dispatch up to 4096 padded texels. Past that, one that stops at the sixth mip and one that
// continues from it, which is enough for a source of 262144.
inline Plan PlanReduction(uint32_t paddedWidth, uint32_t paddedHeight, uint32_t realWidth, uint32_t realHeight, uint32_t mips) {
    Plan plan;
    Dispatch next{ .validWidth = realWidth, .validHeight = realHeight };
    uint32_t width = std::max(1u, paddedWidth), height = std::max(1u, paddedHeight);
    while (mips != 0u && plan.count < plan.dispatches.size()) {
        const bool lastGroupHoldsTheRest = std::max(width, height) <= kGroupTexels * kGroupTexels;
        next.mips = std::min(mips, lastGroupHoldsTheRest ? kDispatchMips : kGroupMips);
        next.groupsX = (width - 1u) / kGroupTexels + 1u;
        next.groupsY = (height - 1u) / kGroupTexels + 1u;
        plan.dispatches[plan.count++] = next;
        mips -= next.mips;
        width = std::max(1u, width >> next.mips);
        height = std::max(1u, height >> next.mips);
        // The mips after the first are padded already: all of the source is valid.
        next = { .source = next.source + next.mips, .validWidth = width, .validHeight = height };
    }
    return plan;
}

} // namespace org::depthpyramid::detail
