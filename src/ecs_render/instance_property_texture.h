#pragma once

#include "core/math.h"
#include "gfx/texture.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace hbg::gfx {
class ResourceManager;
}

namespace hbg::ecs_render {

class InstancePropertyTexture {
public:
    static constexpr std::uint16_t kDefaultWidth = 2048;
    static constexpr std::uint16_t kMaxHeight = 16384;
    static constexpr std::uint32_t kMaxTexelsPerInstance = 1'048'592u;
    static_assert(kDefaultWidth == 2048, "shader texture width uses a fixed 2048 texel stride");

    static constexpr std::uint32_t maxCapacityFor(const std::uint32_t texelsPerInstance) noexcept {
        return texelsPerInstance == 0
                   ? 0u
                   : static_cast<std::uint32_t>(
                         (static_cast<std::uint64_t>(kDefaultWidth) * kMaxHeight) /
                         texelsPerInstance);
    }

    InstancePropertyTexture() = default;
    ~InstancePropertyTexture();

    InstancePropertyTexture(const InstancePropertyTexture&) = delete;
    InstancePropertyTexture& operator=(const InstancePropertyTexture&) = delete;
    InstancePropertyTexture(InstancePropertyTexture&& other) noexcept;
    InstancePropertyTexture& operator=(InstancePropertyTexture&& other) noexcept;

    bool initialize(gfx::ResourceManager* resources, std::uint32_t texelsPerInstance,
                    std::uint32_t capacity, std::string name = {});
    void release();

    bool setSlot(std::uint32_t slot, std::span<const Vec4> texels);
    bool setTexel(std::uint32_t slot, std::uint32_t texel, Vec4 value);
    bool flush();

    bool initialized() const noexcept { return m_initialized; }
    bool gpuBacked() const noexcept { return m_resources != nullptr; }
    bool dirty() const noexcept { return m_dirty; }
    std::uint32_t dirtyRowCount() const noexcept {
        return m_dirty ? m_dirtyLastRow - m_dirtyFirstRow + 1u : 0u;
    }
    std::uint32_t lastUploadFirstRow() const noexcept { return m_lastUploadFirstRow; }
    std::uint32_t lastUploadRowCount() const noexcept { return m_lastUploadRows; }
    std::uint32_t lastUploadBytes() const noexcept { return m_lastUploadBytes; }
    gfx::TextureHandle handle() const noexcept { return m_texture; }
    std::uint16_t width() const noexcept { return m_width; }
    std::uint16_t height() const noexcept { return m_height; }
    std::uint32_t texelsPerInstance() const noexcept { return m_texelsPerInstance; }
    std::uint32_t capacity() const noexcept { return m_capacity; }
    std::span<const Vec4> data() const noexcept { return m_data; }

private:
    gfx::ResourceManager* m_resources = nullptr;
    gfx::TextureHandle m_texture;
    std::vector<Vec4> m_data;
    std::string m_name;
    std::uint32_t m_capacity = 0;
    std::uint16_t m_width = 0;
    std::uint16_t m_height = 0;
    std::uint32_t m_texelsPerInstance = 0;
    std::uint32_t m_dirtyFirstRow = 0;
    std::uint32_t m_dirtyLastRow = 0;
    std::uint32_t m_lastUploadFirstRow = 0;
    std::uint32_t m_lastUploadRows = 0;
    std::uint32_t m_lastUploadBytes = 0;
    bool m_dirty = false;
    bool m_initialized = false;

    void markRowsDirty(std::uint32_t firstRow, std::uint32_t lastRow);
};

} // namespace hbg::ecs_render
