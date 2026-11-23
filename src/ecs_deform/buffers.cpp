#include "ecs_deform/buffers.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace hbg::ecs_deform {
namespace {

struct VertexInfluences {
    std::array<float, asset::kMaxSkinInfluences> weights{};
    std::array<std::uint32_t, asset::kMaxSkinInfluences> joints{};
    std::span<const asset::SkinInfluence> variable;
    bool usesVariable = false;

    std::size_t size() const noexcept {
        return usesVariable ? variable.size() : weights.size();
    }

    float weight(const std::size_t index) const noexcept {
        return usesVariable ? variable[index].weight : weights[index];
    }

    std::uint32_t joint(const std::size_t index) const noexcept {
        return usesVariable ? variable[index].joint : joints[index];
    }
};

VertexInfluences loadVertexInfluences(const asset::MeshVertex& vertex) {
    VertexInfluences result;
    result.weights = {vertex.skinWeights.x, vertex.skinWeights.y, vertex.skinWeights.z,
                      vertex.skinWeights.w, 0.0f, 0.0f, 0.0f, 0.0f};
    result.joints = {static_cast<std::uint32_t>(std::max(0.0f, vertex.skinJoints.x) + 0.5f),
                     static_cast<std::uint32_t>(std::max(0.0f, vertex.skinJoints.y) + 0.5f),
                     static_cast<std::uint32_t>(std::max(0.0f, vertex.skinJoints.z) + 0.5f),
                     static_cast<std::uint32_t>(std::max(0.0f, vertex.skinJoints.w) + 0.5f),
                     0u, 0u, 0u, 0u};
    return result;
}

VertexInfluences loadBoneInfluences(const asset::BoneWeight& weight) {
    VertexInfluences result;
    result.weights = {weight.weights.x, weight.weights.y, weight.weights.z, weight.weights.w,
                      weight.extraWeights.x, weight.extraWeights.y, weight.extraWeights.z,
                      weight.extraWeights.w};
    result.joints = {weight.joints[0], weight.joints[1], weight.joints[2], weight.joints[3],
                     weight.extraJoints[0], weight.extraJoints[1], weight.extraJoints[2],
                     weight.extraJoints[3]};
    return result;
}

float weightSum(const VertexInfluences& influences) {
    float sum = 0.0f;
    for (std::size_t influence = 0; influence < influences.size(); ++influence) {
        sum += influences.weight(influence);
    }
    return sum;
}

VertexInfluences loadInfluences(const asset::Mesh& mesh, const std::size_t vertex) {
    if (mesh.skinInfluenceRanges.size() == mesh.vertices.size()) {
        const asset::SkinInfluenceRange& range = mesh.skinInfluenceRanges[vertex];
        if (range.first <= mesh.skinInfluences.size() &&
            range.count <= mesh.skinInfluences.size() - range.first) {
            VertexInfluences result;
            result.usesVariable = true;
            result.variable = std::span<const asset::SkinInfluence>(mesh.skinInfluences)
                                  .subspan(range.first, range.count);
            return result;
        }
    }
    if (mesh.boneWeights.size() >= mesh.vertices.size()) {
        VertexInfluences result = loadBoneInfluences(mesh.boneWeights[vertex]);
        if (weightSum(result) > 0.0f) {
            return result;
        }
    }
    return loadVertexInfluences(mesh.vertices[vertex]);
}

} // namespace

std::uint32_t maxSkinInfluences(const asset::Mesh& mesh) {
    std::uint32_t result = 0;
    for (std::size_t index = 0; index < mesh.vertices.size(); ++index) {
        const VertexInfluences influences = loadInfluences(mesh, index);
        std::uint32_t count = 0;
        for (std::size_t influence = 0; influence < influences.size(); ++influence) {
            if (influences.weight(influence) > 0.0f) {
                ++count;
            }
        }
        result = std::max(result, count);
    }
    return std::max(result, 1u);
}

