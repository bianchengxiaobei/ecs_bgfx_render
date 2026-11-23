#pragma once

#include "gfx/resource_manager.h"
#include "render/deformation/deformation_frame.h"

#include <array>
#include <cstdint>

namespace hbg::render {

class DeformationBuffers {
  public:
    bool init(gfx::ResourceManager& resources);
    void shutdown(gfx::ResourceManager& resources);

    bool upload(const DeformationFrameView& frame);

    gfx::BufferHandle sourceBuffer() const { return m_sourceBuffer; }
    gfx::BufferHandle skinMatrixBuffer() const { return m_skinMatrixBuffer; }
    gfx::BufferHandle deformedBuffer() const { return m_deformedBuffers[m_activeIndex]; }
    gfx::BufferHandle previousDeformedBuffer() const {
        return m_deformedBuffers[m_activeIndex ^ 1u];
    }
    gfx::BufferHandle positionBuffer() const { return m_positionBuffers[m_activeIndex]; }
    gfx::BufferHandle previousPositionBuffer() const {
        return m_positionBuffers[m_activeIndex ^ 1u];
    }
    gfx::BufferHandle morphRangeBuffer() const { return m_morphRangeBuffer; }
    gfx::BufferHandle morphDeltaBuffer() const { return m_morphDeltaBuffer; }
    gfx::BufferHandle morphWeightBuffer() const { return m_morphWeightBuffer; }
    gfx::BufferHandle sparseSkinBuffer() const { return m_sparseSkinBuffer; }

    std::uint32_t activeIndex() const { return m_activeIndex; }
    std::uint32_t vertexCount() const { return m_vertexCount; }
    std::uint32_t skinMatrixCount() const { return m_skinMatrixCount; }
    std::uint32_t morphRangeCount() const { return m_morphRangeCount; }
    std::uint32_t morphDeltaCount() const { return m_morphDeltaCount; }
    std::uint32_t morphWeightCount() const { return m_morphWeightCount; }

    static std::uint32_t resizeCapacity(std::uint32_t required, std::uint32_t current);

  private:
    bool ensureVertexBuffer(gfx::BufferHandle& buffer, std::uint32_t& capacity,
                            std::uint16_t& currentFlags, std::uint32_t required,
                            std::uint16_t flags, const gfx::VertexLayout& layout,
                            const char* name);
    bool ensureSourceBuffer(std::uint32_t required, const void* data);
    bool ensureSkinMatrixBuffer(std::uint32_t required);
    bool ensureRawBuffer(gfx::BufferHandle& buffer, std::uint32_t& capacity,
                         std::uint32_t required, const char* name);

    gfx::ResourceManager* m_resources = nullptr;
    gfx::VertexLayout m_layout;
    gfx::VertexLayout m_positionLayout;
    gfx::BufferHandle m_sourceBuffer;
    gfx::BufferHandle m_skinMatrixBuffer;
    gfx::BufferHandle m_morphRangeBuffer;
    gfx::BufferHandle m_morphDeltaBuffer;
    gfx::BufferHandle m_morphWeightBuffer;
    gfx::BufferHandle m_sparseSkinBuffer;
    std::array<gfx::BufferHandle, 2> m_deformedBuffers{};
    std::array<gfx::BufferHandle, 2> m_positionBuffers{};
    std::uint32_t m_sourceCapacity = 0;
    std::uint32_t m_skinMatrixCapacity = 0;
    std::uint32_t m_morphRangeCapacity = 0;
    std::uint32_t m_morphDeltaCapacity = 0;
    std::uint32_t m_morphWeightCapacity = 0;
    std::uint32_t m_sparseSkinCapacity = 0;
    std::array<std::uint32_t, 2> m_deformedCapacities{};
    std::array<std::uint32_t, 2> m_positionCapacities{};
    std::array<std::uint16_t, 2> m_deformedFlags{};
    std::array<std::uint16_t, 2> m_positionFlags{};
    std::uint32_t m_activeIndex = 0;
    std::uint32_t m_vertexCount = 0;
    std::uint32_t m_skinMatrixCount = 0;
    std::uint32_t m_morphRangeCount = 0;
    std::uint32_t m_morphDeltaCount = 0;
    std::uint32_t m_morphWeightCount = 0;
};

} // namespace hbg::render
