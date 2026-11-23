#include "ecs_render/instance_store.h"

#include "core/log.h"
#include "gfx/resource_manager.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <utility>

namespace hbg::ecs_render {
namespace {

std::uint64_t alignUp(const std::uint64_t value, const std::uint64_t alignment) {
    const std::uint64_t mask = alignment - 1;
    if (value > std::numeric_limits<std::uint64_t>::max() - mask) {
        return 0;
    }
    return (value + mask) & ~mask;
}

std::uint64_t alignDown(const std::uint64_t value, const std::uint64_t alignment) {
    return value & ~(alignment - 1);
}

} // namespace

bool InstanceStore::initialize(gfx::ResourceManager* resources, const gfx::VertexLayout& layout,
                               InstanceStoreConfig config) {
    shutdown();

    const std::uint32_t stride = layout.stride();
    if (!layout.ready() || stride < 16 || stride % 16 != 0 || !std::has_single_bit(stride)) {
        HBG_LOGE("InstanceStore requires a finalized layout with a power-of-two stride of at least 16 bytes");
        return false;
    }

    const std::uint64_t stride64 = stride;
    const std::uint64_t allocatorBytes = alignDown(config.allocatorBytes, stride64);
    const std::uint64_t maxBufferBytes = alignDown(config.maxBufferBytes, stride64);
    const std::uint64_t initialBufferBytes = alignUp(config.initialBufferBytes, stride64);
    if (allocatorBytes < stride64 || maxBufferBytes < stride64 || initialBufferBytes == 0 ||
        initialBufferBytes > allocatorBytes || maxBufferBytes > allocatorBytes ||
        initialBufferBytes > maxBufferBytes) {
        HBG_LOGE("InstanceStore has an invalid buffer configuration");
        return false;
    }

    const std::uint64_t requestedChunk = std::max<std::uint64_t>(stride64, config.copyChunkBytes);
    const std::uint64_t copyChunkBytes =
        std::min<std::uint64_t>(std::numeric_limits<std::uint32_t>::max(),
                                alignDown(requestedChunk, stride64));

    m_resources = resources;
    m_layout = layout;
    m_stride = stride;
    m_allocatorBytes = allocatorBytes;
    m_physicalBytes = initialBufferBytes;
    m_maxBufferBytes = maxBufferBytes;
    m_copyChunkBytes = static_cast<std::uint32_t>(copyChunkBytes);
    m_bufferFlags = config.bufferFlags;
    m_name = config.name.empty() ? std::string{"ecs.instanceStore"} : std::move(config.name);
    m_allocator = GpuAllocator(m_allocatorBytes, m_stride);

    if (m_resources != nullptr) {
        m_buffer = createBuffer(m_physicalBytes);
        if (!m_buffer.valid()) {
            reset();
            return false;
        }
    }

    m_initialized = true;
    return true;
}

void InstanceStore::shutdown() {
    if (m_resources != nullptr && m_buffer.valid()) {
        m_resources->destroyBuffer(m_buffer);
    }
    reset();
}

void InstanceStore::reset() noexcept {
    m_allocator = GpuAllocator{};
    m_resources = nullptr;
    m_buffer = {};
    m_layout = gfx::VertexLayout{};
    std::vector<std::byte>{}.swap(m_shadow);
    m_name = {};
    m_stride = 0;
    m_allocatorBytes = 0;
    m_physicalBytes = 0;
    m_maxBufferBytes = 0;
    m_copyChunkBytes = 0;
    m_bufferFlags = BGFX_BUFFER_NONE;
    m_initialized = false;
}

gfx::BufferHandle InstanceStore::createBuffer(const std::uint64_t bytes) {
    if (m_resources == nullptr || m_stride == 0) {
        return {};
    }

    const std::uint64_t count = bytes / m_stride;
    if (count == 0 || count > std::numeric_limits<std::uint32_t>::max()) {
        return {};
    }

    gfx::BufferDesc desc;
    desc.type = gfx::BufferType::StorageVertex;
    desc.count = static_cast<std::uint32_t>(count);
    desc.layout = &m_layout;
    desc.flags = m_bufferFlags;
    desc.name = m_name;
    return m_resources->createBuffer(desc);
}

bool InstanceStore::uploadShadow(const gfx::BufferHandle buffer, std::uint64_t bytes) {
    if (m_resources == nullptr || !buffer.valid()) {
        return false;
    }
    if ((m_bufferFlags & BGFX_BUFFER_COMPUTE_WRITE) != 0) {
        return true;
    }

    bytes = alignDown(bytes, m_stride);
    std::uint64_t offset = 0;
    while (offset < bytes) {
        const std::uint64_t remaining = bytes - offset;
        const std::uint64_t chunk = alignDown(std::min<std::uint64_t>(remaining, m_copyChunkBytes), m_stride);
        if (chunk == 0) {
            return false;
        }
        if (!m_resources->updateBuffer(buffer, m_shadow.data() + static_cast<std::size_t>(offset),
                                       static_cast<std::uint32_t>(chunk), static_cast<std::uint32_t>(offset))) {
            return false;
        }
        offset += chunk;
    }
    return true;
}

bool InstanceStore::ensureCapacity(const std::uint64_t requiredBytes) {
    if (!m_initialized) {
        return false;
    }
    if (requiredBytes == 0) {
        return true;
    }

    const std::uint64_t required = alignUp(requiredBytes, m_stride);
    if (required == 0 || required <= m_physicalBytes) {
        return required != 0;
    }
    if (required > m_maxBufferBytes || required > m_allocatorBytes) {
        return false;
    }

    std::uint64_t newBytes = m_physicalBytes;
    while (newBytes < required) {
        if (newBytes > m_maxBufferBytes / 2) {
            newBytes = m_maxBufferBytes;
            break;
        }
        newBytes *= 2;
    }
    newBytes = alignDown(newBytes, m_stride);
    if (newBytes < required) {
        return false;
    }

    if (m_resources != nullptr) {
        const gfx::BufferHandle next = createBuffer(newBytes);
        if (!next.valid()) {
            return false;
        }
        const std::uint64_t copyBytes = std::min<std::uint64_t>(m_shadow.size(), m_physicalBytes);
        if (!uploadShadow(next, copyBytes)) {
            m_resources->destroyBuffer(next);
            return false;
        }
        if (m_buffer.valid()) {
            m_resources->destroyBuffer(m_buffer);
        }
        m_buffer = next;
    }

    m_physicalBytes = newBytes;
    if ((m_bufferFlags & BGFX_BUFFER_COMPUTE_WRITE) == 0) {
        m_shadow.resize(static_cast<std::size_t>(newBytes));
    }
    return true;
}

GpuAllocation InstanceStore::allocate(const std::uint64_t bytes, const std::uint32_t alignment) {
    if (!m_initialized || bytes == 0 || bytes > m_allocatorBytes) {
        return {};
    }

    const std::uint64_t required = alignUp(bytes, m_stride);
    if (required == 0 || required > m_allocatorBytes) {
        return {};
    }

    const std::uint32_t requestedAlignment = alignment == 0 ? m_stride : alignment;
    const std::uint32_t aligned = std::max(requestedAlignment, m_stride);
    const GpuAllocation allocation = m_allocator.allocate(required, aligned);
    if (allocation.empty()) {
        return {};
    }
    if (allocation.begin % m_stride != 0 || allocation.end % m_stride != 0) {
        m_allocator.release(allocation);
        return {};
    }
    if (allocation.end > m_physicalBytes && !ensureCapacity(allocation.end)) {
        m_allocator.release(allocation);
        return {};
    }
    return allocation;
}

void InstanceStore::release(const GpuAllocation allocation) {
    m_allocator.release(allocation);
}

void InstanceStore::ensureShadow(const std::uint64_t bytes) {
    if (bytes <= m_shadow.size()) {
        return;
    }
    m_shadow.resize(static_cast<std::size_t>(bytes));
}

bool InstanceStore::write(const std::uint64_t offset, const void* data, const std::uint64_t size) {
    if (!writeGpu(offset, data, size)) {
        return false;
    }
    if (size == 0) {
        return true;
    }
    ensureShadow(offset + size);
    std::memcpy(m_shadow.data() + static_cast<std::size_t>(offset), data,
                static_cast<std::size_t>(size));
    return true;
}

bool InstanceStore::writeBytes(const std::uint64_t offset, const void* data,
                               const std::uint64_t size) {
    if (!m_initialized) {
        return false;
    }
    if (size == 0) {
        return true;
    }
    if (data == nullptr) {
        return false;
    }
    if ((m_bufferFlags & BGFX_BUFFER_COMPUTE_WRITE) != 0) {
        return false;
    }
    if (offset % 4 != 0 || size % 4 != 0) {
        return false;
    }
    if (offset > m_physicalBytes || size > m_physicalBytes - offset ||
        offset > std::numeric_limits<std::uint32_t>::max() ||
        size > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }

    const std::uint64_t blockStart = offset - offset % m_stride;
    const std::uint64_t blockEnd = alignUp(offset + size, m_stride);
    if (blockEnd == 0 || blockEnd > m_physicalBytes) {
        return false;
    }
    ensureShadow(blockEnd);

    std::vector<std::byte> block(m_stride);
    const auto* source = static_cast<const std::byte*>(data);
    for (std::uint64_t blockOffset = blockStart; blockOffset < blockEnd;
         blockOffset += m_stride) {
        std::memcpy(block.data(), m_shadow.data() + static_cast<std::size_t>(blockOffset),
                    m_stride);

        const std::uint64_t copyBegin = std::max(blockOffset, offset);
        const std::uint64_t copyEnd = std::min(blockOffset + m_stride, offset + size);
        if (copyBegin < copyEnd) {
            std::memcpy(block.data() + static_cast<std::size_t>(copyBegin - blockOffset),
                        source + static_cast<std::size_t>(copyBegin - offset),
                        static_cast<std::size_t>(copyEnd - copyBegin));
        }

        if (!writeGpu(blockOffset, block.data(), m_stride)) {
            return false;
        }
        std::memcpy(m_shadow.data() + static_cast<std::size_t>(blockOffset), block.data(),
                    m_stride);
    }
    return true;
}

bool InstanceStore::writeGpu(const std::uint64_t offset, const void* data,
                             const std::uint64_t size) {
    if (!m_initialized) {
        return false;
    }
    if ((m_bufferFlags & BGFX_BUFFER_COMPUTE_WRITE) != 0) {
        return false;
    }
    if (size == 0) {
        return true;
    }
    if (data == nullptr) {
        return false;
    }
    if (offset % m_stride != 0 || size % m_stride != 0) {
        return false;
    }
    if (offset > m_physicalBytes || size > m_physicalBytes - offset ||
        offset > std::numeric_limits<std::uint32_t>::max() ||
        size > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }

    if (m_resources != nullptr) {
        if (!m_buffer.valid() ||
            !m_resources->updateBuffer(m_buffer, data, static_cast<std::uint32_t>(size),
                                       static_cast<std::uint32_t>(offset))) {
            return false;
        }
    }
    return true;
}

bgfx::BufferHandle InstanceStore::nativeBuffer() const {
    if (m_resources == nullptr || !m_buffer.valid()) {
        return {};
    }
    return m_resources->native(m_buffer);
}

std::uint32_t InstanceStore::previousTransformOffset() const noexcept {
    if (!m_initialized) {
        return 0;
    }
    const bgfx::VertexLayout& layout = m_layout.native();
    if (!layout.has(bgfx::Attrib::TexCoord4) || !layout.has(bgfx::Attrib::TexCoord5) ||
        !layout.has(bgfx::Attrib::TexCoord6) || !layout.has(bgfx::Attrib::TexCoord7)) {
        return 0;
    }
    const std::uint32_t offset = layout.getOffset(bgfx::Attrib::TexCoord4);
    if (layout.getOffset(bgfx::Attrib::TexCoord5) != offset + 16 ||
        layout.getOffset(bgfx::Attrib::TexCoord6) != offset + 32 ||
        layout.getOffset(bgfx::Attrib::TexCoord7) != offset + 48 ||
        offset + 64 > m_stride) {
        return 0;
    }
    return offset;
}

std::uint32_t InstanceStore::startVertex(const GpuAllocation allocation) const noexcept {
    if (!m_initialized || m_stride == 0 || allocation.empty() || allocation.begin % m_stride != 0 ||
        allocation.end > m_physicalBytes) {
        return UINT32_MAX;
    }
    const std::uint64_t vertex = allocation.begin / m_stride;
    if (vertex > std::numeric_limits<std::uint32_t>::max()) {
        return UINT32_MAX;
    }
    return static_cast<std::uint32_t>(vertex);
}

InstanceStoreStats InstanceStore::stats() const noexcept {
    InstanceStoreStats result;
    result.allocatorBytes = m_allocatorBytes;
    result.physicalBytes = m_physicalBytes;
    result.usedBytes = m_allocator.usedSpace();
    result.freeBytes = m_allocator.freeSpace();
    result.highWater = m_allocator.onePastHighestUsedAddress();
    result.shadowBytes = m_shadow.size();
    result.freeBlocks = m_allocator.freeBlockCount();
    result.bytesPerInstance = m_stride;
    return result;
}

bool InstanceStore::validate() const {
    if (!m_initialized || m_stride < 16 || m_stride % 16 != 0 || !std::has_single_bit(m_stride) ||
        !m_layout.ready() || m_layout.stride() != m_stride || m_allocatorBytes < m_stride ||
        m_maxBufferBytes < m_stride || m_maxBufferBytes > m_allocatorBytes ||
        m_physicalBytes < m_stride || m_physicalBytes > m_maxBufferBytes ||
        m_physicalBytes % m_stride != 0 || m_shadow.size() > m_physicalBytes ||
        !m_allocator.validate() || m_allocator.size() != m_allocatorBytes ||
        m_allocator.minimumAlignment() != m_stride) {
        return false;
    }
    if (m_resources != nullptr && !m_buffer.valid()) {
        return false;
    }
    return true;
}

} // namespace hbg::ecs_render