SparseSkinMeshData buildSparseSkinData(const asset::Mesh& mesh) {
    SparseSkinMeshData result;
    result.ranges.resize(mesh.vertices.size());
    for (std::size_t vertex = 0; vertex < mesh.vertices.size(); ++vertex) {
        const VertexInfluences influences = loadInfluences(mesh, vertex);
        const std::uint32_t first = static_cast<std::uint32_t>(result.influences.size());
        for (std::size_t influence = 0; influence < influences.size(); ++influence) {
            if (influences.weight(influence) <= 0.0f) {
                continue;
            }
            result.influences.push_back(Vec2(influences.weight(influence),
                                             static_cast<float>(influences.joint(influence))));
        }
        result.ranges[vertex] =
            Vec2(static_cast<float>(first), static_cast<float>(result.influences.size()));
    }
    return result;
}

bool skinMeshCpu(const asset::Mesh& mesh, const asset::Skin& skin,
                 const std::uint32_t deformedVertexOffset, const std::uint32_t vertexCount,
                 const std::span<const float> morphWeights,
                 const std::span<asset::MeshVertex> deformedVertices,
                 const std::span<Vec3> deformedPositions) {
    if (!skin.valid() || vertexCount == 0 ||
        deformedVertexOffset < kDeformBufferStartIndex ||
        mesh.vertices.size() < vertexCount ||
        static_cast<std::uint64_t>(deformedVertexOffset) + vertexCount >
            deformedVertices.size() ||
        static_cast<std::uint64_t>(deformedVertexOffset) + vertexCount >
            deformedPositions.size()) {
        return false;
    }

    const std::span<const float> weights =
        morphWeights.empty() ? std::span<const float>(mesh.morphWeights) : morphWeights;
    const std::uint32_t morphCount =
        static_cast<std::uint32_t>(std::min<std::size_t>(mesh.morphTargets.size(),
                                                         asset::kMaxMorphTargets));
    for (std::uint32_t vertex = 0; vertex < vertexCount; ++vertex) {
        const asset::MeshVertex& source = mesh.vertices[vertex];
        const VertexInfluences influences = loadInfluences(mesh, vertex);
        const float sourceWeightSum = weightSum(influences);

        Vec3 resultPosition = source.position;
        Vec3 resultNormal = source.normal;
        Vec3 resultTangent(source.tangent.x, source.tangent.y, source.tangent.z);
        if (sourceWeightSum > 0.0f) {
            Vec3 skinnedPosition{};
            Vec3 skinnedNormal{};
            Vec3 skinnedTangent{};
            float validWeightSum = 0.0f;
            for (std::size_t influence = 0; influence < influences.size(); ++influence) {
                const float weight = influences.weight(influence);
                const std::uint32_t joint = influences.joint(influence);
                if (weight <= 0.0f || joint >= skin.boneCount) {
                    continue;
                }
                const Mat4& matrix = skin.matrices[joint];
                skinnedPosition = skinnedPosition + transformPoint(matrix, source.position) * weight;
                skinnedNormal = skinnedNormal + transformDirection(matrix, source.normal) * weight;
                skinnedTangent = skinnedTangent + transformDirection(matrix, resultTangent) * weight;
                validWeightSum += weight;
            }
            if (validWeightSum > 0.0f) {
                resultPosition = skinnedPosition * (1.0f / validWeightSum);
                resultNormal = skinnedNormal * (1.0f / validWeightSum);
                resultTangent = skinnedTangent * (1.0f / validWeightSum);
            }
        }

        for (std::uint32_t targetIndex = 0; targetIndex < morphCount; ++targetIndex) {
            const float weight =
                targetIndex < weights.size() ? weights[targetIndex] : 0.0f;
            if (weight == 0.0f) {
                continue;
            }
            const asset::MorphTarget& target = mesh.morphTargets[targetIndex];
            if (vertex < target.positionDeltas.size()) {
                resultPosition = resultPosition + target.positionDeltas[vertex] * weight;
            }
            if (vertex < target.normalDeltas.size()) {
                resultNormal = resultNormal + target.normalDeltas[vertex] * weight;
            }
            if (vertex < target.tangentDeltas.size()) {
                resultTangent = resultTangent + target.tangentDeltas[vertex] * weight;
            }
        }

        asset::MeshVertex& output = deformedVertices[deformedVertexOffset + vertex];
        output = source;
        output.position = resultPosition;
        output.normal = resultNormal;
        output.tangent = Vec4(resultTangent.x, resultTangent.y, resultTangent.z, source.tangent.w);
        output.skinJoints = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
        output.skinWeights = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
        deformedPositions[deformedVertexOffset + vertex] = resultPosition;
    }
    return true;
}

