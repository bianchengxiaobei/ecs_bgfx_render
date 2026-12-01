#pragma once

#include "core/bounds.h"
#include "core/math.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace hbg::asset {

inline constexpr std::uint32_t kMaxMorphTargets = 32;
inline constexpr std::uint32_t kMaxSkinInfluences = 8;

struct BoneWeight {
    Vec4 weights{0.0f, 0.0f, 0.0f, 0.0f};
    std::array<uint32_t, 4> joints{0, 0, 0, 0};
    Vec4 extraWeights{0.0f, 0.0f, 0.0f, 0.0f};
    std::array<uint32_t, 4> extraJoints{0, 0, 0, 0};
};

struct SkinInfluence {
    float weight = 0.0f;
    std::uint32_t joint = 0;
};

struct SkinInfluenceRange {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
};

struct MorphRange {
    float first = 0.0f;
    float last = 0.0f;
};

static_assert(sizeof(MorphRange) == sizeof(float) * 2);

struct MorphTarget {
    std::string name;
    std::vector<Vec3> positionDeltas;
    std::vector<Vec3> normalDeltas;
    std::vector<Vec3> tangentDeltas;
};

struct MeshVertex {
    Vec3 position;
    Vec3 normal{0.0f, 0.0f, 1.0f};
    Vec4 tangent{0.0f, 0.0f, 0.0f, 1.0f};
    Vec2 texcoord0;
    Vec2 texcoord1;
    Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    Vec4 skinJoints{0.0f, 0.0f, 0.0f, 0.0f};
    Vec4 skinWeights{0.0f, 0.0f, 0.0f, 0.0f};
};

struct SubMesh {
    uint32_t indexOffset = 0;
    uint32_t indexCount = 0;
    uint32_t materialIndex = 0;
    Bounds bounds;
};

struct Mesh {
    std::string name;
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<SubMesh> submeshes;
    Bounds bounds;
    bool hasNormals = false;
    bool hasTangents = false;
    bool hasUv0 = false;
    bool hasUv1 = false;
    bool hasColors = false;
    bool hasSkin = false;
    std::vector<BoneWeight> boneWeights;
    std::vector<SkinInfluence> skinInfluences;
    std::vector<SkinInfluenceRange> skinInfluenceRanges;
    std::vector<MorphTarget> morphTargets;
    std::vector<float> morphWeights;

    bool hasMorphTargets() const noexcept { return !morphTargets.empty(); }

    bool hasVariableSkinInfluences() const noexcept {
        return hasSkin && skinInfluenceRanges.size() == vertices.size();
    }

    void recomputeBounds();
    void generateNormals();
    void generateTangents();
    void generateLightmapUVs();
};

} // namespace hbg::asset
