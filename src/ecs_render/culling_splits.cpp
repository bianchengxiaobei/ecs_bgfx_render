#include "ecs_render/culling_splits.h"

#include <algorithm>
#include <cmath>

namespace hbg::ecs_render {

std::vector<Vec4> filterBackfacingReceiverPlanes(const std::span<const Vec4> planes,
                                                 const bool isOrtho,
                                                 const Vec3& lightDirection,
                                                 const Vec3& lightPosition) {
    std::vector<Vec4> result;
    result.reserve(planes.size());
    constexpr float kEpsilon = 1.0e-12f;
    for (const Vec4& plane : planes) {
        const bool backfacing =
            isOrtho ? dot(Vec3(plane.x, plane.y, plane.z), lightDirection) < -kEpsilon
                    : (plane.x * lightPosition.x + plane.y * lightPosition.y +
                           plane.z * lightPosition.z + plane.w) > 0.0f;
        if (backfacing) {
            result.push_back(plane);
        }
    }
    return result;
}

void CullingSplits::clear() {
    m_splits.clear();
    m_splitPackets.clear();
    m_combinedPackets.clear();
    m_receiverPackets.clear();
    m_receiverOffsets.clear();
    m_receiverCounts.clear();
    m_hasReceiverPlanes = false;
}

void CullingSplits::rebuild(const CullingView& view) {
    clear();
    m_splits.reserve(view.splits.size());
    m_receiverOffsets.reserve(view.splits.size());
    m_receiverCounts.reserve(view.splits.size());

    for (std::size_t index = 0; index < view.splits.size(); ++index) {
        const CullingSplit& source = view.splits[index];
        CullingSplitData data;
        data.sphereCenter = source.sphereCenter;
        data.sphereRadius = source.sphereRadius;
        data.shadowCascadeBlendCullingFactor = source.shadowCascadeBlendCullingFactor;
        data.mask = source.mask != 0
                        ? source.mask
                        : static_cast<std::uint8_t>(1u << (index & 7u));

        std::vector<PlanePacket4> splitPackets;
        buildPlanePackets(source.cullingPlanes, splitPackets);
        data.planePacketOffset = static_cast<std::uint32_t>(m_splitPackets.size());
        data.planePacketCount = static_cast<std::uint32_t>(splitPackets.size());
        m_splitPackets.insert(m_splitPackets.end(), splitPackets.begin(), splitPackets.end());

        std::vector<PlanePacket4> receiverPackets;
        buildPlanePackets(source.receiverPlanes, receiverPackets);
        if (!receiverPackets.empty()) {
            m_hasReceiverPlanes = true;
        }
        m_receiverOffsets.push_back(static_cast<std::uint32_t>(m_receiverPackets.size()));
        m_receiverCounts.push_back(static_cast<std::uint32_t>(receiverPackets.size()));
        m_receiverPackets.insert(m_receiverPackets.end(), receiverPackets.begin(),
                                 receiverPackets.end());

        std::vector<Vec4> combinedPlanes = source.cullingPlanes;
        combinedPlanes.insert(combinedPlanes.end(), source.receiverPlanes.begin(),
                              source.receiverPlanes.end());
        std::vector<PlanePacket4> combinedPackets;
        buildPlanePackets(combinedPlanes, combinedPackets);
        data.combinedPlanePacketOffset =
            static_cast<std::uint32_t>(m_combinedPackets.size());
        data.combinedPlanePacketCount =
            static_cast<std::uint32_t>(combinedPackets.size());
        m_combinedPackets.insert(m_combinedPackets.end(), combinedPackets.begin(),
                                 combinedPackets.end());

        m_splits.push_back(data);
    }
}

std::span<const PlanePacket4> CullingSplits::splitPackets(
    const std::size_t splitIndex) const {
    if (splitIndex >= m_splits.size()) {
        return {};
    }
    const CullingSplitData& data = m_splits[splitIndex];
    return std::span<const PlanePacket4>(
        m_splitPackets.data() + data.planePacketOffset, data.planePacketCount);
}

std::span<const PlanePacket4> CullingSplits::combinedPackets(
    const std::size_t splitIndex) const {
    if (splitIndex >= m_splits.size()) {
        return {};
    }
    const CullingSplitData& data = m_splits[splitIndex];
    return std::span<const PlanePacket4>(
        m_combinedPackets.data() + data.combinedPlanePacketOffset,
        data.combinedPlanePacketCount);
}

IntersectResult CullingSplits::intersectBatch(const std::size_t splitIndex,
                                              const Bounds& bounds) const {
    return intersect2(splitPackets(splitIndex), bounds);
}

IntersectResult CullingSplits::intersectInstance(const std::size_t splitIndex,
                                                 const Bounds& bounds) const {
    return intersect2NoPartial(combinedPackets(splitIndex), bounds);
}

IntersectResult CullingSplits::intersectReceiver(const std::size_t splitIndex,
                                                 const Bounds& bounds) const {
    if (splitIndex >= m_receiverCounts.size() || m_receiverCounts[splitIndex] == 0) {
        return IntersectResult::In;
    }
    return intersect2NoPartial(
        std::span<const PlanePacket4>(m_receiverPackets.data() +
                                          m_receiverOffsets[splitIndex],
                                      m_receiverCounts[splitIndex]),
        bounds);
}

} // namespace hbg::ecs_render
