#pragma once

#include "asset/skin.h"
#include "core/bounds.h"
#include "core/math.h"

#include <cstdint>
#include <string>

namespace hbg::render {

enum class ShadowCastingMode : std::uint8_t {
    Off = 0,
    On = 1,
    TwoSided = 2,
    ShadowsOnly = 3,
};

enum class MotionVectorGenerationMode : std::uint8_t {
    Camera = 0,
    Object = 1,
    ForceNoMotion = 2,
};

struct RenderObject {
    std::string name;
    uint32_t meshIndex = UINT32_MAX;
    Mat4 world = Mat4::identity();
    Mat4 prevWorld = Mat4::identity();
    Bounds worldBounds;
    int sortingLayer = 0;
    int sortingOrder = 0;
    int rendererPriority = 0;
    uint16_t lightLayerMask = 0xffffu;
    ShadowCastingMode shadowCastingMode = ShadowCastingMode::On;
    MotionVectorGenerationMode motionMode = MotionVectorGenerationMode::Object;
    bool receiveShadows = true;
    bool staticShadowCaster = false;
    asset::Skin skin;
};

} // namespace hbg::render
