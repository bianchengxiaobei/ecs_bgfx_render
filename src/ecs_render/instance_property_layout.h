#pragma once

#include "ecs_render/graphics_archetype.h"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace hbg::ecs_render {

struct AttributeProperty {
    std::uint32_t nameId = 0;
    std::uint32_t typeId = 0;
    std::uint16_t gpuSize = 0;
    std::uint16_t byteOffset = 0;

    bool operator==(const AttributeProperty&) const = default;
};

class InstancePropertyLayout {
  public:
    static constexpr std::uint16_t kMaxAttributeBytes = 128;
    static constexpr std::uint16_t kMaxTextureBytes = 4096;
    static constexpr std::uint16_t kMaxTextureVec4 = 256;
    static constexpr std::uint16_t kAttributeOffset = 64;
    static constexpr std::uint16_t kAttributeBlockBytes = 16;

    InstancePropertyLayout() = default;
    explicit InstancePropertyLayout(std::span<const InstanceProperty> properties);

    static InstancePropertyLayout fromArchetype(const GraphicsArchetype& archetype);

    bool valid() const noexcept { return m_valid; }
    std::span<const AttributeProperty> properties() const noexcept { return m_properties; }
    std::uint16_t byteSize() const noexcept { return m_byteSize; }
    std::uint16_t vec4Count() const noexcept { return m_vec4Count; }
    std::uint32_t layoutId() const noexcept { return m_layoutId; }
    bool fitsAttributeBudget() const noexcept {
        return m_valid && m_byteSize <= kMaxAttributeBytes;
    }

    const AttributeProperty* findByName(std::uint32_t nameId) const noexcept;
    const AttributeProperty* findByType(std::uint32_t typeId) const noexcept;
    std::uint32_t customPropertyCount() const noexcept;
    std::uint32_t customTexelCount() const noexcept;
    std::optional<std::uint16_t> textureTexelIndex(std::uint32_t nameId) const noexcept;

  private:
    void computeLayoutId() noexcept;

    std::vector<AttributeProperty> m_properties;
    std::uint16_t m_byteSize = 0;
    std::uint16_t m_vec4Count = 0;
    std::uint32_t m_layoutId = 0;
    bool m_valid = true;
};

} // namespace hbg::ecs_render
