#pragma once

#include "ecs/world.h"
#include "ecs_asset/asset_registry.h"
#include "ecs_asset/instance_blob.h"
#include "ecs_asset/sidecar.h"
#include "render/scene/render_scene.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace hbg::ecs_asset {

bool importInstanceGroup(ecs::World& world, const AssetRegistry& assets,
                         const InstanceGroup& group, const InstanceBlob& blob,
                         std::string* error = nullptr,
                         const ecs_lighting::ProbeSet* probes = nullptr,
                         std::vector<entt::entity>* importedEntities = nullptr);

struct EcsSidecarImportStats {
    std::size_t instanceGroups = 0;
    std::size_t entities = 0;
    std::size_t lightmapLayers = 0;
    std::size_t lightmapDirectionLayers = 0;
    std::size_t lightmapShadowMaskLayers = 0;
    std::size_t probes = 0;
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

SceneAssetImport importSceneAssets(const render::RenderScene& scene, AssetRegistry& assets);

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
