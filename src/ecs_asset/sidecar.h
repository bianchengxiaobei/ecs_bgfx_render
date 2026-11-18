#pragma once

#include "ecs/components.h"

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
};

bool loadEcsSidecar(const std::filesystem::path& path, EcsSidecar& sidecar,
                    std::string* error = nullptr);

} // namespace hbg::ecs_asset
