#pragma once

#include "ecs/world.h"
#include "ecs_asset/asset_registry.h"
#include "ecs_asset/instance_blob.h"
#include "ecs_asset/sidecar.h"
#include "render/scene/render_scene.h"

#include <cstddef>
#include <string>
#include <vector>

namespace hbg::ecs_asset {

bool importInstanceGroup(ecs::World& world, const AssetRegistry& assets,
                         const InstanceGroup& group, const InstanceBlob& blob,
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
};

struct SceneImportStats {
    std::size_t objects = 0;
    std::size_t entities = 0;
    std::size_t submeshes = 0;
};

bool importRenderScene(ecs::World& world, AssetRegistry& assets, const render::RenderScene& scene,
                       const SceneImportOptions& options, SceneImportStats* stats = nullptr,
                       std::string* error = nullptr);

} // namespace hbg::ecs_asset
