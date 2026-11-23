#include "ecs_asset/ecs_render_scene.h"

#include "ecs/components.h"

#include <utility>

namespace hbg::ecs_asset {
namespace {

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

} // namespace

bool EcsRenderSceneBridge::init(const AssetRegistry& assets, const render::RenderScene* templateScene,
                                std::string* error) {
    if (error != nullptr) {
        error->clear();
    }

    m_scene = {};
    m_meshViews.clear();
    m_scene.sourcePath = templateScene != nullptr ? templateScene->sourcePath : "ecs";

    m_scene.images.reserve(assets.imageCount());
    for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(assets.imageCount()); ++index) {
        m_scene.images.push_back(assets.image(TextureHandle{index}));
    }

    m_scene.materials.reserve(assets.materialCount());
    for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(assets.materialCount());
         ++index) {
        m_scene.materials.push_back(assets.material(MaterialHandle{index}));
    }

    if (templateScene != nullptr) {
        m_scene.cameras = templateScene->cameras;
        m_scene.lights = templateScene->lights;
        m_scene.lightmaps = templateScene->lightmaps;
    }

    return true;
}

std::uint32_t EcsRenderSceneBridge::ensureMeshView(const AssetRegistry& assets,
                                                    std::uint32_t meshIndex,
                                                    std::uint32_t materialIndex,
                                                    std::int32_t submesh, std::string* error) {
    const MeshViewKey key{meshIndex, materialIndex, submesh};
    const auto existing = m_meshViews.find(key);
    if (existing != m_meshViews.end()) {
        return existing->second;
    }

    if (meshIndex >= assets.meshCount()) {
        setError(error, "render entity references an unknown mesh");
        return UINT32_MAX;
    }
    if (materialIndex >= assets.materialCount()) {
        setError(error, "render entity references an unknown material");
        return UINT32_MAX;
    }

    const asset::Mesh& source = assets.mesh(MeshHandle{meshIndex});
    if (source.indices.empty()) {
        setError(error, "render entity references a mesh without indices");
        return UINT32_MAX;
    }

    asset::Mesh view = source;
    view.name = source.name + ".ecs";
    view.submeshes.clear();
    if (source.submeshes.empty()) {
        if (submesh != 0) {
            setError(error, "render entity references an unknown submesh");
            return UINT32_MAX;
        }
        asset::SubMesh defaultSubmesh;
        defaultSubmesh.indexCount = static_cast<std::uint32_t>(source.indices.size());
        defaultSubmesh.materialIndex = materialIndex;
        defaultSubmesh.bounds = source.bounds;
        view.submeshes.push_back(defaultSubmesh);
    } else {
        if (submesh < 0 || static_cast<std::size_t>(submesh) >= source.submeshes.size()) {
            setError(error, "render entity references an unknown submesh");
            return UINT32_MAX;
        }
        asset::SubMesh selected = source.submeshes[static_cast<std::size_t>(submesh)];
        selected.materialIndex = materialIndex;
        view.submeshes.push_back(selected);
    }

    const std::uint32_t viewIndex = static_cast<std::uint32_t>(m_scene.meshes.size());
    m_scene.meshes.push_back(std::move(view));
    m_meshViews.emplace(key, viewIndex);
    return viewIndex;
}

std::uint32_t EcsRenderSceneBridge::findMeshView(const std::uint32_t meshIndex,
                                                 const std::uint32_t materialIndex,
                                                 const std::int32_t submesh) const {
    const auto it = m_meshViews.find(MeshViewKey{meshIndex, materialIndex, submesh});
    return it == m_meshViews.end() ? UINT32_MAX : it->second;
}

bool EcsRenderSceneBridge::sync(const AssetRegistry& assets,
                                const ecs_render::RenderWorld& renderWorld, std::string* error,
                                const bool includeObjects) {
    if (error != nullptr) {
        error->clear();
    }

    m_scene.objects.clear();
    if (includeObjects) {
        m_scene.objects.reserve(renderWorld.liveCount());
    }

    for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
        if (!renderWorld.validSlot(slot)) {
            continue;
        }

        const ecs::MaterialMeshInfo& info = renderWorld.materialMeshInfo()[slot];
        const std::int32_t meshIndex = info.meshArrayIndex();
        const std::int32_t materialIndex = info.materialArrayIndex();
        if (meshIndex < 0 || materialIndex < 0) {
            return setError(error, "render entity has invalid mesh or material indices");
        }

        const std::uint32_t meshView = ensureMeshView(
            assets, static_cast<std::uint32_t>(meshIndex), static_cast<std::uint32_t>(materialIndex),
            static_cast<std::int32_t>(info.submesh), error);
        if (meshView == UINT32_MAX) {
            return false;
        }
        if (!includeObjects) {
            continue;
        }

        render::RenderObject object;
        object.meshIndex = meshView;
        const ecs::RenderFilterSettings& filter = renderWorld.filterSettings()[slot];
        object.world = renderWorld.localToWorld()[slot];
        object.prevWorld = filter.motionMode == ecs::MotionVectorGenerationMode::ForceNoMotion
                               ? object.world
                               : renderWorld.previousLocalToWorld()[slot];
        object.worldBounds = renderWorld.worldBounds()[slot];
        object.lightLayerMask = static_cast<std::uint16_t>(filter.renderingLayerMask & 0xffffu);
        object.shadowCastingMode = static_cast<render::ShadowCastingMode>(filter.shadowCastingMode);
        object.motionMode = static_cast<render::MotionVectorGenerationMode>(filter.motionMode);
        object.receiveShadows = filter.receiveShadows;
        object.staticShadowCaster = filter.staticShadowCaster;
        const std::uint32_t skinHandle = renderWorld.skinHandles()[slot];
        if (skinHandle != UINT32_MAX && skinHandle < assets.skinCount()) {
            object.skin = assets.skin(SkinHandle{skinHandle});
        }
        m_scene.objects.push_back(std::move(object));
    }

    m_scene.recomputeBounds();
    return true;
}

} // namespace hbg::ecs_asset