MorphMeshData buildMorphData(const asset::Mesh& mesh) {
    MorphMeshData result;
    result.targetCount = static_cast<std::uint32_t>(std::min<std::size_t>(
        mesh.morphTargets.size(), asset::kMaxMorphTargets));
    result.ranges.resize(mesh.vertices.size());
    if (result.targetCount == 0) {
        return result;
    }

    for (std::size_t vertex = 0; vertex < mesh.vertices.size(); ++vertex) {
        const float first = static_cast<float>(result.deltas.size());
        for (std::uint32_t targetIndex = 0; targetIndex < result.targetCount; ++targetIndex) {
            const asset::MorphTarget& target = mesh.morphTargets[targetIndex];
            const Vec3 position = vertex < target.positionDeltas.size()
                                      ? target.positionDeltas[vertex]
                                      : Vec3{};
            const Vec3 normal = vertex < target.normalDeltas.size()
                                    ? target.normalDeltas[vertex]
                                    : Vec3{};
            const Vec3 tangent = vertex < target.tangentDeltas.size()
                                     ? target.tangentDeltas[vertex]
                                     : Vec3{};
            if (std::abs(position.x) + std::abs(position.y) + std::abs(position.z) +
                    std::abs(normal.x) + std::abs(normal.y) + std::abs(normal.z) +
                    std::abs(tangent.x) + std::abs(tangent.y) + std::abs(tangent.z) <=
                0.0f) {
                continue;
            }
            result.deltas.push_back(static_cast<float>(targetIndex));
            result.deltas.push_back(position.x);
            result.deltas.push_back(position.y);
            result.deltas.push_back(position.z);
            result.deltas.push_back(normal.x);
            result.deltas.push_back(normal.y);
            result.deltas.push_back(normal.z);
            result.deltas.push_back(tangent.x);
            result.deltas.push_back(tangent.y);
            result.deltas.push_back(tangent.z);
        }
        result.ranges[vertex] =
            MorphRange{first, static_cast<float>(result.deltas.size())};
    }
    return result;
}

void DeformationLayout::reset() noexcept {
    m_deformedVertexCount = kDeformBufferStartIndex;
    m_sourceVertexCount = kDeformBufferStartIndex;
    m_skinMatrixCount = kDeformBufferStartIndex;
    m_instanceCount = 0;
    m_morphRangeCount = 0;
    m_morphDeltaCount = 0;
    m_morphWeightCount = 0;
    m_sparsePairCount = 0;
    m_sources.clear();
}

bool DeformationLayout::allocateMorph(const std::uint64_t sourceKey,
                                      const std::uint32_t vertexCount,
                                      const std::uint32_t targetCount,
                                      const std::uint32_t deltaCount,
                                      MorphAllocation& allocation, bool& created) {
    created = false;
    if (sourceKey == 0 || vertexCount == 0 || targetCount == 0 ||
        targetCount > asset::kMaxMorphTargets) {
        return false;
    }
    const auto source = m_sources.find(sourceKey);
    if (source == m_sources.end() || source->second.vertexCount != vertexCount) {
        return false;
    }

    MorphAllocation& existing = source->second.morph;
    if (existing.valid()) {
        if (existing.vertexCount != vertexCount || existing.targetCount != targetCount) {
            return false;
        }
        allocation = existing;
        return true;
    }

    const std::uint64_t rangeEnd =
        static_cast<std::uint64_t>(m_morphRangeCount) + static_cast<std::uint64_t>(vertexCount) * 2u;
    const std::uint64_t deltaEnd =
        static_cast<std::uint64_t>(m_morphDeltaCount) +
        static_cast<std::uint64_t>(deltaCount) * 10u;
    if (rangeEnd > UINT32_MAX || deltaEnd > UINT32_MAX) {
        return false;
    }

    existing.rangeOffset = m_morphRangeCount;
    existing.deltaOffset = m_morphDeltaCount;
    existing.vertexCount = vertexCount;
    existing.targetCount = targetCount;
    m_morphRangeCount = static_cast<std::uint32_t>(rangeEnd);
    m_morphDeltaCount = static_cast<std::uint32_t>(deltaEnd);
    allocation = existing;
    created = true;
    return true;
}

