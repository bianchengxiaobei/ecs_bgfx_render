#pragma once

#include "ecs_render/render_world.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <entt/entt.hpp>

namespace hbg::ecs_render {

enum class DirtyFlags : std::uint8_t {
    None = 0,
    Transform = 1u << 0,
    Bounds = 1u << 1,
    Property = 1u << 2,
    Structural = 1u << 3,
    All = Transform | Bounds | Property | Structural,
};

constexpr DirtyFlags operator|(const DirtyFlags lhs, const DirtyFlags rhs) noexcept {
    return static_cast<DirtyFlags>(static_cast<std::uint8_t>(lhs) |
                                   static_cast<std::uint8_t>(rhs));
}

constexpr DirtyFlags operator&(const DirtyFlags lhs, const DirtyFlags rhs) noexcept {
    return static_cast<DirtyFlags>(static_cast<std::uint8_t>(lhs) &
                                   static_cast<std::uint8_t>(rhs));
}

constexpr DirtyFlags& operator|=(DirtyFlags& lhs, const DirtyFlags rhs) noexcept {
    lhs = lhs | rhs;
    return lhs;
}

constexpr bool hasFlag(const DirtyFlags value, const DirtyFlags flag) noexcept {
    return (value & flag) != DirtyFlags::None;
}

struct DirtyRange {
    std::uint32_t firstSlot = 0;
    std::uint32_t count = 0;

    bool operator==(const DirtyRange&) const = default;
};

struct DirtyTrackerStats {
    std::uint64_t dirtySlots = 0;
    std::uint64_t addedEntities = 0;
    std::uint64_t removedEntities = 0;
    std::uint64_t transformRanges = 0;
    std::uint64_t boundsRanges = 0;
    std::uint64_t propertyRanges = 0;
    std::uint64_t structuralRanges = 0;
    std::uint64_t frame = 0;
};

class DirtyTracker {
public:
    static constexpr std::uint32_t kInvalidSlot = UINT32_MAX;

    void reserve(std::size_t slots);
    void clear() noexcept;
    void endFrame() noexcept;

    bool empty() const noexcept;
    bool any(DirtyFlags flags = DirtyFlags::All) const noexcept;

    void mark(std::uint32_t slot, DirtyFlags flags);
    void markEntity(entt::entity entity, const RenderWorld& renderWorld, DirtyFlags flags);
    void markAdded(entt::entity entity);
    void markRemoved(entt::entity entity);
    void clearSlot(std::uint32_t slot);

    void clearAdded() noexcept {
        m_added.clear();
        m_addedSet.clear();
    }

    void clearRemoved() noexcept {
        m_removed.clear();
        m_removedSet.clear();
    }

    void consume(DirtyFlags flags);
    void compact();

    DirtyFlags flags(std::uint32_t slot) const noexcept;
    std::span<const std::uint32_t> dirtySlots() const noexcept { return m_dirtySlots; }
    std::span<const DirtyRange> ranges(DirtyFlags flag) const;
    std::span<const entt::entity> added() const noexcept { return m_added; }
    std::span<const entt::entity> removed() const noexcept { return m_removed; }

    DirtyTrackerStats stats() const;

private:
    void ensureSlot(std::uint32_t slot);
    void invalidateRanges() noexcept { m_rangesValid = false; }
    void buildRanges() const;
    void buildRangesFor(std::span<const std::uint32_t> sorted, DirtyFlags flag,
                        std::vector<DirtyRange>& result) const;

    std::vector<std::uint8_t> m_slotFlags;
    std::vector<std::uint32_t> m_dirtySlots;
    entt::dense_set<std::uint32_t> m_dirtySet;
    std::vector<entt::entity> m_added;
    std::vector<entt::entity> m_removed;
    entt::dense_set<entt::entity> m_addedSet;
    entt::dense_set<entt::entity> m_removedSet;
    mutable std::vector<DirtyRange> m_transformRanges;
    mutable std::vector<DirtyRange> m_boundsRanges;
    mutable std::vector<DirtyRange> m_propertyRanges;
    mutable std::vector<DirtyRange> m_structuralRanges;
    mutable bool m_rangesValid = false;
    std::uint64_t m_frame = 0;
};

class DirtyObserver {
public:
    DirtyObserver(entt::registry& registry, const RenderWorld& renderWorld,
                  DirtyTracker& tracker);
    ~DirtyObserver() = default;

    DirtyObserver(const DirtyObserver&) = delete;
    DirtyObserver& operator=(const DirtyObserver&) = delete;
    DirtyObserver(DirtyObserver&&) = delete;
    DirtyObserver& operator=(DirtyObserver&&) = delete;

private:
    void onRenderableConstructed(entt::registry& registry, entt::entity entity);
    void onRenderableDestroyed(entt::registry& registry, entt::entity entity);
    void onTransformUpdated(entt::registry& registry, entt::entity entity);
    void onBoundsUpdated(entt::registry& registry, entt::entity entity);
    void onPropertyUpdated(entt::registry& registry, entt::entity entity);
    void onFilterUpdated(entt::registry& registry, entt::entity entity);
    void markEntity(entt::entity entity, DirtyFlags flags);

    template <typename T>
    void connectMaterialProperty();

    entt::registry* m_registry = nullptr;
    const RenderWorld* m_renderWorld = nullptr;
    DirtyTracker* m_tracker = nullptr;
    std::vector<entt::scoped_connection> m_connections;
};

} // namespace hbg::ecs_render
