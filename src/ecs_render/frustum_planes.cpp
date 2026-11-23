#include "ecs_render/frustum_planes.h"

#if defined(HBG_HAVE_AVX2)
#include "ecs_render/frustum_planes_avx2.h"
#endif

#include <cmath>
#include <cstdint>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#elif defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
#include <cpuid.h>
#endif

namespace hbg::ecs_render {
namespace {

IntersectResult intersect2Scalar(const std::span<const PlanePacket4> packets,
                                 const Bounds& bounds) {
    if (!bounds.valid()) {
        return IntersectResult::In;
    }

    const Vec3 center = bounds.center();
    const Vec3 extents = bounds.extents();
    std::uint32_t inCount = 0;
    for (const PlanePacket4& packet : packets) {
        for (std::uint32_t index = 0; index < 4; ++index) {
            const float distance = packet.xs[index] * center.x + packet.ys[index] * center.y +
                                   packet.zs[index] * center.z + packet.distances[index];
            const float radius = std::abs(packet.xs[index]) * extents.x +
                                 std::abs(packet.ys[index]) * extents.y +
                                 std::abs(packet.zs[index]) * extents.z;
            if (distance + radius < 0.0f) {
                return IntersectResult::Out;
            }
            if (distance >= radius) {
                ++inCount;
            }
        }
    }

    return inCount == 4u * packets.size() ? IntersectResult::In : IntersectResult::Partial;
}

IntersectResult intersect2NoPartialScalar(const std::span<const PlanePacket4> packets,
                                          const Bounds& bounds) {
    if (!bounds.valid()) {
        return IntersectResult::In;
    }

    const Vec3 center = bounds.center();
    const Vec3 extents = bounds.extents();
    for (const PlanePacket4& packet : packets) {
        for (std::uint32_t index = 0; index < 4; ++index) {
            const float distance = packet.xs[index] * center.x + packet.ys[index] * center.y +
                                   packet.zs[index] * center.z + packet.distances[index];
            const float radius = std::abs(packet.xs[index]) * extents.x +
                                 std::abs(packet.ys[index]) * extents.y +
                                 std::abs(packet.zs[index]) * extents.z;
            if (distance + radius <= 0.0f) {
                return IntersectResult::Out;
            }
        }
    }

    return IntersectResult::In;
}

bool detectAvx2() {
#if defined(HBG_HAVE_AVX2) && defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    int registers[4] = {};
    __cpuid(registers, 0);
    if (registers[0] < 7) {
        return false;
    }
    __cpuid(registers, 1);
    const bool osxsave = (registers[2] & (1 << 27)) != 0;
    const bool avx = (registers[2] & (1 << 28)) != 0;
    if (!osxsave || !avx || (_xgetbv(0) & 0x6) != 0x6) {
        return false;
    }
    __cpuidex(registers, 7, 0);
    return (registers[1] & (1 << 5)) != 0;
#elif defined(HBG_HAVE_AVX2) && (defined(__GNUC__) || defined(__clang__)) && \
    (defined(__x86_64__) || defined(__i386__))
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") != 0;
#else
    return false;
#endif
}

bool useAvx2() {
    static const bool available = detectAvx2();
    return available;
}

} // namespace

bool avx2Available() {
    return useAvx2();
}

void buildPlanePackets(const std::span<const Vec4> planes,
                       std::vector<PlanePacket4>& packets) {
    packets.assign((planes.size() + 3) / 4, PlanePacket4{});
    for (std::size_t index = 0; index < planes.size(); ++index) {
        PlanePacket4& packet = packets[index >> 2];
        const std::size_t lane = index & 3;
        packet.xs[lane] = planes[index].x;
        packet.ys[lane] = planes[index].y;
        packet.zs[lane] = planes[index].z;
        packet.distances[lane] = planes[index].w;
    }

    for (std::size_t index = planes.size(); index < packets.size() * 4; ++index) {
        PlanePacket4& packet = packets[index >> 2];
        const std::size_t lane = index & 3;
        packet.xs[lane] = 1.0f;
        packet.ys[lane] = 0.0f;
        packet.zs[lane] = 0.0f;
        packet.distances[lane] = 1.0e9f;
    }
}

std::vector<PlanePacket4> buildPlanePackets(const std::span<const Vec4> planes) {
    std::vector<PlanePacket4> packets;
    buildPlanePackets(planes, packets);
    return packets;
}

IntersectResult intersect2(const std::span<const PlanePacket4> packets, const Bounds& bounds) {
#if defined(HBG_HAVE_AVX2)
    if (useAvx2()) {
        return intersect2Avx2(packets, bounds);
    }
#endif
    return intersect2Scalar(packets, bounds);
}

IntersectResult intersect2NoPartial(const std::span<const PlanePacket4> packets,
                                    const Bounds& bounds) {
#if defined(HBG_HAVE_AVX2)
    if (useAvx2()) {
        return intersect2NoPartialAvx2(packets, bounds);
    }
#endif
    return intersect2NoPartialScalar(packets, bounds);
}

} // namespace hbg::ecs_render
