#pragma once

#include <cstddef>
#include <cstdint>

namespace hbg::ecs_render {

using BatchId = std::uint32_t;

inline constexpr BatchId kInvalidBatch = UINT32_MAX;
inline constexpr std::uint32_t kInvalidBatchSlot = UINT32_MAX;

inline constexpr std::uint32_t kMaxBytesPerBatch = 16u * 1024u * 1024u;
inline constexpr std::uint32_t kMaxInstanceAttributes = 16;
inline constexpr std::uint32_t kMaxInstancesPerDrawCommand = 4096;
inline constexpr std::uint32_t kMaxDrawCommandsPerDrawRange = 512;

struct BatchKey {
    std::uint32_t meshId = UINT32_MAX;
    std::uint32_t materialId = UINT32_MAX;
    std::uint32_t propertyLayoutId = 0;
    std::uint32_t pipelineState = 0;
    std::uint16_t submesh = 0;
    std::uint16_t filterIndex = 0;
    std::uint8_t lodIndex = 0;
    std::uint32_t lightmapSet = 0;

    bool operator==(const BatchKey&) const = default;
};

struct BatchKeyHash {
    std::size_t operator()(const BatchKey& key) const noexcept {
        std::uint64_t hash = 1469598103934665603ull;

        auto mix = [&hash](std::uint64_t value) {
            hash ^= value;
            hash *= 1099511628211ull;
        };

        mix(key.meshId);
        mix(key.materialId);
        mix(key.propertyLayoutId);
        mix(key.pipelineState);
        mix(key.submesh);
        mix(key.filterIndex);
        mix(key.lodIndex);
        mix(key.lightmapSet);

        return static_cast<std::size_t>(hash ^ (hash >> 32));
    }
};

} // namespace hbg::ecs_render
