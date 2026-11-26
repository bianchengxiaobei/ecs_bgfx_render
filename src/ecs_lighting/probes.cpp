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

struct AxisSample {
    std::uint32_t base = 0;
    std::uint32_t next = 0;
    float fraction = 0.0f;
};

AxisSample sampleAxis(const float position, const float min, const float max,
                      const std::uint32_t count) {
    if (count <= 1) {
        return {};
    }
    const float range = max - min;
    const float normalized = range > 0.0f ? (position - min) / range : 0.0f;
    const float scaled = std::clamp(normalized, 0.0f, 1.0f) *
                         static_cast<float>(count - 1);
    const auto base = static_cast<std::uint32_t>(
        std::min(scaled, static_cast<float>(count - 1)));
    return {base, std::min(base + 1, count - 1), scaled - static_cast<float>(base)};
}

void addScaledSH(ecs::SHCoefficients& destination, const ecs::SHCoefficients& source,
                 const float weight) {
    for (std::size_t coefficient = 0; coefficient < destination.sh.size(); ++coefficient) {
        const Vec4& value = source.sh[coefficient];
        Vec4& result = destination.sh[coefficient];
        result.x += value.x * weight;
        result.y += value.y * weight;
        result.z += value.z * weight;
        result.w += value.w * weight;
    }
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

bool validateLightProbeVolume(const LightProbeVolume& volume, std::string* error) {
    if (volume.name.empty()) {
        return setError(error, "light probe volume requires a name");
    }
    if (!finiteVec3(volume.min) || !finiteVec3(volume.max)) {
        return setError(error, "light probe volume '" + volume.name +
                                   "' bounds must be finite");
    }
    if (volume.max.x <= volume.min.x || volume.max.y <= volume.min.y ||
        volume.max.z <= volume.min.z) {
        return setError(error, "light probe volume '" + volume.name +
                                   "' max must be greater than min on every axis");
    }
    if (volume.resolution[0] == 0 || volume.resolution[1] == 0 ||
        volume.resolution[2] == 0) {
        return setError(error, "light probe volume '" + volume.name +
                                   "' resolution must be non-zero");
    }

    const std::uint64_t expected =
        static_cast<std::uint64_t>(volume.resolution[0]) * volume.resolution[1] *
        volume.resolution[2];
    if (expected != volume.sh.size()) {
        return setError(error, "light probe volume '" + volume.name + "' requires " +
                                   std::to_string(expected) + " SH entries but has " +
                                   std::to_string(volume.sh.size()));
    }
    for (std::size_t index = 0; index < volume.sh.size(); ++index) {
        for (const Vec4& coefficient : volume.sh[index].sh) {
            if (!finiteVec4(coefficient)) {
                return setError(error, "light probe volume '" + volume.name +
                                           "' SH " + std::to_string(index) +
                                           " must be finite");
            }
        }
    }
    return true;
}

bool sampleLightProbeVolumeSH(const LightProbeVolume& volume, const Vec3 position,
                              ecs::SHCoefficients& sh, std::string* error) {
    if (volume.resolution[0] == 0 || volume.resolution[1] == 0 ||
        volume.resolution[2] == 0 || volume.sh.size() != volume.probeCount()) {
        return setError(error, "light probe volume '" + volume.name +
                                   "' has an invalid resolution or SH count");
    }

    const AxisSample x = sampleAxis(position.x, volume.min.x, volume.max.x,
                                    volume.resolution[0]);
    const AxisSample y = sampleAxis(position.y, volume.min.y, volume.max.y,
                                    volume.resolution[1]);
    const AxisSample z = sampleAxis(position.z, volume.min.z, volume.max.z,
                                    volume.resolution[2]);
    const auto probeIndex = [&volume](const std::uint32_t px, const std::uint32_t py,
                                      const std::uint32_t pz) {
        return (static_cast<std::size_t>(pz) * volume.resolution[1] + py) *
                   volume.resolution[0] +
               px;
    };

    ecs::SHCoefficients result;
    for (std::uint32_t corner = 0; corner < 8; ++corner) {
        const bool useX1 = (corner & 1u) != 0;
        const bool useY1 = (corner & 2u) != 0;
        const bool useZ1 = (corner & 4u) != 0;
        const float weight = (useX1 ? x.fraction : 1.0f - x.fraction) *
                             (useY1 ? y.fraction : 1.0f - y.fraction) *
                             (useZ1 ? z.fraction : 1.0f - z.fraction);
        if (weight <= 0.0f) {
            continue;
        }
        const std::size_t index = probeIndex(useX1 ? x.next : x.base,
                                             useY1 ? y.next : y.base,
                                             useZ1 ? z.next : z.base);
        addScaledSH(result, volume.sh[index], weight);
    }
    sh = result;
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

std::size_t updateProxyVolumeProbeEntities(
    entt::registry& registry, const std::vector<LightProbeVolume>& volumes,
    std::string* error) {
    if (volumes.empty()) {
        return 0;
    }
    for (const LightProbeVolume& volume : volumes) {
        if (!validateLightProbeVolume(volume, error)) {
            return 0;
        }
    }

    std::size_t updated = 0;
    auto view = registry.view<ecs::ProxyVolumeProbeTag, ecs::LocalToWorld,
                              ecs::BuiltinMaterialPropertyUnity_SHCoefficients>();
    for (const entt::entity entity : view) {
        const ecs::ProxyVolumeProbeTag& tag = view.get<ecs::ProxyVolumeProbeTag>(entity);
        if (tag.volumeIndex >= volumes.size()) {
            setError(error, "proxy volume probe references an unknown volume");
            return updated;
        }
        const ecs::LocalToWorld& transform = view.get<ecs::LocalToWorld>(entity);
        const Vec3 position(transform.value.values[12], transform.value.values[13],
                            transform.value.values[14]);
        ecs::SHCoefficients coefficients;
        if (!sampleLightProbeVolumeSH(volumes[tag.volumeIndex], position, coefficients, error)) {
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
