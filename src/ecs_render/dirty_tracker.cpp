#include "ecs_render/dirty_tracker.h"

#include "ecs/components.h"

#include <algorithm>

namespace hbg::ecs_render {

void DirtyTracker::reserve(const std::size_t slots) {
    m_slotFlags.reserve(slots);
    m_dirtySlots.reserve(slots);
    m_dirtySet.reserve(slots);
    m_added.reserve(slots);
    m_removed.reserve(slots);
}

void DirtyTracker::clear() noexcept {
    m_slotFlags.clear();
    m_dirtySlots.clear();
    m_dirtySet.clear();
    m_added.clear();
    m_removed.clear();
    m_addedSet.clear();
    m_removedSet.clear();
    m_transformRanges.clear();
    m_boundsRanges.clear();
    m_propertyRanges.clear();
    m_structuralRanges.clear();
    m_rangesValid = false;
    m_frame = 0;
}

void DirtyTracker::endFrame() noexcept {
    ++m_frame;
}

bool DirtyTracker::empty() const noexcept {
    return !any(DirtyFlags::All);
}

bool DirtyTracker::any(const DirtyFlags flags) const noexcept {
    if (flags == DirtyFlags::None) {
        return false;
    }

    if (hasFlag(flags, DirtyFlags::Structural) && (!m_added.empty() || !m_removed.empty())) {
        return true;
    }

    for (const std::uint32_t slot : m_dirtySlots) {
        if (hasFlag(static_cast<DirtyFlags>(m_slotFlags[slot]), flags)) {
            return true;
        }
    }
    return false;
}

void DirtyTracker::mark(const std::uint32_t slot, const DirtyFlags flags) {
    if (slot == kInvalidSlot || flags == DirtyFlags::None) {
        return;
    }

    ensureSlot(slot);
    const DirtyFlags previous = static_cast<DirtyFlags>(m_slotFlags[slot]);
    const DirtyFlags next = previous | flags;
    if (previous == DirtyFlags::None && next != DirtyFlags::None &&
        m_dirtySet.emplace(slot).second) {
        m_dirtySlots.push_back(slot);
    }
    m_slotFlags[slot] = static_cast<std::uint8_t>(next);
    invalidateRanges();
}

void DirtyTracker::markEntity(const entt::entity entity, const RenderWorld& renderWorld,
                              const DirtyFlags flags) {
    if (entity == entt::null) {
        return;
    }

    const std::uint32_t slot = renderWorld.find(entity);
    if (slot == kInvalidSlot) {
        markAdded(entity);
        return;
    }
    mark(slot, flags);
}

void DirtyTracker::markAdded(const entt::entity entity) {
    if (entity != entt::null && m_addedSet.emplace(entity).second) {
        m_added.push_back(entity);
    }
}

void DirtyTracker::markRemoved(const entt::entity entity) {
    if (entity != entt::null && m_removedSet.emplace(entity).second) {
        m_removed.push_back(entity);
    }
}

void DirtyTracker::clearSlot(const std::uint32_t slot) {
    if (slot == kInvalidSlot || slot >= m_slotFlags.size() || m_slotFlags[slot] == 0) {
        return;
    }

    m_slotFlags[slot] = 0;
    invalidateRanges();
}

void DirtyTracker::consume(const DirtyFlags flags) {
    if (flags == DirtyFlags::None) {
        return;
    }

    const std::uint8_t mask = static_cast<std::uint8_t>(flags);
    for (const std::uint32_t slot : m_dirtySlots) {
        m_slotFlags[slot] &= static_cast<std::uint8_t>(~mask);
    }

    if (hasFlag(flags, DirtyFlags::Structural)) {
        clearAdded();
        clearRemoved();
    }

    compact();
    invalidateRanges();
}

void DirtyTracker::compact() {
    std::vector<std::uint32_t> clean;
    clean.reserve(m_dirtySlots.size());
    for (const std::uint32_t slot : m_dirtySlots) {
        if (m_slotFlags[slot] != 0) {
            clean.push_back(slot);
        } else {
            m_dirtySet.erase(slot);
        }
    }
    m_dirtySlots.swap(clean);
    invalidateRanges();
}

DirtyFlags DirtyTracker::flags(const std::uint32_t slot) const noexcept {
    if (slot == kInvalidSlot || slot >= m_slotFlags.size()) {
        return DirtyFlags::None;
    }
    return static_cast<DirtyFlags>(m_slotFlags[slot]);
}

std::span<const DirtyRange> DirtyTracker::ranges(const DirtyFlags flag) const {
    if (!m_rangesValid) {
        buildRanges();
    }

    switch (flag) {
    case DirtyFlags::Transform:
        return m_transformRanges;
    case DirtyFlags::Bounds:
        return m_boundsRanges;
    case DirtyFlags::Property:
        return m_propertyRanges;
    case DirtyFlags::Structural:
        return m_structuralRanges;
    default:
        return {};
    }
}

DirtyTrackerStats DirtyTracker::stats() const {
    if (!m_rangesValid) {
        buildRanges();
    }

    DirtyTrackerStats result;
    result.dirtySlots = static_cast<std::uint64_t>(std::count_if(
        m_dirtySlots.begin(), m_dirtySlots.end(),
        [this](const std::uint32_t slot) { return m_slotFlags[slot] != 0; }));
    result.addedEntities = m_added.size();
    result.removedEntities = m_removed.size();
    result.transformRanges = m_transformRanges.size();
    result.boundsRanges = m_boundsRanges.size();
    result.propertyRanges = m_propertyRanges.size();
    result.structuralRanges = m_structuralRanges.size();
    result.frame = m_frame;
    return result;
}

void DirtyTracker::ensureSlot(const std::uint32_t slot) {
    if (slot >= m_slotFlags.size()) {
        m_slotFlags.resize(static_cast<std::size_t>(slot) + 1, 0);
    }
}

void DirtyTracker::buildRanges() const {
    m_transformRanges.clear();
    m_boundsRanges.clear();
    m_propertyRanges.clear();
    m_structuralRanges.clear();

    std::vector<std::uint32_t> sorted = m_dirtySlots;
    std::sort(sorted.begin(), sorted.end());

    buildRangesFor(sorted, DirtyFlags::Transform, m_transformRanges);
    buildRangesFor(sorted, DirtyFlags::Bounds, m_boundsRanges);
    buildRangesFor(sorted, DirtyFlags::Property, m_propertyRanges);
    buildRangesFor(sorted, DirtyFlags::Structural, m_structuralRanges);
    m_rangesValid = true;
}

void DirtyTracker::buildRangesFor(const std::span<const std::uint32_t> sorted,
                                  const DirtyFlags flag,
                                  std::vector<DirtyRange>& result) const {
    for (const std::uint32_t slot : sorted) {
        if (!hasFlag(static_cast<DirtyFlags>(m_slotFlags[slot]), flag)) {
            continue;
        }

        if (!result.empty() &&
            static_cast<std::uint64_t>(result.back().firstSlot) + result.back().count == slot) {
            ++result.back().count;
        } else {
            result.push_back(DirtyRange{slot, 1});
        }
    }
}

template <typename T>
void DirtyObserver::connectMaterialProperty() {
    m_connections.push_back(m_registry->on_update<T>()
                                .connect<&DirtyObserver::onPropertyUpdated>(*this));
    m_connections.push_back(m_registry->on_construct<T>()
                                .connect<&DirtyObserver::onFilterUpdated>(*this));
    m_connections.push_back(m_registry->on_destroy<T>()
                                .connect<&DirtyObserver::onFilterUpdated>(*this));
}

DirtyObserver::DirtyObserver(entt::registry& registry, const RenderWorld& renderWorld,
                             DirtyTracker& tracker)
    : m_registry(&registry), m_renderWorld(&renderWorld), m_tracker(&tracker) {
    m_connections.push_back(registry.on_construct<ecs::MaterialMeshInfo>()
                                .connect<&DirtyObserver::onRenderableConstructed>(*this));
    m_connections.push_back(registry.on_construct<ecs::LocalToWorld>()
                                .connect<&DirtyObserver::onRenderableConstructed>(*this));
    m_connections.push_back(registry.on_destroy<ecs::MaterialMeshInfo>()
                                .connect<&DirtyObserver::onRenderableDestroyed>(*this));
    m_connections.push_back(registry.on_destroy<ecs::LocalToWorld>()
                                .connect<&DirtyObserver::onRenderableDestroyed>(*this));

    m_connections.push_back(registry.on_update<ecs::LocalToWorld>()
                                .connect<&DirtyObserver::onTransformUpdated>(*this));
    m_connections.push_back(registry.on_update<ecs::WorldRenderBounds>()
                                .connect<&DirtyObserver::onBoundsUpdated>(*this));
    m_connections.push_back(registry.on_update<ecs::RenderBounds>()
                                .connect<&DirtyObserver::onBoundsUpdated>(*this));
    m_connections.push_back(registry.on_update<ecs::MaterialMeshInfo>()
                                .connect<&DirtyObserver::onFilterUpdated>(*this));
    m_connections.push_back(registry.on_update<ecs::RenderFilterSettings>()
                                .connect<&DirtyObserver::onFilterUpdated>(*this));
    m_connections.push_back(registry.on_construct<ecs::DisableRendering>()
                                .connect<&DirtyObserver::onFilterUpdated>(*this));
    m_connections.push_back(registry.on_destroy<ecs::DisableRendering>()
                                .connect<&DirtyObserver::onFilterUpdated>(*this));
    m_connections.push_back(registry.on_update<ecs::LODRange>()
                                .connect<&DirtyObserver::onPropertyUpdated>(*this));
    m_connections.push_back(registry.on_update<ecs::MeshLODComponent>()
                                .connect<&DirtyObserver::onPropertyUpdated>(*this));
    m_connections.push_back(registry.on_destroy<ecs::MeshLODComponent>()
                                .connect<&DirtyObserver::onPropertyUpdated>(*this));

    m_connections.push_back(registry.on_construct<ecs::RenderFilterSettings>()
                                .connect<&DirtyObserver::onFilterUpdated>(*this));
    m_connections.push_back(registry.on_construct<ecs::LODRange>()
                                .connect<&DirtyObserver::onPropertyUpdated>(*this));
    m_connections.push_back(registry.on_construct<ecs::MeshLODComponent>()
                                .connect<&DirtyObserver::onPropertyUpdated>(*this));
    m_connections.push_back(registry.on_construct<ecs::WorldRenderBounds>()
                                .connect<&DirtyObserver::onBoundsUpdated>(*this));
    m_connections.push_back(registry.on_construct<ecs::RenderBounds>()
                                .connect<&DirtyObserver::onBoundsUpdated>(*this));
    m_connections.push_back(registry.on_update<ecs::BlendShapeWeights>()
                                .connect<&DirtyObserver::onPropertyUpdated>(*this));
    m_connections.push_back(registry.on_construct<ecs::BlendShapeWeights>()
                                .connect<&DirtyObserver::onPropertyUpdated>(*this));
    m_connections.push_back(registry.on_destroy<ecs::BlendShapeWeights>()
                                .connect<&DirtyObserver::onPropertyUpdated>(*this));

    connectMaterialProperty<ecs::HDRPMaterialPropertyBaseColor>();
    connectMaterialProperty<ecs::HDRPMaterialPropertyEmissiveColor>();
    connectMaterialProperty<ecs::HDRPMaterialPropertyAlphaCutoff>();
    connectMaterialProperty<ecs::HDRPMaterialPropertyMetallic>();
    connectMaterialProperty<ecs::HDRPMaterialPropertySmoothness>();
    connectMaterialProperty<ecs::BuiltinMaterialPropertyUnity_LightmapST>();
    connectMaterialProperty<ecs::BuiltinMaterialPropertyUnity_LightmapIndex>();
    connectMaterialProperty<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>();
    connectMaterialProperty<ecs::BuiltinMaterialPropertyUnity_LODFade>();
}

void DirtyObserver::onRenderableConstructed(entt::registry& registry, const entt::entity entity) {
    if (registry.all_of<ecs::LocalToWorld, ecs::MaterialMeshInfo>(entity)) {
        markEntity(entity, DirtyFlags::All);
    }
}

void DirtyObserver::onRenderableDestroyed(entt::registry&, const entt::entity entity) {
    m_tracker->markRemoved(entity);
}

void DirtyObserver::onTransformUpdated(entt::registry&, const entt::entity entity) {
    markEntity(entity, DirtyFlags::Transform | DirtyFlags::Bounds | DirtyFlags::Property);
}

void DirtyObserver::onBoundsUpdated(entt::registry&, const entt::entity entity) {
    markEntity(entity, DirtyFlags::Bounds);
}

void DirtyObserver::onPropertyUpdated(entt::registry&, const entt::entity entity) {
    markEntity(entity, DirtyFlags::Property);
}

void DirtyObserver::onFilterUpdated(entt::registry&, const entt::entity entity) {
    markEntity(entity, DirtyFlags::Property | DirtyFlags::Structural);
}

void DirtyObserver::markEntity(const entt::entity entity, const DirtyFlags flags) {
    const std::uint32_t slot = m_renderWorld->find(entity);
    if (slot != RenderWorld::kInvalidSlot) {
        m_tracker->mark(slot, flags);
    } else if (m_registry->all_of<ecs::LocalToWorld, ecs::MaterialMeshInfo>(entity)) {
        m_tracker->markAdded(entity);
    }
}

} // namespace hbg::ecs_render
