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

ecs::SHCoefficients makeConstantSH(Vec3 color);

ecs::SHCoefficients packUnitySHCoefficients(
    const std::array<std::array<float, 9>, 3>& coefficients,
    Vec4 occlusion = Vec4(1.0f, 1.0f, 1.0f, 1.0f));

bool validateProbeSet(const ProbeSet& set, std::string* error = nullptr);

bool interpolateProbeSH(const ProbeSet& set, Vec3 position, ecs::SHCoefficients& sh,
                        std::string* error = nullptr);

Vec3 evaluateSH9(const ecs::SHCoefficients& sh, Vec3 normal);

std::size_t updateBlendProbeEntities(entt::registry& registry, const ProbeSet& set,
                                     std::string* error = nullptr);

} // namespace hbg::ecs_lighting
