#pragma once

#include "asset/mesh.h"
#include "core/math.h"

#include <cstdint>
#include <span>

namespace hbg::render {


struct DeformationFrameView {
    std::span<const asset::MeshVertex> sourceVertices;
    std::span<const Mat4> skinMatrices;
    std::span<const asset::MorphRange> morphRanges;
    std::span<const float> morphDeltas;
    std::span<const float> morphWeights;
    std::span<const Vec2> sparseSkin;
    std::span<const asset::MeshVertex> cpuDeformedVertices;
    std::span<const Vec3> cpuDeformedPositions;
    std::uint32_t deformedVertexCount = 0;
    std::uint32_t activeIndex = 0;
    bool cpuSkinning = false;

    bool valid() const {
        return !sourceVertices.empty() && !skinMatrices.empty() && deformedVertexCount != 0 &&
               activeIndex < 2;
    }
};

} // namespace hbg::render
