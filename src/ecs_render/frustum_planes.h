#pragma once

#include "core/bounds.h"
#include "core/math.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace hbg::ecs_render {

enum class IntersectResult : std::uint8_t {
    Out,
    In,
    Partial,
};

struct alignas(32) PlanePacket4 {
    std::array<float, 4> xs{};
    std::array<float, 4> ys{};
    std::array<float, 4> zs{};
    std::array<float, 4> distances{};
};

void buildPlanePackets(std::span<const Vec4> planes, std::vector<PlanePacket4>& packets);
std::vector<PlanePacket4> buildPlanePackets(std::span<const Vec4> planes);

IntersectResult intersect2(std::span<const PlanePacket4> packets, const Bounds& bounds);
IntersectResult intersect2NoPartial(std::span<const PlanePacket4> packets, const Bounds& bounds);

bool avx2Available();

} // namespace hbg::ecs_render
