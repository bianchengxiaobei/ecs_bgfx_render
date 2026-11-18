#pragma once

#include "ecs_asset/asset_registry.h"
#include "ecs_render/render_world.h"
#include "render/scene/render_scene.h"

#include <cstdint>
#include <map>
#include <string>
#include <tuple>

namespace hbg::ecs_asset {

class EcsRenderSceneBridge {
  public:
    bool init(const AssetRegistry& assets, const render::RenderScene* templateScene = nullptr,
              std::string* error = nullptr);
    bool sync(const AssetRegistry& assets, const ecs_render::RenderWorld& renderWorld,
              std::string* error = nullptr, bool includeObjects = true);

    render::RenderScene& scene() { return m_scene; }
    const render::RenderScene& scene() const { return m_scene; }
    std::uint32_t findMeshView(std::uint32_t meshIndex, std::uint32_t materialIndex,
                               std::int32_t submesh) const;

  private:
    using MeshViewKey = std::tuple<std::uint32_t, std::uint32_t, std::int32_t>;

    std::uint32_t ensureMeshView(const AssetRegistry& assets, std::uint32_t meshIndex,
                                 std::uint32_t materialIndex, std::int32_t submesh,
                                 std::string* error);

    render::RenderScene m_scene;
    std::map<MeshViewKey, std::uint32_t> m_meshViews;
};

} // namespace hbg::ecs_asset