bool DeformationLayout::allocateSparse(const std::uint64_t sourceKey,
                                       const std::uint32_t vertexCount,
                                       const std::uint32_t influenceCount,
                                       SparseAllocation& allocation, bool& created) {
    created = false;
    if (sourceKey == 0 || vertexCount == 0 || influenceCount == 0) {
        return false;
    }
    const auto source = m_sources.find(sourceKey);
    if (source == m_sources.end() || source->second.vertexCount != vertexCount) {
        return false;
    }

    SparseAllocation& existing = source->second.sparse;
    if (existing.valid()) {
        if (existing.vertexCount != vertexCount || existing.influenceCount != influenceCount) {
            return false;
        }
        allocation = existing;
        return true;
    }

    const std::uint64_t rangeEnd =
        static_cast<std::uint64_t>(m_sparsePairCount) + vertexCount;
    const std::uint64_t influenceEnd = rangeEnd + influenceCount;
    if (influenceEnd > UINT32_MAX) {
        return false;
    }

    existing.rangeOffset = m_sparsePairCount;
    existing.influenceOffset = static_cast<std::uint32_t>(rangeEnd);
    existing.vertexCount = vertexCount;
    existing.influenceCount = influenceCount;
    m_sparsePairCount = static_cast<std::uint32_t>(influenceEnd);
    allocation = existing;
    created = true;
    return true;
}

std::uint32_t DeformationLayout::allocateMorphWeights() {
    constexpr std::uint32_t kWeightsPerInstance = 8;
    const std::uint64_t end =
        static_cast<std::uint64_t>(m_morphWeightCount) + kWeightsPerInstance;
    if (end > UINT32_MAX) {
        return kInvalidDeformIndex;
    }
    const std::uint32_t offset = m_morphWeightCount;
    m_morphWeightCount = static_cast<std::uint32_t>(end);
    return offset;
}

std::uint32_t DeformationLayout::sourceOffsetFor(const std::uint64_t sourceKey,
                                                 const std::uint32_t vertexCount) {
    if (sourceKey == 0 || vertexCount == 0) {
        return kInvalidDeformIndex;
    }
    const auto existing = m_sources.find(sourceKey);
    if (existing != m_sources.end()) {
        return existing->second.vertexCount == vertexCount ? existing->second.offset
                                                           : kInvalidDeformIndex;
    }
    const std::uint64_t end =
        static_cast<std::uint64_t>(m_sourceVertexCount) + vertexCount;
    if (end > UINT32_MAX) {
        return kInvalidDeformIndex;
    }
    const SourceAllocation allocation{m_sourceVertexCount, vertexCount};
    m_sourceVertexCount = static_cast<std::uint32_t>(end);
    m_sources.emplace(sourceKey, allocation);
    return allocation.offset;
}

