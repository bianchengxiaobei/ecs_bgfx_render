#pragma once

#include "ecs_asset/asset_registry.h"
#include "ecs_lighting/apv.h"
#include "ecs_render/render_world.h"
#include "render/scene/render_scene.h"

#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace hbg::ecs_asset {

class SceneStreamer;

class EcsRenderSceneBridge {
  public:
    bool init(const AssetRegistry& assets, const render::RenderScene* templateScene = nullptr,
              std::string* error = nullptr);
    bool sync(const AssetRegistry& assets, const ecs_render::RenderWorld& renderWorld,
              std::string* error = nullptr, bool includeObjects = true);
    bool setLightmaps(const asset::LightmapSet& lightmaps, std::uint64_t revision,
                      std::string* error = nullptr);
    bool setLightmapSets(const std::vector<asset::LightmapSet>& lightmaps,
                         std::uint64_t revision, std::string* error = nullptr);
    bool syncLightmaps(const SceneStreamer& streamer, std::string* error = nullptr);
    bool setApvVolumes(const std::vector<ecs_lighting::ApvVolume>& volumes,
                       std::uint64_t revision, std::string* error = nullptr);
    bool setApvStreamingVolumes(const ecs_lighting::ApvCellStreamer& streamer,
                                std::uint64_t revision, std::string* error = nullptr);

    render::RenderScene& scene() { return m_scene; }
    const render::RenderScene& scene() const { return m_scene; }
    std::uint32_t findMeshView(std::uint32_t meshIndex, std::uint32_t materialIndex,
                               std::int32_t submesh) const;

  private:
    using MeshViewKey = std::tuple<std::uint32_t, std::uint32_t, std::int32_t>;

    bool syncAssets(const AssetRegistry& assets);
    void rebuildAssets(const AssetRegistry& assets);
    std::uint32_t ensureMeshView(const AssetRegistry& assets, std::uint32_t meshIndex,
                                 std::uint32_t materialIndex, std::int32_t submesh,
                                 std::string* error);

    render::RenderScene m_scene;
    std::map<MeshViewKey, std::uint32_t> m_meshViews;
    std::map<MeshViewKey, std::uint64_t> m_meshViewIds;
    std::uint64_t m_nextMeshViewId = 1;
    std::vector<TextureHandle> m_imageHandles;
    std::vector<MaterialHandle> m_materialHandles;
    std::vector<std::uint32_t> m_imageSceneIndex;
    std::vector<std::uint32_t> m_materialSceneIndex;
    std::size_t m_scannedImages = 0;
    std::size_t m_scannedMaterials = 0;
};

} // namespace hbg::ecs_asset
