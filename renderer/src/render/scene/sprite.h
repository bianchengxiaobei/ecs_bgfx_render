#pragma once

#include "core/bounds.h"
#include "core/math.h"

#include <cstdint>

namespace hbg::render {

// CPU-side description of one batched sprite quad. Sprites are submitted with
// SpriteRenderer components and rendered by the dedicated sprite pass with a
// shared unit-quad shader. uvRect is normalized to the source texture.
struct Sprite {
    int imageIndex = -1;
    Vec4 uvRect{0.0f, 0.0f, 1.0f, 1.0f};
    Vec2 size{1.0f, 1.0f};
    Vec2 pivot{0.5f, 0.5f};
    Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    Mat4 world = Mat4::identity();
    Bounds worldBounds;
    int sortingLayer = 0;
    int sortingOrder = 0;
    int rendererPriority = 0;
    bool alphaClip = false;
    float alphaCutoff = 0.5f;
    bool customSortPosition = false;
    Vec3 sortPosition{};
    // >0 enables scene-depth soft-particle fade in the sprite shader.
    float softDistance = 0.0f;
};

} // namespace hbg::render
