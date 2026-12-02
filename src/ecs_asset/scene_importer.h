#pragma once

#include "ecs/world.h"
#include "ecs_asset/asset_registry.h"
#include "ecs_asset/instance_blob.h"
#include "ecs_asset/sidecar.h"
#include "render/scene/render_scene.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace hbg::ecs_asset {

struct InstanceLOD {
    entt::entity group = entt::null;
    std::int32_t lodMask = 0;
};

bool createLODGroupEntity(ecs::World& world, const LODGroup& group, entt::entity& entity,
                          std::string* error = nullptr);

bool importInstanceGroup(ecs::World& world, const AssetRegistry& assets,
                         const InstanceGroup& group, const InstanceBlob& blob,
                         std::string* error = nullptr,
                         const ecs_lighting::ProbeSet* probes = nullptr,
                         std::vector<entt::entity>* importedEntities = nullptr,
                         const std::vector<ecs_lighting::LightProbeVolume>* probeVolumes =
                             nullptr,
                         const InstanceLOD* lod = nullptr,
                         const std::vector<ecs_lighting::ApvVolume>* apvVolumes = nullptr);

bool importInstanceGroup(ecs::World& world, const AssetRegistry& assets,
                         const InstanceGroup& group, const InstanceBlob& blob,
                         MeshHandle meshHandle, MaterialHandle materialHandle,
                         std::string* error = nullptr,
                         const ecs_lighting::ProbeSet* probes = nullptr,
                         std::vector<entt::entity>* importedEntities = nullptr,
                         const std::vector<ecs_lighting::LightProbeVolume>* probeVolumes =
                             nullptr,
                         const InstanceLOD* lod = nullptr,
                         const std::vector<ecs_lighting::ApvVolume>* apvVolumes = nullptr);

struct EcsSidecarImportStats {
    std::size_t instanceGroups = 0;
    std::size_t entities = 0;
    std::size_t lodGroups = 0;
    std::size_t lightmapLayers = 0;
    std::size_t lightmapDirectionLayers = 0;
    std::size_t lightmapShadowMaskLayers = 0;
    std::size_t probes = 0;
    std::size_t probeVolumes = 0;
    std::size_t probeVolumeProbes = 0;
    std::size_t apvVolumes = 0;
    std::size_t apvCells = 0;
    std::size_t apvBricks = 0;
    std::size_t apvProbes = 0;
};

bool importEcsSidecar(ecs::World& world, const AssetRegistry& assets,
                      const std::filesystem::path& sidecarPath,
                      asset::LightmapSet* lightmaps = nullptr,
                      EcsSidecarImportStats* stats = nullptr,
                      std::string* error = nullptr);

struct SceneAssetImport {
    std::vector<MeshHandle> meshes;
    std::vector<MaterialHandle> materials;
    std::vector<TextureHandle> textures;
    std::string error;

    bool ok() const { return error.empty(); }
};

SceneAssetImport importSceneAssets(const render::RenderScene& scene, AssetRegistry& assets,
                                   std::string_view namePrefix = {});

struct SceneImportOptions {
    bool staticScene = false;
    bool freezeStaticScene = false;
    ecs::FrozenRenderSceneTag frozenTag{};
};

struct SceneImportStats {
    std::size_t objects = 0;
    std::size_t entities = 0;
    std::size_t submeshes = 0;
    std::size_t skinnedEntities = 0;
    std::size_t morphedEntities = 0;
};

bool importRenderScene(ecs::World& world, AssetRegistry& assets, const render::RenderScene& scene,
                       const SceneImportOptions& options, SceneImportStats* stats = nullptr,
                       std::string* error = nullptr);

} // namespace hbg::ecs_asset
