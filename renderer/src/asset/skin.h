#pragma once

#include "core/math.h"

#include <cstdint>
#include <vector>

namespace hbg::asset {

// Bind-pose skin matrices for one render object, following
// Unity.Entities.Graphics SkinnedMeshRendererBaker: jointWorld * inverseBind,
// expressed in the render object's local space.
struct Skin {
    std::uint32_t boneCount = 0;
    std::vector<Mat4> jointWorld;
    std::vector<Mat4> inverseBindMatrices;
    std::vector<Mat4> matrices;
    // Previous-frame palette used by the motion-vector pass. Empty means the
    // current palette is also valid for the previous frame (static skin).
    std::vector<Mat4> previousMatrices;

    bool valid() const { return boneCount > 0 && matrices.size() == boneCount; }
};

} // namespace hbg::asset
