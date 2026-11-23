#include "render/deformation/deformation_buffers.h"

#include "core/log.h"
#include "render/material/material_system.h"

#include <algorithm>

namespace hbg::render {
namespace {

constexpr std::uint32_t kDeformationChunkSize = 2048;

} // namespace

std::uint32_t DeformationBuffers::resizeCapacity(const std::uint32_t required,
                                                 const std::uint32_t current) {
    if (required == 0) {
        return current;
    }
    if (current <= required || current - required > kDeformationChunkSize) {
        const std::uint64_t chunks =
            static_cast<std::uint64_t>(required) / kDeformationChunkSize + 1u;
        const std::uint64_t next = chunks * kDeformationChunkSize;
        if (next > UINT32_MAX) {
            return 0;
        }
        return static_cast<std::uint32_t>(next);
    }
    return current;
}

bool DeformationBuffers::init(gfx::ResourceManager& resources) {
    m_resources = &resources;
    m_layout = meshVertexLayout();
    m_positionLayout.add(bgfx::Attrib::TexCoord4, 3, bgfx::AttribType::Float);
    m_positionLayout.end();
    return m_layout.ready() && m_positionLayout.ready();
}

void DeformationBuffers::shutdown(gfx::ResourceManager& resources) {
    auto destroy = [&resources](gfx::BufferHandle& buffer) {
        if (buffer.valid()) {
            resources.destroyBuffer(buffer);
            buffer = {};
        }
    };
    destroy(m_sourceBuffer);
    destroy(m_skinMatrixBuffer);
    destroy(m_morphRangeBuffer);
    destroy(m_morphDeltaBuffer);
    destroy(m_morphWeightBuffer);
    destroy(m_sparseSkinBuffer);
    for (gfx::BufferHandle& buffer : m_deformedBuffers) {
        destroy(buffer);
    }
    for (gfx::BufferHandle& buffer : m_positionBuffers) {
        destroy(buffer);
    }
    m_resources = nullptr;
    m_sourceCapacity = 0;
    m_skinMatrixCapacity = 0;
    m_morphRangeCapacity = 0;
    m_morphDeltaCapacity = 0;
    m_morphWeightCapacity = 0;
    m_sparseSkinCapacity = 0;
    m_deformedCapacities = {};
    m_positionCapacities = {};
    m_deformedFlags = {};
    m_positionFlags = {};
    m_vertexCount = 0;
    m_skinMatrixCount = 0;
    m_morphRangeCount = 0;
    m_morphDeltaCount = 0;
    m_morphWeightCount = 0;
    m_activeIndex = 0;
}

bool DeformationBuffers::ensureVertexBuffer(gfx::BufferHandle& buffer, std::uint32_t& capacity,
                                            std::uint16_t& currentFlags,
                                            const std::uint32_t required, const std::uint16_t flags,
                                            const gfx::VertexLayout& layout, const char* name) {
    if (m_resources == nullptr || required == 0 || !layout.ready()) {
        return false;
    }
    const std::uint32_t nextCapacity = resizeCapacity(required, capacity);
    if (nextCapacity == 0) {
        HBG_LOGE("deformation buffer '{}' capacity overflow (required={})", name, required);
        return false;
    }
    if (buffer.valid() && nextCapacity == capacity && currentFlags == flags) {
        return true;
    }

    if (buffer.valid()) {
        m_resources->destroyBuffer(buffer);
        buffer = {};
    }
    gfx::BufferDesc desc;
    desc.type = gfx::BufferType::StorageVertex;
    desc.count = nextCapacity;
    desc.layout = &layout;
    desc.flags = flags;
    desc.name = name;
    buffer = m_resources->createBuffer(desc);
    if (!buffer.valid()) {
        HBG_LOGE("deformation buffer '{}' creation failed ({} vertices)", name, nextCapacity);
        capacity = 0;
        currentFlags = 0;
        return false;
    }
    capacity = nextCapacity;
    currentFlags = flags;
    return true;
}

bool DeformationBuffers::ensureSourceBuffer(const std::uint32_t required, const void* data) {
    if (m_resources == nullptr || required == 0 || data == nullptr || !m_layout.ready()) {
        return false;
    }
    const std::uint32_t nextCapacity = resizeCapacity(required, m_sourceCapacity);
    if (nextCapacity == 0) {
        HBG_LOGE("deformation source buffer capacity overflow (required={})", required);
        return false;
    }
    const std::uint32_t vertexStride = static_cast<std::uint32_t>(sizeof(asset::MeshVertex));
    if (m_sourceBuffer.valid() && nextCapacity == m_sourceCapacity) {
        return m_resources->updateBuffer(m_sourceBuffer, data, required * vertexStride);
    }
    if (m_sourceBuffer.valid()) {
        m_resources->destroyBuffer(m_sourceBuffer);
        m_sourceBuffer = {};
    }
    gfx::BufferDesc desc;
    desc.type = gfx::BufferType::StorageVertex;
    desc.count = nextCapacity;
    desc.layout = &m_layout;
    desc.flags = BGFX_BUFFER_COMPUTE_READ;
    desc.name = "deformation.sourceVertices";
    m_sourceBuffer = m_resources->createBuffer(desc);
    if (!m_sourceBuffer.valid()) {
        HBG_LOGE("deformation source buffer creation failed ({} capacity)", nextCapacity);
        m_sourceCapacity = 0;
        return false;
    }
    m_sourceCapacity = nextCapacity;
    if (!m_resources->updateBuffer(m_sourceBuffer, data, required * vertexStride)) {
        m_resources->destroyBuffer(m_sourceBuffer);
        m_sourceBuffer = {};
        m_sourceCapacity = 0;
        HBG_LOGE("deformation source buffer upload failed ({} vertices)", required);
        return false;
    }
    return true;
}

bool DeformationBuffers::ensureSkinMatrixBuffer(const std::uint32_t required) {
    if (m_resources == nullptr || required == 0) {
        return false;
    }
    const std::uint32_t nextCapacity = resizeCapacity(required, m_skinMatrixCapacity);
    if (nextCapacity == 0) {
        HBG_LOGE("deformation skin matrix buffer capacity overflow (required={})", required);
        return false;
    }
    if (m_skinMatrixBuffer.valid() && nextCapacity == m_skinMatrixCapacity) {
        return true;
    }

    if (m_skinMatrixBuffer.valid()) {
        m_resources->destroyBuffer(m_skinMatrixBuffer);
        m_skinMatrixBuffer = {};
    }
    gfx::BufferDesc desc;
    desc.type = gfx::BufferType::Storage;
    desc.count = nextCapacity * 16u;
    desc.flags = BGFX_BUFFER_COMPUTE_READ;
    desc.name = "deformation.skinMatrices";
    m_skinMatrixBuffer = m_resources->createBuffer(desc);
    if (!m_skinMatrixBuffer.valid()) {
        HBG_LOGE("deformation skin matrix buffer creation failed ({} matrices)", nextCapacity);
        m_skinMatrixCapacity = 0;
        return false;
    }
    m_skinMatrixCapacity = nextCapacity;
    return true;
}

bool DeformationBuffers::ensureRawBuffer(gfx::BufferHandle& buffer, std::uint32_t& capacity,
                                         const std::uint32_t required, const char* name) {
    if (m_resources == nullptr || required == 0) {
        return false;
    }
    const std::uint32_t nextCapacity = resizeCapacity(required, capacity);
    if (nextCapacity == 0) {
        HBG_LOGE("deformation buffer '{}' capacity overflow (required={})", name, required);
        return false;
    }
    if (buffer.valid() && nextCapacity == capacity) {
        return true;
    }

    if (buffer.valid()) {
        m_resources->destroyBuffer(buffer);
        buffer = {};
    }
    gfx::BufferDesc desc;
    desc.type = gfx::BufferType::Storage;
    desc.count = nextCapacity;
    desc.flags = BGFX_BUFFER_COMPUTE_READ;
    desc.name = name;
    buffer = m_resources->createBuffer(desc);
    if (!buffer.valid()) {
        HBG_LOGE("deformation buffer '{}' creation failed ({} floats)", name, nextCapacity);
        capacity = 0;
        return false;
    }
    capacity = nextCapacity;
    return true;
}

bool DeformationBuffers::upload(const DeformationFrameView& frame) {
    if (m_resources == nullptr || !frame.valid()) {
        return false;
    }
    const std::uint32_t sourceVertexCount =
        static_cast<std::uint32_t>(frame.sourceVertices.size());
    const std::uint32_t matrixCount = static_cast<std::uint32_t>(frame.skinMatrices.size());
    const std::uint32_t vertexCount = frame.deformedVertexCount;
    const std::uint32_t morphRangeCount =
        static_cast<std::uint32_t>(frame.morphRanges.size());
    const std::uint32_t morphDeltaCount =
        static_cast<std::uint32_t>(frame.morphDeltas.size());
    const std::uint32_t morphWeightCount =
        static_cast<std::uint32_t>(frame.morphWeights.size());
    const std::uint32_t sparsePairCount =
        static_cast<std::uint32_t>(frame.sparseSkin.size());
    if (!ensureSourceBuffer(sourceVertexCount, frame.sourceVertices.data()) ||
        !ensureVertexBuffer(m_deformedBuffers[frame.activeIndex],
                            m_deformedCapacities[frame.activeIndex],
                            m_deformedFlags[frame.activeIndex], vertexCount,
                            frame.cpuSkinning ? BGFX_BUFFER_NONE
                                              : BGFX_BUFFER_COMPUTE_READ_WRITE,
                            m_layout, "deformation.deformedVertices") ||
        !ensureVertexBuffer(m_positionBuffers[frame.activeIndex],
                            m_positionCapacities[frame.activeIndex],
                            m_positionFlags[frame.activeIndex], vertexCount,
                            frame.cpuSkinning ? BGFX_BUFFER_NONE
                                              : BGFX_BUFFER_COMPUTE_READ_WRITE,
                            m_positionLayout, "deformation.deformedPositions") ||
        !ensureSkinMatrixBuffer(matrixCount) ||
        !ensureRawBuffer(m_morphRangeBuffer, m_morphRangeCapacity,
                         std::max(morphRangeCount * 2u, 1u), "deformation.morphRanges") ||
        !ensureRawBuffer(m_morphDeltaBuffer, m_morphDeltaCapacity,
                         std::max(morphDeltaCount, 1u), "deformation.morphDeltas") ||
        !ensureRawBuffer(m_morphWeightBuffer, m_morphWeightCapacity,
                         std::max(morphWeightCount, 1u), "deformation.morphWeights") ||
        !ensureRawBuffer(m_sparseSkinBuffer, m_sparseSkinCapacity,
                         std::max(sparsePairCount * 2u, 1u), "deformation.sparseSkin")) {
        return false;
    }

    if (frame.cpuSkinning &&
        (frame.cpuDeformedVertices.size() < vertexCount ||
         frame.cpuDeformedPositions.size() < vertexCount)) {
        HBG_LOGE("deformation CPU fallback data is incomplete ({} vertices)", vertexCount);
        return false;
    }
    if (frame.cpuSkinning &&
        !m_resources->updateBuffer(m_deformedBuffers[frame.activeIndex],
                                   frame.cpuDeformedVertices.data(),
                                   vertexCount * static_cast<std::uint32_t>(
                                                    sizeof(asset::MeshVertex)))) {
        HBG_LOGE("deformation CPU fallback vertex upload failed ({} vertices)", vertexCount);
        return false;
    }
    if (frame.cpuSkinning &&
        !m_resources->updateBuffer(m_positionBuffers[frame.activeIndex],
                                   frame.cpuDeformedPositions.data(),
                                   vertexCount * static_cast<std::uint32_t>(sizeof(Vec3)))) {
        HBG_LOGE("deformation CPU fallback position upload failed ({} vertices)", vertexCount);
        return false;
    }

    const std::uint32_t matrixBytes = matrixCount * static_cast<std::uint32_t>(sizeof(Mat4));
    if (!m_resources->updateBuffer(m_skinMatrixBuffer, frame.skinMatrices.data(), matrixBytes)) {
        HBG_LOGE("deformation buffer upload failed ({} source vertices, {} deformed vertices, {} matrices)",
                 sourceVertexCount, vertexCount, matrixCount);
        return false;
    }
    if (morphRangeCount != 0 &&
        !m_resources->updateBuffer(m_morphRangeBuffer, frame.morphRanges.data(),
                                   morphRangeCount * static_cast<std::uint32_t>(sizeof(asset::MorphRange)))) {
        HBG_LOGE("deformation morph range upload failed ({} ranges)", morphRangeCount);
        return false;
    }
    if (morphDeltaCount != 0 &&
        !m_resources->updateBuffer(m_morphDeltaBuffer, frame.morphDeltas.data(),
                                   morphDeltaCount * static_cast<std::uint32_t>(sizeof(float)))) {
        HBG_LOGE("deformation morph delta upload failed ({} floats)", morphDeltaCount);
        return false;
    }
    if (morphWeightCount != 0 &&
        !m_resources->updateBuffer(m_morphWeightBuffer, frame.morphWeights.data(),
                                   morphWeightCount * static_cast<std::uint32_t>(sizeof(float)))) {
        HBG_LOGE("deformation morph weight upload failed ({} floats)", morphWeightCount);
        return false;
    }
    if (sparsePairCount != 0 &&
        !m_resources->updateBuffer(m_sparseSkinBuffer, frame.sparseSkin.data(),
                                   sparsePairCount * static_cast<std::uint32_t>(sizeof(Vec2)))) {
        HBG_LOGE("deformation sparse skin upload failed ({} pairs)", sparsePairCount);
        return false;
    }

    m_activeIndex = frame.activeIndex;
    m_vertexCount = vertexCount;
    m_skinMatrixCount = matrixCount;
    m_morphRangeCount = morphRangeCount;
    m_morphDeltaCount = morphDeltaCount;
    m_morphWeightCount = morphWeightCount;
    return true;
}

} // namespace hbg::render