DeformationAllocation DeformationLayout::allocate(const std::uint32_t vertexCount,
                                                  const std::uint32_t boneCount,
                                                  const std::uint32_t influenceCount,
                                                  const std::uint32_t sourceVertexOffset) {
    if (vertexCount == 0 || boneCount == 0 || influenceCount < 1) {
        return {};
    }

    const std::uint64_t vertexEnd =
        static_cast<std::uint64_t>(m_deformedVertexCount) + vertexCount;
    const std::uint64_t skinEnd =
        static_cast<std::uint64_t>(m_skinMatrixCount) + boneCount;
    if (vertexEnd > UINT32_MAX || skinEnd > UINT32_MAX) {
        return {};
    }

    std::uint32_t sourceOffset = sourceVertexOffset;
    if (sourceOffset == kInvalidDeformIndex) {
        const std::uint64_t sourceEnd =
            static_cast<std::uint64_t>(m_sourceVertexCount) + vertexCount;
        if (sourceEnd > UINT32_MAX) {
            return {};
        }
        sourceOffset = m_sourceVertexCount;
        m_sourceVertexCount = static_cast<std::uint32_t>(sourceEnd);
    } else {
        const std::uint64_t sourceEnd =
            static_cast<std::uint64_t>(sourceOffset) + vertexCount;
        if (sourceOffset < kDeformBufferStartIndex || sourceEnd > m_sourceVertexCount) {
            return {};
        }
    }

    DeformationAllocation allocation;
    allocation.deformedVertexOffset = m_deformedVertexCount;
    allocation.sourceVertexOffset = sourceOffset;
    allocation.skinMatrixOffset = m_skinMatrixCount;
    allocation.vertexCount = vertexCount;
    allocation.boneCount = boneCount;
    allocation.influenceCount = influenceCount;
    allocation.instanceIndex = m_instanceCount;

    m_deformedVertexCount = static_cast<std::uint32_t>(vertexEnd);
    m_skinMatrixCount = static_cast<std::uint32_t>(skinEnd);
    ++m_instanceCount;
    return allocation;
}

void DeformationBuffer::reset(const DeformationLayout& layout) {
    m_vertices.assign(std::max<std::uint32_t>(layout.deformedVertexCount(), kDeformBufferStartIndex),
                      DeformedVertex{});
    m_sourceVertices.assign(std::max<std::uint32_t>(layout.sourceVertexCount(), kDeformBufferStartIndex),
                            asset::MeshVertex{});
    m_skinMatrices.assign(std::max<std::uint32_t>(layout.skinMatrixCount(), kDeformBufferStartIndex),
                          Mat4::identity());
    m_morphRanges.assign(layout.morphRangeCount(), MorphRange{});
    m_morphDeltas.assign(layout.morphDeltaCount(), 0.0f);
    m_morphWeights.assign(layout.morphWeightCount(), 0.0f);
    m_sparseSkin.assign(layout.sparsePairCount(), Vec2{});
    const std::uint32_t cpuVertexCount =
        std::max<std::uint32_t>(layout.deformedVertexCount(), kDeformBufferStartIndex);
    m_cpuVertices.assign(cpuVertexCount, asset::MeshVertex{});
    m_cpuPositions.assign(cpuVertexCount, Vec3{});
}

void DeformationBuffer::ensureCapacity(const DeformationLayout& layout) {
    const std::uint32_t vertexCount =
        std::max<std::uint32_t>(layout.deformedVertexCount(), kDeformBufferStartIndex);
    const std::uint32_t sourceVertexCount =
        std::max<std::uint32_t>(layout.sourceVertexCount(), kDeformBufferStartIndex);
    const std::uint32_t matrixCount =
        std::max<std::uint32_t>(layout.skinMatrixCount(), kDeformBufferStartIndex);
    if (m_vertices.size() < vertexCount) {
        m_vertices.resize(vertexCount, DeformedVertex{});
    }
    if (m_cpuVertices.size() < vertexCount) {
        m_cpuVertices.resize(vertexCount, asset::MeshVertex{});
        m_cpuPositions.resize(vertexCount, Vec3{});
    }
    if (m_sourceVertices.size() < sourceVertexCount) {
        m_sourceVertices.resize(sourceVertexCount, asset::MeshVertex{});
    }
    if (m_skinMatrices.size() < matrixCount) {
        m_skinMatrices.resize(matrixCount, Mat4::identity());
    }
    if (m_morphRanges.size() < layout.morphRangeCount()) {
        m_morphRanges.resize(layout.morphRangeCount(), MorphRange{});
    }
    if (m_morphDeltas.size() < layout.morphDeltaCount()) {
        m_morphDeltas.resize(layout.morphDeltaCount(), 0.0f);
    }
    if (m_morphWeights.size() < layout.morphWeightCount()) {
        m_morphWeights.resize(layout.morphWeightCount(), 0.0f);
    }
    if (m_sparseSkin.size() < layout.sparsePairCount()) {
        m_sparseSkin.resize(layout.sparsePairCount(), Vec2{});
    }
}

