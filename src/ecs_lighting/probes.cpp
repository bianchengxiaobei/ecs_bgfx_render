#include "ecs_lighting/probes.h"

#include "core/math.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace hbg::ecs_lighting {
namespace {

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

float dot4(const Vec4& lhs, const Vec4& rhs) {
    return lhs.x * rhs.x + lhs.y * rhs.y + lhs.z * rhs.z + lhs.w * rhs.w;
}

ecs::SHCoefficients weightedSH(
    const std::array<const ecs::SHCoefficients*, 4>& samples,
    const std::array<float, 4>& weights) {
    ecs::SHCoefficients result;
    for (std::size_t coefficient = 0; coefficient < result.sh.size(); ++coefficient) {
        Vec4 value{};
        for (std::size_t sample = 0; sample < samples.size(); ++sample) {
            const Vec4& source = samples[sample]->sh[coefficient];
            value.x += source.x * weights[sample];
            value.y += source.y * weights[sample];
            value.z += source.z * weights[sample];
            value.w += source.w * weights[sample];
        }
        result.sh[coefficient] = value;
    }
    return result;
}

bool finiteVec3(const Vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool finiteVec4(const Vec4& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) &&
           std::isfinite(value.z) && std::isfinite(value.w);
}

} // namespace

ecs::SHCoefficients makeConstantSH(const Vec3 color) {
    ecs::SHCoefficients result;
    result.sh[0] = Vec4(0.0f, 0.0f, 0.0f, color.x);
    result.sh[1] = Vec4(0.0f, 0.0f, 0.0f, color.y);
    result.sh[2] = Vec4(0.0f, 0.0f, 0.0f, color.z);
    result.sh[6] = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    result.sh[7] = Vec4(1.0f, 1.0f, 1.0f, 1.0f);
    return result;
}

ecs::SHCoefficients packUnitySHCoefficients(
    const std::array<std::array<float, 9>, 3>& coefficients, const Vec4 occlusion) {
    ecs::SHCoefficients result;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const auto& c = coefficients[channel];
        result.sh[channel] = Vec4(c[3], c[1], c[2], c[0] - c[6]);
        result.sh[3 + channel] = Vec4(c[4], c[5], c[6] * 3.0f, c[7]);
    }
    result.sh[6] = Vec4(coefficients[0][8], coefficients[1][8], coefficients[2][8], 1.0f);
    result.sh[7] = occlusion;
    return result;
}

bool validateProbeSet(const ProbeSet& set, std::string* error) {
    if (set.probes.empty()) {
        if (!set.tetrahedra.empty()) {
            return setError(error, "probe tetrahedra require at least one probe");
        }
        return true;
    }

    for (std::size_t index = 0; index < set.probes.size(); ++index) {
        if (!finiteVec3(set.probes[index].position)) {
            return setError(error, "probe position " + std::to_string(index) +
                                       " must be finite");
        }
        for (const Vec4& coefficient : set.probes[index].sh.sh) {
            if (!finiteVec4(coefficient)) {
                return setError(error, "probe SH " + std::to_string(index) +
                                           " must be finite");
            }
        }
    }

    for (std::size_t index = 0; index < set.tetrahedra.size(); ++index) {
        const std::array<std::uint32_t, 4>& tetrahedron = set.tetrahedra[index];
        for (const std::uint32_t probe : tetrahedron) {
            if (probe >= set.probes.size()) {
                return setError(error, "probe tetrahedron " + std::to_string(index) +
                                           " references an unknown probe");
            }
        }
        const Vec3 a = set.probes[tetrahedron[0]].position;
        const Vec3 b = set.probes[tetrahedron[1]].position;
        const Vec3 c = set.probes[tetrahedron[2]].position;
        const Vec3 d = set.probes[tetrahedron[3]].position;
        const float volume = dot(b - a, cross(c - a, d - a));
        if (std::fabs(volume) <= 1.0e-7f) {
            return setError(error, "probe tetrahedron " + std::to_string(index) +
                                       " is degenerate");
        }
    }
    return true;
}

