#pragma once

#include "ecs_render/batch_filter.h"
#include "ecs_render/batch_key.h"
#include "ecs_render/batch_table.h"
#include "ecs_render/render_world.h"
#include "ecs_render/visibility.h"

#include <cstdint>
#include <vector>

namespace hbg::ecs_render {

inline constexpr std::uint32_t kMaxInstancesPerDrawRange = 65535u;

enum class DrawCommandFlags : std::uint32_t {
    None = 0,
    HasMotion = 1u << 0,
    IsLightMapped = 1u << 1,
    HasSortingPosition = 1u << 2,
    FlipWinding = 1u << 3,
};

constexpr DrawCommandFlags operator|(const DrawCommandFlags lhs, const DrawCommandFlags rhs) {
    return static_cast<DrawCommandFlags>(static_cast<std::uint32_t>(lhs) |
                                         static_cast<std::uint32_t>(rhs));
}

constexpr DrawCommandFlags& operator|=(DrawCommandFlags& lhs, const DrawCommandFlags rhs) {
    lhs = lhs | rhs;
    return lhs;
}

constexpr bool hasDrawCommandFlag(const DrawCommandFlags value, const DrawCommandFlags flag) {
    return (static_cast<std::uint32_t>(value) & static_cast<std::uint32_t>(flag)) != 0;
}

struct DrawCommandSettings {
    std::uint32_t filterIndex = 0;
    std::uint32_t flags = 0;
    std::uint32_t materialId = UINT32_MAX;
    std::uint32_t meshId = UINT32_MAX;
    std::uint16_t splitMask = 0;
    std::uint16_t submesh = 0;
    BatchId batch = kInvalidBatch;

    bool operator==(const DrawCommandSettings&) const = default;
    bool operator<(const DrawCommandSettings& other) const;
    bool hasSortingPosition() const;
};

struct DrawCommand {
    DrawCommandSettings settings;
    std::uint32_t visibleOffset = 0;
    std::uint32_t visibleCount = 0;
    std::uint32_t sortingPositionOffset = 0;
};

struct DrawCommandRange {
    BatchFilterSettings filterSettings{};
    std::uint32_t drawCommandsBegin = 0;
    std::uint32_t drawCommandsCount = 0;
};

struct DrawCommandBin {
    std::uint32_t instanceCount = 0;
    std::uint32_t instanceOffset = 0;
    std::uint32_t drawCommandOffset = 0;
    bool hasSortingPosition = false;
};

struct DrawCommandOutput {
    std::vector<std::uint32_t> visibleInstances;
    std::vector<Vec3> sortingPositions;
    std::vector<DrawCommand> drawCommands;
    std::vector<DrawCommandRange> drawRanges;
    std::vector<DrawCommandBin> bins;

    std::uint32_t visibleInstanceCount() const noexcept {
        return static_cast<std::uint32_t>(visibleInstances.size());
    }
};

DrawCommandOutput generateDrawCommands(const ViewVisibility& visibility, const BatchTable& table,
                                       const RenderWorld& renderWorld);

} // namespace hbg::ecs_render
