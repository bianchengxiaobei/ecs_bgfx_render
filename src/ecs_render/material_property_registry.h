#pragma once

#include "ecs_render/graphics_archetype.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <entt/entt.hpp>

namespace hbg::ecs_render {

struct MaterialPropertyType {
    std::uint32_t typeId = 0;
    std::uint32_t nameId = 0;
    std::uint16_t cpuSize = 0;
    std::uint16_t gpuSize = 0;
    bool overrideable = true;

    bool operator==(const MaterialPropertyType&) const = default;
};

template <typename T>
constexpr std::uint32_t materialPropertyTypeId() noexcept {
    return static_cast<std::uint32_t>(entt::type_hash<T>::value());
}

std::uint32_t materialPropertyNameId(std::string_view name) noexcept;

inline constexpr std::uint32_t kInstanceBaseColorPropertyMask = 1u << 0;
inline constexpr std::uint32_t kInstanceEmissiveColorPropertyMask = 1u << 1;
inline constexpr std::uint32_t kInstanceAlphaCutoffPropertyMask = 1u << 2;
inline constexpr std::uint32_t kInstanceMetallicPropertyMask = 1u << 3;
inline constexpr std::uint32_t kInstanceSmoothnessPropertyMask = 1u << 4;
inline constexpr std::uint32_t kInstanceLightmapPropertyMask = 1u << 5;
inline constexpr std::uint32_t kInstanceSHPropertyMask = 1u << 6;
inline constexpr std::uint32_t kInstanceLODFadePropertyMask = 1u << 7;
inline constexpr std::uint32_t kInstancePropertyMaskAll =
    kInstanceBaseColorPropertyMask | kInstanceEmissiveColorPropertyMask |
    kInstanceAlphaCutoffPropertyMask | kInstanceMetallicPropertyMask |
    kInstanceSmoothnessPropertyMask;

std::uint32_t instancePropertyMask(const GraphicsArchetype& archetype) noexcept;

class MaterialPropertyRegistry {
  public:
    MaterialPropertyRegistry();

    void clear() noexcept;

    bool registerProperty(std::string_view name, std::uint32_t typeId, std::uint16_t cpuSize,
                          std::uint16_t gpuSize, bool overrideable = true);

    template <typename T>
    bool registerProperty(const std::string_view name, const int gpuSizeOverride = -1,
                          const bool overrideable = true) {
        constexpr std::uint32_t cpuSize = static_cast<std::uint32_t>(sizeof(T));
        static_assert(cpuSize > 0 && cpuSize <= UINT16_MAX);
        const std::uint32_t gpuSize =
            gpuSizeOverride >= 0 ? static_cast<std::uint32_t>(gpuSizeOverride) : cpuSize;
        if (gpuSize == 0 || gpuSize > UINT16_MAX) {
            return false;
        }
        return registerProperty(name, materialPropertyTypeId<T>(),
                                static_cast<std::uint16_t>(cpuSize),
                                static_cast<std::uint16_t>(gpuSize), overrideable,
                                &componentPresent<T>, &componentCopy<T>,
                                &componentWrite<T>, &componentRemove<T>);
    }

    const MaterialPropertyType* findByType(std::uint32_t typeId) const;
    const MaterialPropertyType* findByName(std::uint32_t nameId) const;
    const MaterialPropertyType* findByName(std::string_view name) const;
    std::string_view name(const MaterialPropertyType& property) const;
    bool writable(const MaterialPropertyType& property) const;
    std::span<const MaterialPropertyType> properties() const noexcept { return m_properties; }
    bool hasComponent(const MaterialPropertyType& property, const entt::registry& registry,
                      entt::entity entity) const;
    bool copyProperty(const MaterialPropertyType& property, const entt::registry& registry,
                      entt::entity entity, void* destination, std::size_t destinationSize) const;
    bool writeProperty(const MaterialPropertyType& property, entt::registry& registry,
                       entt::entity entity, const void* source,
                       std::size_t sourceSize) const;
    bool removeProperty(const MaterialPropertyType& property, entt::registry& registry,
                        entt::entity entity) const;

    static InstanceProperty toInstanceProperty(const MaterialPropertyType& property) noexcept;

  private:
    using ComponentPredicate = bool (*)(const entt::registry&, entt::entity);
    using ComponentCopier = bool (*)(const entt::registry&, entt::entity, void*, std::size_t);
    using ComponentWriter = void (*)(entt::registry&, entt::entity, const void*);
    using ComponentRemover = void (*)(entt::registry&, entt::entity);

    template <typename T>
    static bool componentPresent(const entt::registry& registry, const entt::entity entity) {
        return registry.all_of<T>(entity);
    }

    template <typename T>
    static bool componentCopy(const entt::registry& registry, const entt::entity entity,
                              void* destination, const std::size_t destinationSize) {
        const T* component = registry.try_get<T>(entity);
        if (component == nullptr || destination == nullptr) {
            return false;
        }
        std::memcpy(destination, component, std::min(destinationSize, sizeof(T)));
        return true;
    }

    template <typename T>
    static void componentWrite(entt::registry& registry, const entt::entity entity,
                               const void* source) {
        T value{};
        std::memcpy(&value, source, sizeof(T));
        registry.emplace_or_replace<T>(entity, value);
    }

    template <typename T>
    static void componentRemove(entt::registry& registry, const entt::entity entity) {
        registry.remove<T>(entity);
    }

    bool registerProperty(std::string_view name, std::uint32_t typeId, std::uint16_t cpuSize,
                          std::uint16_t gpuSize, bool overrideable,
                          ComponentPredicate predicate, ComponentCopier copier,
                          ComponentWriter writer, ComponentRemover remover);
    void registerBuiltins();

    std::vector<MaterialPropertyType> m_properties;
    std::vector<std::string> m_names;
    std::vector<ComponentPredicate> m_predicates;
    std::vector<ComponentCopier> m_copiers;
    std::vector<ComponentWriter> m_writers;
    std::vector<ComponentRemover> m_removers;
    std::unordered_map<std::uint32_t, std::size_t> m_byType;
    std::unordered_map<std::uint32_t, std::size_t> m_byName;
};

GraphicsArchetype buildGraphicsArchetype(const entt::registry& registry, entt::entity entity,
                                         const MaterialPropertyRegistry& properties,
                                         std::uint32_t fixedBytesPerInstance = 0);

} // namespace hbg::ecs_render
