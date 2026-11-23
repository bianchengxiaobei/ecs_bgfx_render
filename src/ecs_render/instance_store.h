#pragma once

#include "ecs_render/gpu_allocator.h"
#include "gfx/buffer.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace hbg::gfx {
class ResourceManager;
}

namespace hbg::ecs_render {

struct InstanceStoreConfig {
    std::uint64_t allocatorBytes = 1ull << 30;
    std::uint64_t initialBufferBytes = 32ull << 20;
    std::uint64_t maxBufferBytes = 1023ull << 20;
    std::uint32_t copyChunkBytes = 4u << 20;
    std::uint16_t bufferFlags = BGFX_BUFFER_NONE;
    std::string name = "ecs.instanceStore";
};

struct InstanceStoreStats {
    std::uint64_t allocatorBytes = 0;
    std::uint64_t physicalBytes = 0;
    std::uint64_t usedBytes = 0;
    std::uint64_t freeBytes = 0;
    std::uint64_t highWater = 0;
    std::uint64_t shadowBytes = 0;
    std::uint64_t freeBlocks = 0;
    std::uint32_t bytesPerInstance = 0;
};

class InstanceStore {
public:
    InstanceStore() = default;
    ~InstanceStore() = default;

    InstanceStore(const InstanceStore&) = delete;
    InstanceStore& operator=(const InstanceStore&) = delete;
    InstanceStore(InstanceStore&&) = delete;
    InstanceStore& operator=(InstanceStore&&) = delete;

    bool initialize(gfx::ResourceManager* resources, const gfx::VertexLayout& layout,
                    InstanceStoreConfig config = {});
    void shutdown();

    bool initialized() const noexcept { return m_initialized; }
    bool gpuBacked() const noexcept { return m_resources != nullptr; }
    gfx::ResourceManager* resourceManager() const noexcept { return m_resources; }

    GpuAllocation allocate(std::uint64_t bytes, std::uint32_t alignment = 0);
    void release(GpuAllocation allocation);

    bool ensureCapacity(std::uint64_t requiredBytes);
    bool write(std::uint64_t offset, const void* data, std::uint64_t size);
    bool writeBytes(std::uint64_t offset, const void* data, std::uint64_t size);
    bool writeGpu(std::uint64_t offset, const void* data, std::uint64_t size);
    bool write(GpuAllocation allocation, const void* data, std::uint64_t size) {
        return write(allocation.begin, data, size);
    }

    gfx::BufferHandle buffer() const noexcept { return m_buffer; }
    bgfx::BufferHandle nativeBuffer() const;
    const gfx::VertexLayout& layout() const noexcept { return m_layout; }
    std::uint32_t stride() const noexcept { return m_stride; }
    std::uint32_t previousTransformOffset() const noexcept;
    std::uint32_t startVertex(GpuAllocation allocation) const noexcept;

    std::uint64_t capacity() const noexcept { return m_physicalBytes; }
    std::uint64_t allocatorCapacity() const noexcept { return m_allocatorBytes; }
    std::uint64_t maxCapacity() const noexcept { return m_maxBufferBytes; }

    std::span<const std::byte> cpuData() const noexcept { return m_shadow; }
    InstanceStoreStats stats() const noexcept;
    bool validate() const;

private:
    gfx::BufferHandle createBuffer(std::uint64_t bytes);
    bool uploadShadow(gfx::BufferHandle buffer, std::uint64_t bytes);
    void ensureShadow(std::uint64_t bytes);
    void reset() noexcept;

    GpuAllocator m_allocator;
    gfx::ResourceManager* m_resources = nullptr;
    gfx::BufferHandle m_buffer;
    gfx::VertexLayout m_layout;
    std::vector<std::byte> m_shadow;
    std::string m_name;
    std::uint32_t m_stride = 0;
    std::uint64_t m_allocatorBytes = 0;
    std::uint64_t m_physicalBytes = 0;
    std::uint64_t m_maxBufferBytes = 0;
    std::uint32_t m_copyChunkBytes = 0;
    std::uint16_t m_bufferFlags = BGFX_BUFFER_NONE;
    bool m_initialized = false;
};

} // namespace hbg::ecs_render
