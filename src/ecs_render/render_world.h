#pragma once

#include "core/bounds.h"
#include "core/math.h"
#include "ecs/components.h"
#include "ecs_render/batch_key.h"

#include <cstdint>
#include <span>
#include <vector>

#include <entt/entt.hpp>

namespace hbg::ecs_render {

enum class RenderEntityFlag : std::uint32_t {
    None = 0,
    Static = 1u << 0,
    Motion = 1u << 1,
    DepthSorted = 1u << 2,
    Disabled = 1u << 3,
    Frozen = 1u << 4,
};

struct RetiredBatchSlot {
    BatchId batch = kInvalidBatch;
    std::uint32_t slot = kInvalidBatchSlot;
    std::uint32_t renderSlot = 0;
};

class RenderWorld {
public:
    static constexpr std::uint32_t kInvalidSlot = UINT32_MAX;

    void reserve(std::size_t capacity);
    void clear() noexcept;

    std::uint32_t add(entt::entity entity);
    bool remove(entt::entity entity);
    std::uint32_t find(entt::entity entity) const noexcept;

    bool setBatch(std::uint32_t slot, BatchId batch, std::uint32_t slotInBatch);
    void clearBatch(std::uint32_t slot);
    BatchId batchId(std::uint32_t slot) const noexcept;
    std::uint32_t slotInBatch(std::uint32_t slot) const noexcept;

    bool validSlot(std::uint32_t slot) const noexcept {
        return slot < m_entities.size() && m_entities[slot] != entt::null;
    }

    entt::entity entity(std::uint32_t slot) const { return m_entities[slot]; }

    std::size_t slotCount() const noexcept { return m_entities.size(); }
    std::size_t liveCount() const noexcept { return m_liveCount; }
    bool empty() const noexcept { return m_liveCount == 0; }

    std::span<const entt::entity> entities() const noexcept { return m_entities; }
    std::span<Mat4> localToWorld() noexcept { return m_localToWorld; }
    std::span<const Mat4> localToWorld() const noexcept { return m_localToWorld; }
    std::span<Mat4> previousLocalToWorld() noexcept { return m_previousLocalToWorld; }
    std::span<const Mat4> previousLocalToWorld() const noexcept { return m_previousLocalToWorld; }
    std::span<Bounds> worldBounds() noexcept { return m_worldBounds; }
    std::span<const Bounds> worldBounds() const noexcept { return m_worldBounds; }
    std::span<ecs::MaterialMeshInfo> materialMeshInfo() noexcept { return m_materialMeshInfo; }
    std::span<const ecs::MaterialMeshInfo> materialMeshInfo() const noexcept { return m_materialMeshInfo; }
    std::span<ecs::RenderFilterSettings> filterSettings() noexcept { return m_filterSettings; }
    std::span<const ecs::RenderFilterSettings> filterSettings() const noexcept { return m_filterSettings; }
    std::span<ecs::LODRange> lodRanges() noexcept { return m_lodRanges; }
    std::span<const ecs::LODRange> lodRanges() const noexcept { return m_lodRanges; }
    std::span<Vec3> lodWorldReferencePoints() noexcept { return m_lodWorldReferencePoints; }
    std::span<const Vec3> lodWorldReferencePoints() const noexcept {
        return m_lodWorldReferencePoints;
    }
    std::span<ecs::LODRange> rootLodRanges() noexcept { return m_rootLodRanges; }
    std::span<const ecs::LODRange> rootLodRanges() const noexcept { return m_rootLodRanges; }
    std::span<Vec3> rootLodWorldReferencePoints() noexcept {
        return m_rootLodWorldReferencePoints;
    }
    std::span<const Vec3> rootLodWorldReferencePoints() const noexcept {
        return m_rootLodWorldReferencePoints;
    }
    std::span<std::uint16_t> lodMasks() noexcept { return m_lodMasks; }
    std::span<const std::uint16_t> lodMasks() const noexcept { return m_lodMasks; }
    std::span<std::uint32_t> flags() noexcept { return m_flags; }
    std::span<const std::uint32_t> flags() const noexcept { return m_flags; }
    std::span<std::uint32_t> skinHandles() noexcept { return m_skinHandles; }
    std::span<const std::uint32_t> skinHandles() const noexcept { return m_skinHandles; }
    std::span<ecs::BlendShapeWeights> blendShapeWeights() noexcept { return m_blendShapeWeights; }
    std::span<const ecs::BlendShapeWeights> blendShapeWeights() const noexcept {
        return m_blendShapeWeights;
    }
    std::span<std::uint32_t> lightmapSets() noexcept { return m_lightmapSets; }
    std::span<const std::uint32_t> lightmapSets() const noexcept { return m_lightmapSets; }
    std::span<BatchId> slotToBatch() noexcept { return m_slotToBatch; }
    std::span<const BatchId> slotToBatch() const noexcept { return m_slotToBatch; }
    std::span<std::uint32_t> slotInBatch() noexcept { return m_slotInBatch; }
    std::span<const std::uint32_t> slotInBatch() const noexcept { return m_slotInBatch; }
    std::span<const std::uint32_t> slotsForBatch(BatchId batch) const noexcept {
        return batch < m_slotsByBatch.size() ? std::span<const std::uint32_t>(m_slotsByBatch[batch])
                                             : std::span<const std::uint32_t>{};
    }
    std::span<const RetiredBatchSlot> retiredBatchSlots() const noexcept {
        return m_retiredBatchSlots;
    }
    void clearRetiredBatchSlots() noexcept { m_retiredBatchSlots.clear(); }

private:
    void pushSlot();
    void reserveSlot(std::uint32_t slot);
    void detachBatchSlot(std::uint32_t slot);

    std::vector<entt::entity> m_entities;
    std::vector<Mat4> m_localToWorld;
    std::vector<Mat4> m_previousLocalToWorld;
    std::vector<Bounds> m_worldBounds;
    std::vector<ecs::MaterialMeshInfo> m_materialMeshInfo;
    std::vector<ecs::RenderFilterSettings> m_filterSettings;
    std::vector<ecs::LODRange> m_lodRanges;
    std::vector<Vec3> m_lodWorldReferencePoints;
    std::vector<ecs::LODRange> m_rootLodRanges;
    std::vector<Vec3> m_rootLodWorldReferencePoints;
    std::vector<std::uint16_t> m_lodMasks;
    std::vector<std::uint32_t> m_flags;
    std::vector<std::uint32_t> m_skinHandles;
    std::vector<ecs::BlendShapeWeights> m_blendShapeWeights;
    std::vector<std::uint32_t> m_lightmapSets;
    std::vector<BatchId> m_slotToBatch;
    std::vector<std::uint32_t> m_slotInBatch;
    std::vector<std::uint32_t> m_slotListIndex;
    std::vector<std::vector<std::uint32_t>> m_slotsByBatch;
    std::vector<RetiredBatchSlot> m_retiredBatchSlots;
    std::vector<std::uint32_t> m_freeSlots;
    entt::dense_map<entt::entity, std::uint32_t> m_slots;
    std::size_t m_liveCount = 0;
};

} // namespace hbg::ecs_render