bool DeformationBuffer::copyMesh(const asset::Mesh& mesh,
                                 const DeformationAllocation& allocation) {
    if (!allocation.valid() || mesh.vertices.size() < allocation.vertexCount ||
        allocation.deformedVertexOffset < kDeformBufferStartIndex ||
        allocation.sourceVertexOffset < kDeformBufferStartIndex) {
        return false;
    }
    const std::uint64_t end =
        static_cast<std::uint64_t>(allocation.deformedVertexOffset) + allocation.vertexCount;
    const std::uint64_t sourceEnd =
        static_cast<std::uint64_t>(allocation.sourceVertexOffset) + allocation.vertexCount;
    if (end > m_vertices.size() || sourceEnd > m_sourceVertices.size()) {
        return false;
    }

    for (std::uint32_t index = 0; index < allocation.vertexCount; ++index) {
        const asset::MeshVertex& source = mesh.vertices[index];
        DeformedVertex& destination = m_vertices[allocation.deformedVertexOffset + index];
        destination.position = source.position;
        destination.normal = source.normal;
        destination.tangent = Vec3(source.tangent.x, source.tangent.y, source.tangent.z);

        asset::MeshVertex compacted = source;
        std::array<float, 4> weights = {source.skinWeights.x, source.skinWeights.y,
                                        source.skinWeights.z, source.skinWeights.w};
        std::array<float, 4> joints = {source.skinJoints.x, source.skinJoints.y,
                                       source.skinJoints.z, source.skinJoints.w};
        if (allocation.influenceCount < 4) {
            std::array<float, 4> packedWeights{};
            std::array<float, 4> packedJoints{};
            std::uint32_t packed = 0;
            for (std::uint32_t influence = 0; influence < 4; ++influence) {
                if (weights[influence] <= 0.0f || packed >= allocation.influenceCount) {
                    continue;
                }
                packedWeights[packed] = weights[influence];
                packedJoints[packed] = joints[influence];
                ++packed;
            }
            weights = packedWeights;
            joints = packedJoints;
        }
        compacted.skinWeights = Vec4(weights[0], weights[1], weights[2], weights[3]);
        compacted.skinJoints = Vec4(joints[0], joints[1], joints[2], joints[3]);
        m_sourceVertices[allocation.sourceVertexOffset + index] = compacted;
    }
    return true;
}

bool DeformationBuffer::copySkin(const asset::Skin& skin,
                                 const DeformationAllocation& allocation) {
    if (!allocation.valid() || skin.matrices.size() < allocation.boneCount ||
        allocation.skinMatrixOffset < kDeformBufferStartIndex) {
        return false;
    }
    const std::uint64_t end =
        static_cast<std::uint64_t>(allocation.skinMatrixOffset) + allocation.boneCount;
    if (end > m_skinMatrices.size()) {
        return false;
    }

    std::copy_n(skin.matrices.begin(), allocation.boneCount,
                m_skinMatrices.begin() + allocation.skinMatrixOffset);
    return true;
}

