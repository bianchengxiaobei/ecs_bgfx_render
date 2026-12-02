#pragma once

#include "ecs/components.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <entt/entt.hpp>

namespace hbg::ecs_lighting {

enum class ProbeUsage : std::uint8_t {
    Off = 0,
    Ambient = 1,
    Custom = 2,
    Blend = 3,
    ProxyVolume = 4,
    AdaptiveProbeVolume = 5,
};

struct ProbeSample {
    Vec3 position{};
    ecs::SHCoefficients sh{};
};

struct ProbeSet {
    std::vector<ProbeSample> probes;
    std::vector<std::array<std::uint32_t, 4>> tetrahedra;

    bool valid() const noexcept { return !probes.empty(); }
};

struct LightProbeVolume {
    std::string name;
    Vec3 min{};
    Vec3 max{};
    std::array<std::uint32_t, 3> resolution{1, 1, 1};
    std::vector<ecs::SHCoefficients> sh;

    std::size_t probeCount() const noexcept {
        return static_cast<std::size_t>(resolution[0]) * resolution[1] * resolution[2];
    }
};

ecs::SHCoefficients makeConstantSH(Vec3 color);

ecs::SHCoefficients packUnitySHCoefficients(
    const std::array<std::array<float, 9>, 3>& coefficients,
    Vec4 occlusion = Vec4(1.0f, 1.0f, 1.0f, 1.0f));

bool validateProbeSet(const ProbeSet& set, std::string* error = nullptr);

bool interpolateProbeSH(const ProbeSet& set, Vec3 position, ecs::SHCoefficients& sh,
                        std::string* error = nullptr);

bool validateLightProbeVolume(const LightProbeVolume& volume,
                              std::string* error = nullptr);

bool sampleLightProbeVolumeSH(const LightProbeVolume& volume, Vec3 position,
                              ecs::SHCoefficients& sh, std::string* error = nullptr);

Vec3 evaluateSH9(const ecs::SHCoefficients& sh, Vec3 normal);

std::size_t updateBlendProbeEntities(entt::registry& registry, const ProbeSet& set,
                                     std::string* error = nullptr);

std::size_t updateProxyVolumeProbeEntities(
    entt::registry& registry, const std::vector<LightProbeVolume>& volumes,
    std::string* error = nullptr);

} // namespace hbg::ecs_lighting
