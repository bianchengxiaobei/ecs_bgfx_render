#pragma once

#include "asset/lightmap.h"
#include "ecs/components.h"
#include "ecs_lighting/apv.h"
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
    std::uint32_t lightmapSet = 0;
    Vec4 lightmapST{1.0f, 1.0f, 0.0f, 0.0f};
    ecs_lighting::ProbeUsage probeUsage = ecs_lighting::ProbeUsage::Off;
    bool hasCustomSH = false;
    ecs::SHCoefficients customSH{};
    std::string probeVolume;
};

struct LODLevel {
    std::string mesh;
    std::string material;
    float screenRelativeHeight = 0.0f;
};

struct LODGroup {
    std::string name;
    float size = 1.0f;
    Vec3 referencePoint{};
    std::vector<LODLevel> levels;
};

struct AssetPack {
    std::string name;
    std::filesystem::path gltf;
};

struct EcsSidecar {
    std::vector<InstanceGroup> instanceGroups;
    std::vector<AssetPack> assetPacks;
    std::vector<LODGroup> lodGroups;
    std::vector<asset::LightmapSource> lightmaps;
    ecs_lighting::ProbeSet probes;
    std::vector<ecs_lighting::LightProbeVolume> probeVolumes;
    std::vector<ecs_lighting::ApvVolumeDesc> apvVolumes;
};

bool loadEcsSidecar(const std::filesystem::path& path, EcsSidecar& sidecar,
                    std::string* error = nullptr);

} // namespace hbg::ecs_asset
