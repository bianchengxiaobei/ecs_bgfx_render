#pragma once

#include "ecs_render/frustum_planes.h"

#include <span>

namespace hbg::ecs_render {

IntersectResult intersect2Avx2(std::span<const PlanePacket4> packets, const Bounds& bounds);
IntersectResult intersect2NoPartialAvx2(std::span<const PlanePacket4> packets,
                                        const Bounds& bounds);

} // namespace hbg::ecs_render
