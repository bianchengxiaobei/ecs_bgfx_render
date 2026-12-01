#include "ecs_asset/ecs_render_scene.h"

#include "ecs/components.h"
#include "ecs_asset/scene_streaming.h"
#include "ecs_lighting/lightmap.h"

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
    m_meshViewIds.clear();
    m_nextMeshViewId = 1;
    m_imageHandles.clear();
    m_materialHandles.clear();
    m_imageSceneIndex.clear();
    m_materialSceneIndex.clear();
    m_scannedImages = 0;
    m_scannedMaterials = 0;
    m_scene.sourcePath = templateScene != nullptr ? templateScene->sourcePath : "ecs";

    if (!syncAssets(assets)) {
        return false;
    }

    if (templateScene != nullptr) {
        m_scene.cameras = templateScene->cameras;
        m_scene.lights = templateScene->lights;
        m_scene.lightmaps = templateScene->lightmaps;
        m_scene.lightmapSets = templateScene->lightmapSets;
        m_scene.lightmapRevision = templateScene->lightmapRevision;
    }

    return true;
}

bool EcsRenderSceneBridge::setLightmaps(const asset::LightmapSet& lightmaps,
                                        const std::uint64_t revision, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (!ecs_lighting::validateLightmapSet(lightmaps, error)) {
        return false;
    }
    std::vector<asset::LightmapSet> sets;
    if (!lightmaps.colors.empty()) {
        sets.push_back(lightmaps);
    }
    return setLightmapSets(sets, revision, error);
}

bool EcsRenderSceneBridge::setLightmapSets(const std::vector<asset::LightmapSet>& lightmaps,
                                           const std::uint64_t revision, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    for (const asset::LightmapSet& set : lightmaps) {
        if (!ecs_lighting::validateLightmapSet(set, error)) {
            return false;
        }
    }
    if (m_scene.lightmapRevision == revision) {
        return true;
    }
    m_scene.lightmaps = {};
    m_scene.lightmapSets = lightmaps;
    m_scene.lightmapRevision = revision;
    return true;
}

bool EcsRenderSceneBridge::syncLightmaps(const SceneStreamer& streamer, std::string* error) {
    return setLightmapSets(streamer.lightmapSets(), streamer.lightmapRevision(), error);
}

bool EcsRenderSceneBridge::syncAssets(const AssetRegistry& assets) {
    bool changed = assets.imageCount() != m_scannedImages ||
                   assets.materialCount() != m_scannedMaterials;
    if (!changed) {
        for (const TextureHandle handle : m_imageHandles) {
            if (assets.imageRefCount(handle) == 0) {
                changed = true;
                break;
            }
        }
    }
    if (!changed) {
        for (const MaterialHandle handle : m_materialHandles) {
            if (assets.materialRefCount(handle) == 0) {
                changed = true;
                break;
            }
        }
    }
    if (!changed) {
        for (std::size_t index = 0; index < assets.imageCount(); ++index) {
            if (assets.imageRefCount(TextureHandle{static_cast<std::uint32_t>(index)}) == 0) {
                continue;
            }
            if (index >= m_imageSceneIndex.size() || m_imageSceneIndex[index] == UINT32_MAX) {
                changed = true;
                break;
            }
        }
    }
    if (!changed) {
        for (std::size_t index = 0; index < assets.materialCount(); ++index) {
            if (assets.materialRefCount(MaterialHandle{static_cast<std::uint32_t>(index)}) == 0) {
                continue;
            }
            if (index >= m_materialSceneIndex.size() ||
                m_materialSceneIndex[index] == UINT32_MAX) {
                changed = true;
                break;
            }
        }
    }
    if (!changed) {
        return true;
    }
    rebuildAssets(assets);
    return true;
}

