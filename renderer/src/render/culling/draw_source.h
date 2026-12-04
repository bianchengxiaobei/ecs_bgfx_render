#pragma once

#include "gfx/buffer.h"
#include "gfx/texture.h"
#include "render/culling/draw_list.h"
#include "render/deformation/deformation_frame.h"

#include <cstdint>
#include <span>
#include <vector>

namespace hbg::render {

struct EcsDrawCommand {
    uint32_t itemIndex = UINT32_MAX;
    uint32_t firstInstance = 0;
    uint32_t instanceCount = 0;
    bool compactedInstances = false;
};

struct EcsShadowBatch {
    uint32_t firstCaster = 0;
    uint32_t casterCount = 0;
    uint32_t indexOffset = 0;
    uint32_t indexCount = 0;
    Vec4 localCenter;
    Vec4 localExtents;
};

struct GpuDeformedBoundsKey {
    uint32_t objectIndex = UINT32_MAX;
    uint32_t meshIndex = UINT32_MAX;
};

struct EcsOcclusionSnapshot {
    Mat4 viewProjection = Mat4::identity();
    float nearPlane = 0.1f;
    uint16_t width = 0;
    uint16_t height = 0;
    uint64_t sequence = 0;
    bool orthographic = false;
    bool homogeneousDepth = false;
    bool originBottomLeft = false;
};

struct EcsOcclusionStats {
    bool active = false;
    uint64_t tested = 0;
    uint64_t occluded = 0;
    uint16_t width = 0;
    uint16_t height = 0;
};

struct EcsPickInstance {
    uint32_t slot = UINT32_MAX;
    uint32_t meshIndex = UINT32_MAX;
    uint32_t materialIndex = UINT32_MAX;
    uint32_t indexOffset = 0;
    uint32_t indexCount = 0;
    uint32_t deformedVertexOffset = UINT32_MAX;
    uint32_t deformedVertexCount = 0;
    uint32_t subMeshIndex = 0;
    Mat4 world = Mat4::identity();
    Vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    float alphaCutoff = 0.5f;
    float alphaRemapMin = 0.0f;
    float alphaRemapMax = 1.0f;
    asset::CullMode cullMode = asset::CullMode::Back;
    bool skinned = false;
    bool transparent = false;
    bool alphaClip = false;

    bool valid() const { return slot != UINT32_MAX && meshIndex != UINT32_MAX && indexCount != 0; }
    uint32_t id() const { return slot == UINT32_MAX ? 0u : slot + 1u; }
};

class EcsDrawSource {
public:
    virtual ~EcsDrawSource() = default;

    virtual std::span<const DrawItem> items() const = 0;
    virtual gfx::BufferHandle instanceBuffer() const = 0;
    virtual gfx::TextureHandle instancePropertyTexture(std::uint64_t) const { return {}; }
    virtual std::uint32_t instanceStride() const { return 0; }
    virtual gfx::BufferHandle commandInstanceBuffer() const { return {}; }
    virtual gfx::BufferHandle compactionIndexBuffer() const { return {}; }
    virtual void prepare(const ViewState&) const {}
    virtual void setGpuCompactionEnabled(bool) const {}
    virtual std::span<const EcsDrawCommand> commands() const { return {}; }
    virtual uint32_t drawRangeCount() const { return 0; }
    virtual bool buildShadowGpuData(const DrawItemView&, std::vector<uint32_t>&,
                                    std::vector<EcsShadowBatch>&) const {
        return false;
    }
    virtual bool commandPathActive() const { return false; }
    virtual bool gpuCompactionActive() const { return false; }
    virtual uint32_t compactedInstanceCount() const { return 0; }
    virtual bool hasWideSkin() const { return false; }
    virtual void updateDeformation() const {}
    virtual bool deformationFrame(DeformationFrameView&) const { return false; }
    virtual void applyGpuDeformedBounds(std::span<const GpuDeformedBoundsKey>,
                                        std::span<const Bounds>) const {}
    virtual void resetDeformationHistory() const {}
    virtual void setOcclusionData(const EcsOcclusionSnapshot&, std::span<const float>) const {}
    virtual void clearOcclusionData() const {}
    virtual EcsOcclusionStats occlusionStats() const { return {}; }
    virtual void collectPickInstances(std::vector<EcsPickInstance>&) const {}
    virtual bool fillPickInstance(uint32_t, EcsPickInstance&) const { return false; }
};

} // namespace hbg::render