bool interpolateProbeSH(const ProbeSet& set, const Vec3 position, ecs::SHCoefficients& sh,
                        std::string* error) {
    if (set.probes.empty()) {
        return setError(error, "probe set is empty");
    }

    constexpr float kTolerance = 1.0e-4f;
    for (const std::array<std::uint32_t, 4>& tetrahedron : set.tetrahedra) {
        if (tetrahedron[0] >= set.probes.size() || tetrahedron[1] >= set.probes.size() ||
            tetrahedron[2] >= set.probes.size() || tetrahedron[3] >= set.probes.size()) {
            return setError(error, "probe set contains an invalid tetrahedron");
        }
        const Vec3 a = set.probes[tetrahedron[0]].position;
        const Vec3 b = set.probes[tetrahedron[1]].position;
        const Vec3 c = set.probes[tetrahedron[2]].position;
        const Vec3 d = set.probes[tetrahedron[3]].position;
        const Vec3 v0 = b - a;
        const Vec3 v1 = c - a;
        const Vec3 v2 = d - a;
        const Vec3 vp = position - a;
        const float determinant = dot(v0, cross(v1, v2));
        if (std::fabs(determinant) <= 1.0e-7f) {
            continue;
        }
        const float u = dot(vp, cross(v1, v2)) / determinant;
        const float v = dot(v0, cross(vp, v2)) / determinant;
        const float w = dot(v0, cross(v1, vp)) / determinant;
        const float t = 1.0f - u - v - w;
        if (u < -kTolerance || v < -kTolerance || w < -kTolerance || t < -kTolerance) {
            continue;
        }
        const std::array<const ecs::SHCoefficients*, 4> samples{
            &set.probes[tetrahedron[0]].sh, &set.probes[tetrahedron[1]].sh,
            &set.probes[tetrahedron[2]].sh, &set.probes[tetrahedron[3]].sh};
        const std::array<float, 4> weights{t, u, v, w};
        sh = weightedSH(samples, weights);
        return true;
    }

    std::size_t nearest = 0;
    float nearestDistance = std::numeric_limits<float>::max();
    for (std::size_t index = 0; index < set.probes.size(); ++index) {
        const Vec3 delta = position - set.probes[index].position;
        const float distance = dot(delta, delta);
        if (distance < nearestDistance) {
            nearestDistance = distance;
            nearest = index;
        }
    }
    sh = set.probes[nearest].sh;
    return true;
}

Vec3 evaluateSH9(const ecs::SHCoefficients& sh, const Vec3 normal) {
    const Vec4 vA(normal.x, normal.y, normal.z, 1.0f);
    Vec3 result;
    result.x = dot4(sh.sh[0], vA);
    result.y = dot4(sh.sh[1], vA);
    result.z = dot4(sh.sh[2], vA);

    const Vec4 vB(normal.x * normal.y, normal.y * normal.z, normal.z * normal.z,
                  normal.z * normal.x);
    result.x += dot4(sh.sh[3], vB);
    result.y += dot4(sh.sh[4], vB);
    result.z += dot4(sh.sh[5], vB);

    const float vC = normal.x * normal.x - normal.y * normal.y;
    result.x += sh.sh[6].x * vC;
    result.y += sh.sh[6].y * vC;
    result.z += sh.sh[6].z * vC;
    return Vec3(std::max(result.x, 0.0f), std::max(result.y, 0.0f),
                std::max(result.z, 0.0f));
}

std::size_t updateBlendProbeEntities(entt::registry& registry, const ProbeSet& set,
                                     std::string* error) {
    if (set.probes.empty()) {
        return 0;
    }

    std::size_t updated = 0;
    auto view = registry.view<ecs::BlendProbeTag, ecs::LocalToWorld,
                              ecs::BuiltinMaterialPropertyUnity_SHCoefficients>();
    for (const entt::entity entity : view) {
        const ecs::LocalToWorld& transform = view.get<ecs::LocalToWorld>(entity);
        const Vec3 position(transform.value.values[12], transform.value.values[13],
                            transform.value.values[14]);
        ecs::SHCoefficients coefficients;
        if (!interpolateProbeSH(set, position, coefficients, error)) {
            return updated;
        }
        ecs::BuiltinMaterialPropertyUnity_SHCoefficients& component =
            view.get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity);
        if (component.value != coefficients) {
            registry.patch<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
                entity, [&coefficients](ecs::BuiltinMaterialPropertyUnity_SHCoefficients& value) {
                    value.value = coefficients;
                });
            ++updated;
        }
    }
    return updated;
}

} // namespace hbg::ecs_lighting