void EcsRenderSceneBridge::rebuildAssets(const AssetRegistry& assets) {
    m_scene.images.clear();
    m_scene.imageIds.clear();
    m_imageHandles.clear();
    m_imageSceneIndex.assign(assets.imageCount(), UINT32_MAX);
    m_scene.images.reserve(assets.imageCount());
    m_scene.imageIds.reserve(assets.imageCount());
    for (std::size_t index = 0; index < assets.imageCount(); ++index) {
        const TextureHandle handle{static_cast<std::uint32_t>(index)};
        if (assets.imageRefCount(handle) == 0) {
            continue;
        }
        m_imageSceneIndex[index] = static_cast<std::uint32_t>(m_scene.images.size());
        m_scene.images.push_back(assets.image(handle));
        m_scene.imageIds.push_back(assets.imageAssetId(handle));
        m_imageHandles.push_back(handle);
    }

    const auto remapImage = [&](asset::TextureRef& reference) {
        if (!reference.valid()) {
            return;
        }
        const std::size_t index = static_cast<std::size_t>(reference.imageIndex);
        reference.imageIndex =
            index < m_imageSceneIndex.size() && m_imageSceneIndex[index] != UINT32_MAX
                ? static_cast<int>(m_imageSceneIndex[index])
                : -1;
    };

    m_scene.materials.clear();
    m_scene.materialIds.clear();
    m_materialHandles.clear();
    m_materialSceneIndex.assign(assets.materialCount(), UINT32_MAX);
    m_scene.materials.reserve(assets.materialCount());
    m_scene.materialIds.reserve(assets.materialCount());
    for (std::size_t index = 0; index < assets.materialCount(); ++index) {
        const MaterialHandle handle{static_cast<std::uint32_t>(index)};
        if (assets.materialRefCount(handle) == 0) {
            continue;
        }
        asset::Material material = assets.material(handle);
        remapImage(material.baseColorTexture);
        remapImage(material.metallicRoughnessTexture);
        remapImage(material.normalTexture);
        remapImage(material.occlusionTexture);
        remapImage(material.emissiveTexture);
        m_materialSceneIndex[index] = static_cast<std::uint32_t>(m_scene.materials.size());
        m_scene.materials.push_back(std::move(material));
        m_scene.materialIds.push_back(assets.materialAssetId(handle));
        m_materialHandles.push_back(handle);
    }

    m_scene.meshes.clear();
    m_scene.meshIds.clear();
    m_meshViews.clear();
    m_scannedImages = assets.imageCount();
    m_scannedMaterials = assets.materialCount();
    ++m_scene.assetRevision;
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

    if (!assets.isMeshRegistered(MeshHandle{meshIndex})) {
        setError(error, "render entity references an unknown mesh");
        return UINT32_MAX;
    }
    if (materialIndex >= assets.materialCount() ||
        materialIndex >= m_materialSceneIndex.size() ||
        m_materialSceneIndex[materialIndex] == UINT32_MAX) {
        setError(error, "render entity references an unknown or released material");
        return UINT32_MAX;
    }
    const std::uint32_t sceneMaterialIndex = m_materialSceneIndex[materialIndex];

    const asset::Mesh& source = assets.mesh(MeshHandle{meshIndex});
    if (source.indices.empty()) {
        setError(error, "render entity references a mesh without indices");
        return UINT32_MAX;
    }

    asset::Mesh view = source;
    if (!view.hasUv1) {
        view.generateLightmapUVs();
    }
    view.name = source.name + ".ecs";
    view.submeshes.clear();
    if (source.submeshes.empty()) {
        if (submesh != 0) {
            setError(error, "render entity references an unknown submesh");
            return UINT32_MAX;
        }
        asset::SubMesh defaultSubmesh;
        defaultSubmesh.indexCount = static_cast<std::uint32_t>(source.indices.size());
        defaultSubmesh.materialIndex = sceneMaterialIndex;
        defaultSubmesh.bounds = source.bounds;
        view.submeshes.push_back(defaultSubmesh);
    } else {
        if (submesh < 0 || static_cast<std::size_t>(submesh) >= source.submeshes.size()) {
            setError(error, "render entity references an unknown submesh");
            return UINT32_MAX;
        }
        asset::SubMesh selected = source.submeshes[static_cast<std::size_t>(submesh)];
        selected.materialIndex = sceneMaterialIndex;
        view.submeshes.push_back(selected);
    }

    const auto idIt = m_meshViewIds.find(key);
    const std::uint64_t viewId =
        idIt != m_meshViewIds.end() ? idIt->second : m_nextMeshViewId++;
    if (idIt == m_meshViewIds.end()) {
        m_meshViewIds.emplace(key, viewId);
    }
    const std::uint32_t viewIndex = static_cast<std::uint32_t>(m_scene.meshes.size());
    m_scene.meshes.push_back(std::move(view));
    m_scene.meshIds.push_back(viewId);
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
    if (!syncAssets(assets)) {
        return false;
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
        if (skinHandle != UINT32_MAX && assets.isSkinRegistered(SkinHandle{skinHandle})) {
            object.skin = assets.skin(SkinHandle{skinHandle});
        }
        m_scene.objects.push_back(std::move(object));
    }

    m_scene.recomputeBounds();
    return true;
}

} // namespace hbg::ecs_asset

