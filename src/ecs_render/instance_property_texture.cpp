#include "ecs_render/instance_property_texture.h"

#include "gfx/resource_manager.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <utility>

namespace hbg::ecs_render {

InstancePropertyTexture::~InstancePropertyTexture() {
    release();
}

InstancePropertyTexture::InstancePropertyTexture(InstancePropertyTexture&& other) noexcept
    : m_resources(other.m_resources),
      m_texture(other.m_texture),
      m_data(std::move(other.m_data)),
      m_name(std::move(other.m_name)),
      m_capacity(other.m_capacity),
      m_width(other.m_width),
      m_height(other.m_height),
      m_texelsPerInstance(other.m_texelsPerInstance),
      m_dirtyFirstRow(other.m_dirtyFirstRow),
      m_dirtyLastRow(other.m_dirtyLastRow),
      m_lastUploadFirstRow(other.m_lastUploadFirstRow),
      m_lastUploadRows(other.m_lastUploadRows),
      m_lastUploadBytes(other.m_lastUploadBytes),
      m_dirty(other.m_dirty),
      m_initialized(other.m_initialized) {
    other.m_resources = nullptr;
    other.m_texture = {};
    other.m_capacity = 0;
    other.m_width = 0;
    other.m_height = 0;
    other.m_texelsPerInstance = 0;
    other.m_dirtyFirstRow = 0;
    other.m_dirtyLastRow = 0;
    other.m_lastUploadFirstRow = 0;
    other.m_lastUploadRows = 0;
    other.m_lastUploadBytes = 0;
    other.m_dirty = false;
    other.m_initialized = false;
}

InstancePropertyTexture& InstancePropertyTexture::operator=(
    InstancePropertyTexture&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    release();
    m_resources = other.m_resources;
    m_texture = other.m_texture;
    m_data = std::move(other.m_data);
    m_name = std::move(other.m_name);
    m_capacity = other.m_capacity;
    m_width = other.m_width;
    m_height = other.m_height;
    m_texelsPerInstance = other.m_texelsPerInstance;
    m_dirtyFirstRow = other.m_dirtyFirstRow;
    m_dirtyLastRow = other.m_dirtyLastRow;
    m_lastUploadFirstRow = other.m_lastUploadFirstRow;
    m_lastUploadRows = other.m_lastUploadRows;
    m_lastUploadBytes = other.m_lastUploadBytes;
    m_dirty = other.m_dirty;
    m_initialized = other.m_initialized;
    other.m_resources = nullptr;
    other.m_texture = {};
    other.m_capacity = 0;
    other.m_width = 0;
    other.m_height = 0;
    other.m_texelsPerInstance = 0;
    other.m_dirtyFirstRow = 0;
    other.m_dirtyLastRow = 0;
    other.m_lastUploadFirstRow = 0;
    other.m_lastUploadRows = 0;
    other.m_lastUploadBytes = 0;
    other.m_dirty = false;
    other.m_initialized = false;
    return *this;
}

bool InstancePropertyTexture::initialize(gfx::ResourceManager* resources,
                                         const std::uint32_t texelsPerInstance,
                                         const std::uint32_t capacity,
                                         std::string name) {
    release();
    if (texelsPerInstance == 0 || texelsPerInstance > kMaxTexelsPerInstance || capacity == 0 ||
        capacity > maxCapacityFor(texelsPerInstance)) {
        return false;
    }

    const std::uint64_t totalTexels =
        static_cast<std::uint64_t>(texelsPerInstance) * capacity;
    if (totalTexels == 0 || totalTexels > UINT32_MAX) {
        return false;
    }

    const std::uint32_t width = kDefaultWidth;
    const std::uint32_t height =
        static_cast<std::uint32_t>((totalTexels + width - 1u) / width);
    if (width == 0 || height == 0 || height > kMaxHeight) {
        return false;
    }

    m_resources = resources;
    m_name = std::move(name);
    if (m_name.empty()) {
        m_name = "ecs.instancePropertyTexture";
    }
    m_capacity = capacity;
    m_width = static_cast<std::uint16_t>(width);
    m_height = static_cast<std::uint16_t>(height);
    m_texelsPerInstance = texelsPerInstance;
    m_data.assign(static_cast<std::size_t>(width) * height, Vec4{});
    m_initialized = true;
    m_dirty = true;
    m_dirtyFirstRow = 0;
    m_dirtyLastRow = height - 1;
    m_lastUploadFirstRow = 0;
    m_lastUploadRows = 0;
    m_lastUploadBytes = 0;

    if (m_resources == nullptr) {
        return true;
    }

    gfx::TextureDesc desc;
    desc.width = m_width;
    desc.height = m_height;
    desc.format = gfx::TextureFormat::RGBA32F;
    desc.name = m_name;
    m_texture = m_resources->createTexture(desc);
    if (!m_texture.valid()) {
        release();
        return false;
    }
    return true;
}

void InstancePropertyTexture::release() {
    if (m_resources != nullptr && m_texture.valid()) {
        m_resources->destroyTexture(m_texture);
    }
    m_texture = {};
    m_resources = nullptr;
    m_data.clear();
    m_name.clear();
    m_capacity = 0;
    m_width = 0;
    m_height = 0;
    m_texelsPerInstance = 0;
    m_dirtyFirstRow = 0;
    m_dirtyLastRow = 0;
    m_lastUploadFirstRow = 0;
    m_lastUploadRows = 0;
    m_lastUploadBytes = 0;
    m_dirty = false;
    m_initialized = false;
}

void InstancePropertyTexture::markRowsDirty(const std::uint32_t firstRow,
                                            const std::uint32_t lastRow) {
    if (firstRow > lastRow || firstRow >= m_height) {
        return;
    }
    const std::uint32_t clampedLast = std::min<std::uint32_t>(lastRow, m_height - 1u);
    if (!m_dirty) {
        m_dirty = true;
        m_dirtyFirstRow = firstRow;
        m_dirtyLastRow = clampedLast;
        return;
    }
    m_dirtyFirstRow = std::min(m_dirtyFirstRow, firstRow);
    m_dirtyLastRow = std::max(m_dirtyLastRow, clampedLast);
}

bool InstancePropertyTexture::setSlot(const std::uint32_t slot,
                                      const std::span<const Vec4> texels) {
    if (!m_initialized || slot >= m_capacity || texels.size() != m_texelsPerInstance) {
        return false;
    }
    const std::size_t base = static_cast<std::size_t>(slot) * m_texelsPerInstance;
    if (base + texels.size() > m_data.size()) {
        return false;
    }
    auto destination = m_data.begin() + static_cast<std::ptrdiff_t>(base);
    if (std::equal(texels.begin(), texels.end(), destination)) {
        return true;
    }
    std::copy(texels.begin(), texels.end(), destination);
    const std::uint32_t firstRow = static_cast<std::uint32_t>(base / m_width);
    const std::uint32_t lastRow =
        static_cast<std::uint32_t>((base + texels.size() - 1u) / m_width);
    markRowsDirty(firstRow, lastRow);
    return true;
}

bool InstancePropertyTexture::setTexel(const std::uint32_t slot, const std::uint32_t texel,
                                       const Vec4 value) {
    if (!m_initialized || slot >= m_capacity || texel >= m_texelsPerInstance) {
        return false;
    }
    const std::size_t index =
        static_cast<std::size_t>(slot) * m_texelsPerInstance + texel;
    if (index >= m_data.size()) {
        return false;
    }
    if (m_data[index] == value) {
        return true;
    }
    m_data[index] = value;
    const std::uint32_t row = static_cast<std::uint32_t>(index / m_width);
    markRowsDirty(row, row);
    return true;
}

bool InstancePropertyTexture::flush() {
    if (!m_initialized || !m_dirty) {
        return true;
    }

    const std::uint32_t firstRow = m_dirtyFirstRow;
    const std::uint32_t rows = m_dirtyLastRow - m_dirtyFirstRow + 1u;
    const std::uint64_t size =
        static_cast<std::uint64_t>(m_width) * rows * sizeof(Vec4);
    if (size == 0 || size > UINT32_MAX) {
        return false;
    }
    if (m_resources == nullptr) {
        m_lastUploadFirstRow = firstRow;
        m_lastUploadRows = rows;
        m_lastUploadBytes = static_cast<std::uint32_t>(size);
        m_dirty = false;
        return true;
    }
    if (!m_texture.valid()) {
        return false;
    }

    const std::uint16_t pitch =
        static_cast<std::uint16_t>(static_cast<std::uint32_t>(m_width) * sizeof(Vec4));
    const Vec4* data = m_data.data() + static_cast<std::size_t>(firstRow) * m_width;
    if (!m_resources->updateTexture(m_texture, data, static_cast<std::uint32_t>(size),
                                    m_width, static_cast<std::uint16_t>(rows), pitch, 0, 0, 0,
                                    static_cast<std::uint16_t>(firstRow))) {
        return false;
    }
    m_lastUploadFirstRow = firstRow;
    m_lastUploadRows = rows;
    m_lastUploadBytes = static_cast<std::uint32_t>(size);
    m_dirty = false;
    return true;
}

} // namespace hbg::ecs_render
