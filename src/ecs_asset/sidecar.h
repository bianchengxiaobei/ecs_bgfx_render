#pragma once

#include "asset/lightmap.h"
#include "ecs/components.h"
#include "ecs_lighting/probes.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hbg::ecs_asset {

struct InstanceGroup {
    std::string name;
    std::string mesh;
    std::string material;
    std::int32_t submesh = 0;
    std::uint32_t count = 0;
    std::filesystem::path transforms;
    bool isStatic = false;
    std::string lodGroup;
    ecs::RenderFilterSettings filter{};
    bool hasLightmap = false;
    std::uint32_t lightmapIndex = 0;
    Vec4 lightmapST{1.0f, 1.0f, 0.0f, 0.0f};
    ecs_lighting::ProbeUsage probeUsage = ecs_lighting::ProbeUsage::Off;
    bool hasCustomSH = false;
    ecs::SHCoefficients customSH{};
};

struct LODLevel {
    std::string mesh;
    float screenRelativeHeight = 0.0f;
};

struct LODGroup {
    std::string name;
    std::vector<LODLevel> levels;
};

struct EcsSidecar {
    std::vector<InstanceGroup> instanceGroups;
    std::vector<LODGroup> lodGroups;
    std::vector<asset::LightmapSource> lightmaps;
    ecs_lighting::ProbeSet probes;
};

bool loadEcsSidecar(const std::filesystem::path& path, EcsSidecar& sidecar,
                    std::string* error = nullptr);

} // namespace hbg::ecs_asset
