#include "ecs_render/frustum_planes_avx2.h"

#include <immintrin.h>

#include <bit>
#include <cstdint>

namespace hbg::ecs_render {
namespace {

__m128 absolute(__m128 value) {
    return _mm_andnot_ps(_mm_set1_ps(-0.0f), value);
}

bool outsidePacket128(const PlanePacket4& packet, const __m128 centerX,
                      const __m128 centerY, const __m128 centerZ, const __m128 extentX,
                      const __m128 extentY, const __m128 extentZ, const bool noPartial) {
    const __m128 xs = _mm_loadu_ps(packet.xs.data());
    const __m128 ys = _mm_loadu_ps(packet.ys.data());
    const __m128 zs = _mm_loadu_ps(packet.zs.data());
    const __m128 ds = _mm_loadu_ps(packet.distances.data());
    const __m128 distances = _mm_add_ps(
        _mm_add_ps(_mm_mul_ps(xs, centerX), _mm_mul_ps(ys, centerY)),
        _mm_add_ps(_mm_mul_ps(zs, centerZ), ds));
    const __m128 radii =
        _mm_add_ps(_mm_mul_ps(extentX, absolute(xs)),
                   _mm_add_ps(_mm_mul_ps(extentY, absolute(ys)),
                              _mm_mul_ps(extentZ, absolute(zs))));
    const __m128 sum = _mm_add_ps(distances, radii);
    const __m128 outside =
        noPartial ? _mm_cmp_ps(sum, _mm_setzero_ps(), _CMP_LE_OQ)
                  : _mm_cmp_ps(sum, _mm_setzero_ps(), _CMP_LT_OQ);
    return _mm_movemask_ps(outside) != 0;
}

__m128 insidePacket128(const PlanePacket4& packet, const __m128 centerX,
                       const __m128 centerY, const __m128 centerZ, const __m128 extentX,
                       const __m128 extentY, const __m128 extentZ) {
    const __m128 xs = _mm_loadu_ps(packet.xs.data());
    const __m128 ys = _mm_loadu_ps(packet.ys.data());
    const __m128 zs = _mm_loadu_ps(packet.zs.data());
    const __m128 ds = _mm_loadu_ps(packet.distances.data());
    const __m128 distances = _mm_add_ps(
        _mm_add_ps(_mm_mul_ps(xs, centerX), _mm_mul_ps(ys, centerY)),
        _mm_add_ps(_mm_mul_ps(zs, centerZ), ds));
    const __m128 radii =
        _mm_add_ps(_mm_mul_ps(extentX, absolute(xs)),
                   _mm_add_ps(_mm_mul_ps(extentY, absolute(ys)),
                              _mm_mul_ps(extentZ, absolute(zs))));
    return _mm_cmp_ps(distances, radii, _CMP_GE_OQ);
}

__m256 combine(const PlanePacket4& first, const PlanePacket4& second,
               const std::size_t offset) {
    const float* firstValues = nullptr;
    const float* secondValues = nullptr;
    switch (offset) {
    case 0:
        firstValues = first.xs.data();
        secondValues = second.xs.data();
        break;
    case 1:
        firstValues = first.ys.data();
        secondValues = second.ys.data();
        break;
    case 2:
        firstValues = first.zs.data();
        secondValues = second.zs.data();
        break;
    default:
        firstValues = first.distances.data();
        secondValues = second.distances.data();
        break;
    }
    return _mm256_set_m128(_mm_loadu_ps(secondValues), _mm_loadu_ps(firstValues));
}

IntersectResult intersect2Avx2Impl(const std::span<const PlanePacket4> packets,
                                   const Bounds& bounds, const bool noPartial) {
    if (!bounds.valid()) {
        return IntersectResult::In;
    }

    const Vec3 center = bounds.center();
    const Vec3 extents = bounds.extents();
    const __m256 centerX = _mm256_set1_ps(center.x);
    const __m256 centerY = _mm256_set1_ps(center.y);
    const __m256 centerZ = _mm256_set1_ps(center.z);
    const __m256 extentX = _mm256_set1_ps(extents.x);
    const __m256 extentY = _mm256_set1_ps(extents.y);
    const __m256 extentZ = _mm256_set1_ps(extents.z);
    const __m256 zero = _mm256_setzero_ps();
    const __m256 signMask = _mm256_set1_ps(-0.0f);

    std::uint32_t inCount = 0;
    std::size_t index = 0;
    for (; index + 1 < packets.size(); index += 2) {
        const __m256 xs = combine(packets[index], packets[index + 1], 0);
        const __m256 ys = combine(packets[index], packets[index + 1], 1);
        const __m256 zs = combine(packets[index], packets[index + 1], 2);
        const __m256 ds = combine(packets[index], packets[index + 1], 3);
        const __m256 distances = _mm256_add_ps(
            _mm256_add_ps(_mm256_mul_ps(xs, centerX), _mm256_mul_ps(ys, centerY)),
            _mm256_add_ps(_mm256_mul_ps(zs, centerZ), ds));
        const __m256 radii = _mm256_add_ps(
            _mm256_mul_ps(extentX, _mm256_andnot_ps(signMask, xs)),
            _mm256_add_ps(_mm256_mul_ps(extentY, _mm256_andnot_ps(signMask, ys)),
                          _mm256_mul_ps(extentZ, _mm256_andnot_ps(signMask, zs))));
        const __m256 sum = _mm256_add_ps(distances, radii);
        const __m256 outside =
            noPartial ? _mm256_cmp_ps(sum, zero, _CMP_LE_OQ)
                      : _mm256_cmp_ps(sum, zero, _CMP_LT_OQ);
        if (_mm256_movemask_ps(outside) != 0) {
            return IntersectResult::Out;
        }
        if (!noPartial) {
            const __m256 inside = _mm256_cmp_ps(distances, radii, _CMP_GE_OQ);
            inCount += static_cast<std::uint32_t>(
                std::popcount(static_cast<unsigned>(_mm256_movemask_ps(inside))));
        }
    }

    if (index < packets.size()) {
        const __m128 centerX128 = _mm_set1_ps(center.x);
        const __m128 centerY128 = _mm_set1_ps(center.y);
        const __m128 centerZ128 = _mm_set1_ps(center.z);
        const __m128 extentX128 = _mm_set1_ps(extents.x);
        const __m128 extentY128 = _mm_set1_ps(extents.y);
        const __m128 extentZ128 = _mm_set1_ps(extents.z);
        if (outsidePacket128(packets[index], centerX128, centerY128, centerZ128,
                             extentX128, extentY128, extentZ128, noPartial)) {
            return IntersectResult::Out;
        }
        if (!noPartial) {
            const __m128 inside = insidePacket128(
                packets[index], centerX128, centerY128, centerZ128, extentX128,
                extentY128, extentZ128);
            inCount += static_cast<std::uint32_t>(
                std::popcount(static_cast<unsigned>(_mm_movemask_ps(inside))));
        }
    }

    if (noPartial) {
        return IntersectResult::In;
    }
    return inCount == 4u * packets.size() ? IntersectResult::In : IntersectResult::Partial;
}

} // namespace

IntersectResult intersect2Avx2(const std::span<const PlanePacket4> packets,
                               const Bounds& bounds) {
    return intersect2Avx2Impl(packets, bounds, false);
}

IntersectResult intersect2NoPartialAvx2(const std::span<const PlanePacket4> packets,
                                        const Bounds& bounds) {
    return intersect2Avx2Impl(packets, bounds, true);
}

} // namespace hbg::ecs_render
