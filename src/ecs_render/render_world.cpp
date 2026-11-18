#include "ecs_render/render_world.h"

namespace hbg::ecs_render {

void RenderWorld::reserve(std::size_t capacity) {
    m_entities.reserve(capacity);
    m_localToWorld.reserve(capacity);
    m_previousLocalToWorld.reserve(capacity);
    m_worldBounds.reserve(capacity);
    m_materialMeshInfo.reserve(capacity);
    m_filterSettings.reserve(capacity);
    m_lodRanges.reserve(capacity);
    m_lodMasks.reserve(capacity);
    m_flags.reserve(capacity);
    m_slotToBatch.reserve(capacity);
    m_slotInBatch.reserve(capacity);
    m_retiredBatchSlots.reserve(capacity);
    m_freeSlots.reserve(capacity);
    m_slots.reserve(capacity);
}

void RenderWorld::clear() noexcept {
    m_entities.clear();
    m_localToWorld.clear();
    m_previousLocalToWorld.clear();
    m_worldBounds.clear();
    m_materialMeshInfo.clear();
    m_filterSettings.clear();
    m_lodRanges.clear();
    m_lodMasks.clear();
    m_flags.clear();
    m_slotToBatch.clear();
    m_slotInBatch.clear();
    m_retiredBatchSlots.clear();
    m_freeSlots.clear();
    m_slots.clear();
    m_liveCount = 0;
}

void RenderWorld::pushSlot() {
    m_entities.push_back(entt::null);
    m_localToWorld.push_back(Mat4::identity());
    m_previousLocalToWorld.push_back(Mat4::identity());
    m_worldBounds.emplace_back();
    m_materialMeshInfo.emplace_back();
    m_filterSettings.emplace_back();
    m_lodRanges.emplace_back();
    m_lodMasks.push_back(0);
    m_flags.push_back(0);
    m_slotToBatch.push_back(kInvalidBatch);
    m_slotInBatch.push_back(kInvalidBatchSlot);
}

void RenderWorld::reserveSlot(std::uint32_t slot) {
    if (slot >= m_entities.size()) {
        const std::size_t newSize = static_cast<std::size_t>(slot) + 1;
        m_entities.resize(newSize, entt::null);
        m_localToWorld.resize(newSize, Mat4::identity());
        m_previousLocalToWorld.resize(newSize, Mat4::identity());
        m_worldBounds.resize(newSize);
        m_materialMeshInfo.resize(newSize);
        m_filterSettings.resize(newSize);
        m_lodRanges.resize(newSize);
        m_lodMasks.resize(newSize, 0);
        m_flags.resize(newSize, 0);
        m_slotToBatch.resize(newSize, kInvalidBatch);
        m_slotInBatch.resize(newSize, kInvalidBatchSlot);
    }
}

std::uint32_t RenderWorld::add(entt::entity entity) {
    if (const auto it = m_slots.find(entity); it != m_slots.end()) {
        return it->second;
    }

    std::uint32_t slot = kInvalidSlot;
    if (!m_freeSlots.empty()) {
        slot = m_freeSlots.back();
        m_freeSlots.pop_back();
    } else {
        slot = static_cast<std::uint32_t>(m_entities.size());
        pushSlot();
    }

    reserveSlot(slot);
    m_entities[slot] = entity;
    m_slotToBatch[slot] = kInvalidBatch;
    m_slotInBatch[slot] = kInvalidBatchSlot;
    m_slots.emplace(entity, slot);
    ++m_liveCount;
    return slot;
}

bool RenderWorld::remove(entt::entity entity) {
    const auto it = m_slots.find(entity);
    if (it == m_slots.end()) {
        return false;
    }

    const std::uint32_t slot = it->second;
    if (m_slotToBatch[slot] != kInvalidBatch && m_slotInBatch[slot] != kInvalidBatchSlot) {
        m_retiredBatchSlots.push_back(
            RetiredBatchSlot{m_slotToBatch[slot], m_slotInBatch[slot], slot});
    }
    m_entities[slot] = entt::null;
    m_slotToBatch[slot] = kInvalidBatch;
    m_slotInBatch[slot] = kInvalidBatchSlot;
    m_slots.erase(it);
    m_freeSlots.push_back(slot);
    --m_liveCount;
    return true;
}

std::uint32_t RenderWorld::find(entt::entity entity) const noexcept {
    const auto it = m_slots.find(entity);
    return it == m_slots.end() ? kInvalidSlot : it->second;
}

bool RenderWorld::setBatch(const std::uint32_t slot, const BatchId batch,
                           const std::uint32_t slotInBatch) {
    if (!validSlot(slot) || batch == kInvalidBatch || slotInBatch == kInvalidBatchSlot) {
        return false;
    }
    m_slotToBatch[slot] = batch;
    m_slotInBatch[slot] = slotInBatch;
    return true;
}

void RenderWorld::clearBatch(const std::uint32_t slot) {
    if (!validSlot(slot)) {
        return;
    }
    m_slotToBatch[slot] = kInvalidBatch;
    m_slotInBatch[slot] = kInvalidBatchSlot;
}

BatchId RenderWorld::batchId(const std::uint32_t slot) const noexcept {
    return slot < m_slotToBatch.size() ? m_slotToBatch[slot] : kInvalidBatch;
}

std::uint32_t RenderWorld::slotInBatch(const std::uint32_t slot) const noexcept {
    return slot < m_slotInBatch.size() ? m_slotInBatch[slot] : kInvalidBatchSlot;
}

} // namespace hbg::ecs_render
