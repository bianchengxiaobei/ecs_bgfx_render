#pragma once

#include "asset/mesh.h"
#include "asset/skin.h"
#include "core/bounds.h"

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace hbg::ecs_deform {

inline constexpr std::uint32_t kInvalidDeformIndex = UINT32_MAX;
inline constexpr std::uint32_t kDeformBufferStartIndex = 1;
inline constexpr std::uint32_t kMorphWeightsPerInstance = asset::kMaxMorphTargets;

std::uint32_t maxSkinInfluences(const asset::Mesh& mesh);

using MorphRange = asset::MorphRange;

struct MorphMeshData {
    std::vector<MorphRange> ranges;
    std::vector<float> deltas;
    std::uint32_t targetCount = 0;

    bool empty() const noexcept { return targetCount == 0; }
};

MorphMeshData buildMorphData(const asset::Mesh& mesh);

struct SparseSkinMeshData {
    std::vector<Vec2> ranges;
    std::vector<Vec2> influences;

    bool empty() const noexcept { return ranges.empty(); }
};

SparseSkinMeshData buildSparseSkinData(const asset::Mesh& mesh);

struct DeformationAllocation {
    std::uint32_t deformedVertexOffset = kInvalidDeformIndex;
    std::uint32_t sourceVertexOffset = kInvalidDeformIndex;
    std::uint32_t skinMatrixOffset = kInvalidDeformIndex;
    std::uint32_t vertexCount = 0;
    std::uint32_t boneCount = 0;
    std::uint32_t influenceCount = 4;
    std::uint32_t instanceIndex = kInvalidDeformIndex;
    std::uint32_t morphRangeOffset = kInvalidDeformIndex;
    std::uint32_t morphDeltaOffset = kInvalidDeformIndex;
    std::uint32_t morphWeightOffset = kInvalidDeformIndex;
    std::uint32_t morphTargetCount = 0;
    std::uint32_t sparseRangeOffset = kInvalidDeformIndex;
    std::uint32_t sparseInfluenceOffset = kInvalidDeformIndex;
    std::uint32_t sparseInfluenceCount = 0;
    bool cpuSkinning = false;
    bool boundsValid = false;
    Bounds localBounds{};

    bool hasMorph() const {
        return morphTargetCount != 0 && morphRangeOffset != kInvalidDeformIndex &&
               morphWeightOffset != kInvalidDeformIndex;
    }

    bool hasSparseSkin() const {
        return influenceCount > 4 && sparseRangeOffset != kInvalidDeformIndex &&
               sparseInfluenceOffset != kInvalidDeformIndex && sparseInfluenceCount != 0;
    }

    bool valid() const {
        return deformedVertexOffset != kInvalidDeformIndex &&
               sourceVertexOffset != kInvalidDeformIndex &&
               skinMatrixOffset != kInvalidDeformIndex && vertexCount != 0 && boneCount != 0 &&
               influenceCount >= 1;
    }
};

class DeformationLayout {
  public:
    struct MorphAllocation {
        std::uint32_t rangeOffset = kInvalidDeformIndex;
        std::uint32_t deltaOffset = kInvalidDeformIndex;
        std::uint32_t vertexCount = 0;
        std::uint32_t targetCount = 0;

        bool valid() const {
            return rangeOffset != kInvalidDeformIndex && vertexCount != 0 &&
                   targetCount != 0;
        }
    };

    struct SparseAllocation {
        std::uint32_t rangeOffset = kInvalidDeformIndex;
        std::uint32_t influenceOffset = kInvalidDeformIndex;
        std::uint32_t vertexCount = 0;
        std::uint32_t influenceCount = 0;

        bool valid() const {
            return rangeOffset != kInvalidDeformIndex &&
                   influenceOffset != kInvalidDeformIndex && vertexCount != 0 &&
                   influenceCount != 0;
        }
    };

    void reset() noexcept;

    DeformationAllocation allocate(std::uint32_t vertexCount, std::uint32_t boneCount,
                                   std::uint32_t influenceCount = 4,
                                   std::uint32_t sourceVertexOffset = kInvalidDeformIndex);
    std::uint32_t sourceOffsetFor(std::uint64_t sourceKey, std::uint32_t vertexCount);

    std::uint32_t deformedVertexCount() const noexcept { return m_deformedVertexCount; }
    std::uint32_t sourceVertexCount() const noexcept { return m_sourceVertexCount; }
    std::uint32_t skinMatrixCount() const noexcept { return m_skinMatrixCount; }
    std::uint32_t instanceCount() const noexcept { return m_instanceCount; }
    std::uint32_t morphRangeCount() const noexcept { return m_morphRangeCount; }
    std::uint32_t morphDeltaCount() const noexcept { return m_morphDeltaCount; }
    std::uint32_t morphWeightCount() const noexcept { return m_morphWeightCount; }
    std::uint32_t sparsePairCount() const noexcept { return m_sparsePairCount; }

    bool allocateMorph(std::uint64_t sourceKey, std::uint32_t vertexCount,
                       std::uint32_t targetCount, std::uint32_t deltaCount,
                       MorphAllocation& allocation, bool& created);
    bool allocateSparse(std::uint64_t sourceKey, std::uint32_t vertexCount,
                        std::uint32_t influenceCount, SparseAllocation& allocation,
                        bool& created);
    std::uint32_t allocateMorphWeights();

  private:
    struct SourceAllocation {
        std::uint32_t offset = kInvalidDeformIndex;
        std::uint32_t vertexCount = 0;
        MorphAllocation morph;
        SparseAllocation sparse;
    };

    std::uint32_t m_deformedVertexCount = kDeformBufferStartIndex;
    std::uint32_t m_sourceVertexCount = kDeformBufferStartIndex;
    std::uint32_t m_skinMatrixCount = kDeformBufferStartIndex;
    std::uint32_t m_instanceCount = 0;
    std::uint32_t m_morphRangeCount = 0;
    std::uint32_t m_morphDeltaCount = 0;
    std::uint32_t m_morphWeightCount = 0;
    std::uint32_t m_sparsePairCount = 0;
    std::unordered_map<std::uint64_t, SourceAllocation> m_sources;
};

struct DeformedVertex {
    Vec3 position;
    Vec3 normal;
    Vec3 tangent;
};

bool skinMeshCpu(const asset::Mesh& mesh, const asset::Skin& skin,
                 std::uint32_t deformedVertexOffset, std::uint32_t vertexCount,
                 std::span<const float> morphWeights,
                 std::span<asset::MeshVertex> deformedVertices,
                 std::span<Vec3> deformedPositions);

class DeformationBuffer {
  public:
    void reset(const DeformationLayout& layout);
    void ensureCapacity(const DeformationLayout& layout);

    bool copyMesh(const asset::Mesh& mesh, const DeformationAllocation& allocation);
    bool copySkin(const asset::Skin& skin, const DeformationAllocation& allocation);
    bool copyMorph(const MorphMeshData& morph, const DeformationAllocation& allocation);
    bool copySparse(const SparseSkinMeshData& sparse,
                    const DeformationAllocation& allocation);
    bool copyMorphWeights(std::span<const float> weights,
                          const DeformationAllocation& allocation);

    std::span<const DeformedVertex> vertices() const noexcept { return m_vertices; }
    std::span<const asset::MeshVertex> sourceVertices() const noexcept { return m_sourceVertices; }
    std::span<const Mat4> skinMatrices() const noexcept { return m_skinMatrices; }
    std::span<const MorphRange> morphRanges() const noexcept { return m_morphRanges; }
    std::span<const float> morphDeltas() const noexcept { return m_morphDeltas; }
    std::span<const float> morphWeights() const noexcept { return m_morphWeights; }
    std::span<const Vec2> sparseSkin() const noexcept { return m_sparseSkin; }
    std::span<asset::MeshVertex> cpuDeformedVertices() noexcept { return m_cpuVertices; }
    std::span<const asset::MeshVertex> cpuDeformedVertices() const noexcept {
        return m_cpuVertices;
    }
    std::span<Vec3> cpuDeformedPositions() noexcept { return m_cpuPositions; }
    std::span<const Vec3> cpuDeformedPositions() const noexcept { return m_cpuPositions; }

  private:
    std::vector<DeformedVertex> m_vertices;
    std::vector<asset::MeshVertex> m_sourceVertices;
    std::vector<Mat4> m_skinMatrices;
    std::vector<MorphRange> m_morphRanges;
    std::vector<float> m_morphDeltas;
    std::vector<float> m_morphWeights;
    std::vector<Vec2> m_sparseSkin;
    std::vector<asset::MeshVertex> m_cpuVertices;
    std::vector<Vec3> m_cpuPositions;
};

class DeformationFrame {
  public:
    void beginFrame();

    DeformationAllocation push(const asset::Mesh& mesh, const asset::Skin& skin,
                               std::uint64_t sourceKey = 0,
                               std::span<const float> morphWeights = {},
                               bool cpuSkinning = false, bool computeBounds = false);

    DeformationLayout& activeLayout() noexcept { return m_layouts[m_activeIndex]; }
    const DeformationLayout& activeLayout() const noexcept { return m_layouts[m_activeIndex]; }
    const DeformationLayout& previousLayout() const noexcept {
        return m_layouts[m_activeIndex ^ 1u];
    }

    DeformationBuffer& activeBuffer() noexcept { return m_buffers[m_activeIndex]; }
    const DeformationBuffer& activeBuffer() const noexcept { return m_buffers[m_activeIndex]; }
    const DeformationBuffer& previousBuffer() const noexcept {
        return m_buffers[m_activeIndex ^ 1u];
    }

    std::span<const asset::MeshVertex> sourceVertices() const noexcept {
        return activeBuffer().sourceVertices();
    }
    std::span<const Mat4> skinMatrices() const noexcept { return activeBuffer().skinMatrices(); }
    std::span<const MorphRange> morphRanges() const noexcept {
        return activeBuffer().morphRanges();
    }
    std::span<const float> morphDeltas() const noexcept { return activeBuffer().morphDeltas(); }
    std::span<const float> morphWeights() const noexcept {
        return activeBuffer().morphWeights();
    }
    std::span<const Vec2> sparseSkin() const noexcept { return activeBuffer().sparseSkin(); }
    std::span<const asset::MeshVertex> cpuDeformedVertices() const noexcept {
        return activeBuffer().cpuDeformedVertices();
    }
    std::span<const Vec3> cpuDeformedPositions() const noexcept {
        return activeBuffer().cpuDeformedPositions();
    }
    double boundsMs() const noexcept { return m_boundsMs; }

    std::uint32_t activeIndex() const noexcept { return m_activeIndex; }

  private:
    std::array<DeformationLayout, 2> m_layouts{};
    std::array<DeformationBuffer, 2> m_buffers{};
    std::uint32_t m_activeIndex = 1;
    double m_boundsMs = 0.0;
};

} // namespace hbg::ecs_deform