bool DeformationBuffer::copyMorph(const MorphMeshData& morph,
                                  const DeformationAllocation& allocation) {
    if (!allocation.hasMorph() || morph.targetCount != allocation.morphTargetCount ||
        morph.ranges.size() != allocation.vertexCount ||
        allocation.morphRangeOffset == kInvalidDeformIndex ||
        allocation.morphDeltaOffset == kInvalidDeformIndex) {
        return false;
    }
    const std::uint64_t rangeEnd =
        static_cast<std::uint64_t>(allocation.morphRangeOffset) + morph.ranges.size();
    const std::uint64_t deltaEnd =
        static_cast<std::uint64_t>(allocation.morphDeltaOffset) + morph.deltas.size();
    if (rangeEnd > m_morphRanges.size() || deltaEnd > m_morphDeltas.size()) {
        return false;
    }

    const float deltaOffset = static_cast<float>(allocation.morphDeltaOffset);
    for (std::size_t index = 0; index < morph.ranges.size(); ++index) {
        m_morphRanges[allocation.morphRangeOffset + index] =
            MorphRange{morph.ranges[index].first + deltaOffset,
                       morph.ranges[index].last + deltaOffset};
    }
    std::copy(morph.deltas.begin(), morph.deltas.end(),
              m_morphDeltas.begin() + allocation.morphDeltaOffset);
    return true;
}

bool DeformationBuffer::copySparse(const SparseSkinMeshData& sparse,
                                   const DeformationAllocation& allocation) {
    if (!allocation.hasSparseSkin() ||
        sparse.ranges.size() != allocation.vertexCount ||
        sparse.influences.size() != allocation.sparseInfluenceCount) {
        return false;
    }
    const std::uint64_t rangeEnd =
        static_cast<std::uint64_t>(allocation.sparseRangeOffset) + sparse.ranges.size();
    const std::uint64_t influenceEnd =
        static_cast<std::uint64_t>(allocation.sparseInfluenceOffset) + sparse.influences.size();
    if (rangeEnd > m_sparseSkin.size() || influenceEnd > m_sparseSkin.size()) {
        return false;
    }
    const float influenceOffset = static_cast<float>(allocation.sparseInfluenceOffset);
    for (std::size_t index = 0; index < sparse.ranges.size(); ++index) {
        m_sparseSkin[allocation.sparseRangeOffset + index] =
            Vec2(sparse.ranges[index].x + influenceOffset,
                 sparse.ranges[index].y + influenceOffset);
    }
    std::copy(sparse.influences.begin(), sparse.influences.end(),
              m_sparseSkin.begin() + allocation.sparseInfluenceOffset);
    return true;
}

bool DeformationBuffer::copyMorphWeights(const std::span<const float> weights,
                                         const DeformationAllocation& allocation) {
    constexpr std::size_t kWeightsPerInstance = 8;
    if (!allocation.hasMorph() || allocation.morphWeightOffset == kInvalidDeformIndex) {
        return false;
    }
    const std::uint64_t end =
        static_cast<std::uint64_t>(allocation.morphWeightOffset) + kWeightsPerInstance;
    if (end > m_morphWeights.size()) {
        return false;
    }
    float* destination = m_morphWeights.data() + allocation.morphWeightOffset;
    for (std::size_t index = 0; index < kWeightsPerInstance; ++index) {
        destination[index] = index < weights.size() ? weights[index] : 0.0f;
    }
    return true;
}

void DeformationFrame::beginFrame() {
    m_activeIndex ^= 1u;
    m_boundsMs = 0.0;
    m_layouts[m_activeIndex].reset();
    m_buffers[m_activeIndex].reset(m_layouts[m_activeIndex]);
}

