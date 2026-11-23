#pragma once

#include "ecs_render/frustum_planes.h"

#include <cstdint>
#include <span>
#include <vector>

namespace hbg::ecs_render {

enum class CullingViewType : std::uint8_t {
    Camera,
    Light,
    Probe,
    Picking,
    SelectionOutline,
};

struct CullingSplit {
    std::vector<Vec4> cullingPlanes;
    std::vector<Vec4> receiverPlanes;
    Vec3 sphereCenter{};
    float sphereRadius = 0.0f;
    float shadowCascadeBlendCullingFactor = 0.0f;
    std::uint8_t mask = 0;
};

struct CullingView {
    CullingViewType type = CullingViewType::Camera;
    std::vector<CullingSplit> splits;
    bool isOrtho = false;
    std::uint32_t cullingLayerMask = 0xffffffffu;
    Vec3 cameraPosition{};
};

std::vector<Vec4> filterBackfacingReceiverPlanes(std::span<const Vec4> planes, bool isOrtho,
                                                 const Vec3& lightDirection,
                                                 const Vec3& lightPosition);

struct CullingSplitData {
    Vec3 sphereCenter{};
    float sphereRadius = 0.0f;
    float shadowCascadeBlendCullingFactor = 0.0f;
    std::uint32_t planePacketOffset = 0;
    std::uint32_t planePacketCount = 0;
    std::uint32_t combinedPlanePacketOffset = 0;
    std::uint32_t combinedPlanePacketCount = 0;
    std::uint8_t mask = 0;
};

class CullingSplits {
public:
    CullingSplits() = default;
    explicit CullingSplits(const CullingView& view) { rebuild(view); }

    void rebuild(const CullingView& view);
    void clear();

    std::size_t splitCount() const noexcept { return m_splits.size(); }
    const CullingSplitData& split(std::size_t index) const { return m_splits[index]; }
    bool hasReceiverPlanes() const noexcept { return m_hasReceiverPlanes; }

    IntersectResult intersectBatch(std::size_t splitIndex, const Bounds& bounds) const;
    IntersectResult intersectInstance(std::size_t splitIndex, const Bounds& bounds) const;
    IntersectResult intersectReceiver(std::size_t splitIndex, const Bounds& bounds) const;

    std::span<const PlanePacket4> splitPackets(std::size_t splitIndex) const;
    std::span<const PlanePacket4> combinedPackets(std::size_t splitIndex) const;

private:
    std::vector<CullingSplitData> m_splits;
    std::vector<PlanePacket4> m_splitPackets;
    std::vector<PlanePacket4> m_combinedPackets;
    std::vector<PlanePacket4> m_receiverPackets;
    std::vector<std::uint32_t> m_receiverOffsets;
    std::vector<std::uint32_t> m_receiverCounts;
    bool m_hasReceiverPlanes = false;
};

} // namespace hbg::ecs_render