DeformationAllocation DeformationFrame::push(const asset::Mesh& mesh,
                                             const asset::Skin& skin,
                                             const std::uint64_t sourceKey,
                                             const std::span<const float> morphWeights,
                                             const bool cpuSkinning,
                                             const bool computeBounds) {
    const std::uint32_t vertexCount = static_cast<std::uint32_t>(
        std::min<std::size_t>(mesh.vertices.size(), UINT32_MAX));
    if (vertexCount == 0 || !skin.valid()) {
        return {};
    }

    const std::uint32_t influenceCount = maxSkinInfluences(mesh);
    const MorphMeshData morph = buildMorphData(mesh);
    DeformationLayout& layout = m_layouts[m_activeIndex];
    const std::uint64_t key =
        sourceKey != 0 ? sourceKey : static_cast<std::uint64_t>(
                                        reinterpret_cast<std::uintptr_t>(&mesh));
    const std::uint32_t sourceOffset = layout.sourceOffsetFor(key, vertexCount);
    if (sourceOffset == kInvalidDeformIndex) {
        return {};
    }
    DeformationAllocation allocation =
        layout.allocate(vertexCount, skin.boneCount, influenceCount, sourceOffset);
    if (!allocation.valid()) {
        return {};
    }

    SparseSkinMeshData sparse;
    bool copySparse = false;
    if (influenceCount > 4) {
        sparse = buildSparseSkinData(mesh);
        DeformationLayout::SparseAllocation sparseAllocation;
        bool created = false;
        if (!layout.allocateSparse(key, vertexCount,
                                   static_cast<std::uint32_t>(sparse.influences.size()),
                                   sparseAllocation, created)) {
            return {};
        }
        allocation.sparseRangeOffset = sparseAllocation.rangeOffset;
        allocation.sparseInfluenceOffset = sparseAllocation.influenceOffset;
        allocation.sparseInfluenceCount = sparseAllocation.influenceCount;
        copySparse = created;
    }

    bool copyMorph = false;
    if (morph.targetCount != 0) {
        const std::size_t deltaCount = morph.deltas.size() / 10u;
        if (morph.deltas.size() % 10u != 0 ||
            deltaCount > UINT32_MAX) {
            return {};
        }
        DeformationLayout::MorphAllocation morphAllocation;
        bool created = false;
        if (!layout.allocateMorph(key, vertexCount, morph.targetCount,
                                  static_cast<std::uint32_t>(deltaCount),
                                  morphAllocation, created)) {
            return {};
        }
        const std::uint32_t weightOffset = layout.allocateMorphWeights();
        if (weightOffset == kInvalidDeformIndex) {
            return {};
        }
        allocation.morphRangeOffset = morphAllocation.rangeOffset;
        allocation.morphDeltaOffset = morphAllocation.deltaOffset;
        allocation.morphWeightOffset = weightOffset;
        allocation.morphTargetCount = morphAllocation.targetCount;
        copyMorph = created;
    }

    DeformationBuffer& buffer = m_buffers[m_activeIndex];
    buffer.ensureCapacity(layout);
    if (!buffer.copyMesh(mesh, allocation) || !buffer.copySkin(skin, allocation)) {
        return {};
    }
    if (copySparse && !buffer.copySparse(sparse, allocation)) {
        return {};
    }
    if (cpuSkinning || computeBounds) {
        const auto boundsBegin = computeBounds ? std::chrono::steady_clock::now()
                                               : std::chrono::steady_clock::time_point{};
        const std::span<const float> weights =
            !morphWeights.empty() ? morphWeights : std::span<const float>(mesh.morphWeights);
        if (!skinMeshCpu(mesh, skin, allocation.deformedVertexOffset, allocation.vertexCount,
                         weights, buffer.cpuDeformedVertices(),
                         buffer.cpuDeformedPositions())) {
            return {};
        }
        allocation.cpuSkinning = cpuSkinning;
        if (computeBounds) {
            const std::span<const Vec3> positions = buffer.cpuDeformedPositions();
            Bounds bounds;
            for (std::uint32_t vertex = 0; vertex < allocation.vertexCount; ++vertex) {
                bounds.expand(positions[allocation.deformedVertexOffset + vertex]);
            }
            if (bounds.valid()) {
                allocation.localBounds = bounds;
                allocation.boundsValid = true;
            }
        }
        if (computeBounds) {
            m_boundsMs += std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - boundsBegin)
                              .count();
        }
    }
    if (allocation.hasMorph()) {
        if (copyMorph && !buffer.copyMorph(morph, allocation)) {
            return {};
        }
        const std::span<const float> weights =
            !morphWeights.empty() ? morphWeights : std::span<const float>(mesh.morphWeights);
        if (!buffer.copyMorphWeights(weights, allocation)) {
            return {};
        }
    }
    return allocation;
}

} // namespace hbg::ecs_deform
