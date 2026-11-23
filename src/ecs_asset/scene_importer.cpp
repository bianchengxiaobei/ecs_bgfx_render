#include "ecs_asset/scene_importer.h"

#include "core/bounds.h"
#include "ecs/components.h"
#include "ecs/systems/frozen.h"
#include "ecs_lighting/lightmap.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace hbg::ecs_asset {
namespace {

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

bool validateTextureRef(const asset::TextureRef& ref, std::size_t imageCount,
                        const std::string& materialName, std::string* error) {
    if (ref.imageIndex < 0) {
        return true;
    }
    if (static_cast<std::size_t>(ref.imageIndex) >= imageCount) {
        return setError(error, "material '" + materialName + "' references an unknown image");
    }
    return true;
}

bool validateMaterialTextures(const render::RenderScene& scene, std::string* error) {
    for (const asset::Material& material : scene.materials) {
        if (!validateTextureRef(material.baseColorTexture, scene.images.size(), material.name, error) ||
            !validateTextureRef(material.metallicRoughnessTexture, scene.images.size(), material.name, error) ||
            !validateTextureRef(material.normalTexture, scene.images.size(), material.name, error) ||
            !validateTextureRef(material.occlusionTexture, scene.images.size(), material.name, error) ||
            !validateTextureRef(material.emissiveTexture, scene.images.size(), material.name, error)) {
            return false;
        }
    }
    return true;
}

bool validateSceneObjects(const render::RenderScene& scene, std::string* error) {
    if (scene.meshes.empty()) {
        return setError(error, "scene has no meshes");
    }
    if (scene.materials.empty()) {
        return setError(error, "scene has no materials");
    }

    for (std::size_t objectIndex = 0; objectIndex < scene.objects.size(); ++objectIndex) {
        const render::RenderObject& object = scene.objects[objectIndex];
        if (object.meshIndex >= scene.meshes.size()) {
            return setError(error, "render object '" + object.name + "' references an unknown mesh");
        }
        const asset::Mesh& mesh = scene.meshes[object.meshIndex];
        if (mesh.submeshes.empty()) {
            return setError(error, "render object '" + object.name + "' has a mesh without submeshes");
        }
        if (mesh.submeshes.size() > 128) {
            return setError(error, "render object '" + object.name + "' has more than 128 submeshes");
        }
        for (const asset::SubMesh& submesh : mesh.submeshes) {
            if (submesh.materialIndex >= scene.materials.size()) {
                return setError(error, "render object '" + object.name +
                                           "' references an unknown material");
            }
        }
    }
    return true;
}

std::string meshName(const asset::Mesh& mesh, std::size_t index) {
    return mesh.name.empty() ? "Mesh" + std::to_string(index) : mesh.name;
}

std::string materialName(const asset::Material& material, std::size_t index) {
    return material.name.empty() ? "Material" + std::to_string(index) : material.name;
}

std::string imageName(const asset::ImageAsset& image, std::size_t index) {
    return image.name.empty() ? "Image" + std::to_string(index) : image.name;
}

void reserveStorage(entt::registry& registry, std::size_t count) {
    if (count == 0) {
        return;
    }
    registry.storage<ecs::LocalToWorld>().reserve(count);
    registry.storage<ecs::RenderBounds>().reserve(count);
    registry.storage<ecs::WorldRenderBounds>().reserve(count);
    registry.storage<ecs::MaterialMeshInfo>().reserve(count);
    registry.storage<ecs::RenderFilterSettings>().reserve(count);
}

} // namespace

bool importInstanceGroup(ecs::World& world, const AssetRegistry& assets,
                         const InstanceGroup& group, const InstanceBlob& blob,
                         std::string* error, const ecs_lighting::ProbeSet* probes,
                         std::vector<entt::entity>* importedEntities) {
    if (group.probeUsage == ecs_lighting::ProbeUsage::Custom && !group.hasCustomSH) {
        return setError(error, "custom probe instance group requires sh");
    }
    const MeshHandle meshHandle = assets.findMesh(group.mesh);
    if (!meshHandle.valid()) {
        return setError(error, "instance group references an unknown mesh: " + group.mesh);
    }
    const MaterialHandle materialHandle = assets.findMaterial(group.material);
    if (!materialHandle.valid()) {
        return setError(error, "instance group references an unknown material: " + group.material);
    }
    if (group.count != blob.count) {
        return setError(error, "instance group count does not match the instance blob");
    }
    if (blob.transforms.size() != blob.count) {
        return setError(error, "instance blob has no transforms");
    }

    const asset::Mesh& mesh = assets.mesh(meshHandle);
    if (!mesh.submeshes.empty() &&
        (group.submesh < 0 || static_cast<std::size_t>(group.submesh) >= mesh.submeshes.size())) {
        return setError(error, "instance group references an unknown submesh");
    }
    const ecs::MaterialMeshInfo materialMeshInfo = ecs::MaterialMeshInfo::fromArrayIndices(
        static_cast<std::int32_t>(materialHandle.value),
        static_cast<std::int32_t>(meshHandle.value),
        static_cast<std::int8_t>(group.submesh));

    ecs::RenderFilterSettings filter = group.filter;
    if (group.isStatic) {
        filter.motionMode = ecs::MotionVectorGenerationMode::Camera;
    }

    entt::registry& registry = world.registry();
    reserveStorage(registry, blob.count);
    for (std::uint32_t index = 0; index < blob.count; ++index) {
        const entt::entity entity = world.create();
        if (importedEntities != nullptr) {
            importedEntities->push_back(entity);
        }

        ecs::LocalToWorld localToWorld;
        localToWorld.value = blob.transforms[index];
        registry.emplace<ecs::LocalToWorld>(entity, localToWorld);
        registry.emplace<ecs::WorldRenderBounds>(
            entity, ecs::WorldRenderBounds{transformBounds(localToWorld.value, mesh.bounds)});
        registry.emplace<ecs::RenderBounds>(entity, ecs::RenderBounds{mesh.bounds});
        registry.emplace<ecs::MaterialMeshInfo>(entity, materialMeshInfo);
        registry.emplace<ecs::RenderFilterSettings>(entity, filter);
        if (mesh.hasMorphTargets()) {
            ecs::BlendShapeWeights weights;
            weights.count = static_cast<std::uint32_t>(
                std::min<std::size_t>(mesh.morphTargets.size(), weights.values.size()));
            for (std::uint32_t weightIndex = 0; weightIndex < weights.count; ++weightIndex) {
                weights.values[weightIndex] = weightIndex < mesh.morphWeights.size()
                                                  ? mesh.morphWeights[weightIndex]
                                                  : 0.0f;
            }
            registry.emplace<ecs::BlendShapeWeights>(entity, weights);
        }

        if (group.hasLightmap) {
            registry.emplace<ecs::BuiltinMaterialPropertyUnity_LightmapST>(
                entity, ecs::BuiltinMaterialPropertyUnity_LightmapST{group.lightmapST});
            registry.emplace<ecs::BuiltinMaterialPropertyUnity_LightmapIndex>(
                entity, ecs::BuiltinMaterialPropertyUnity_LightmapIndex{
                            Vec4(static_cast<float>(group.lightmapIndex), 0.0f, 0.0f, 0.0f)});
        }

        switch (group.probeUsage) {
        case ecs_lighting::ProbeUsage::Off:
            break;
        case ecs_lighting::ProbeUsage::Ambient:
            registry.emplace<ecs::AmbientProbeTag>(entity);
            break;
        case ecs_lighting::ProbeUsage::Custom:
            registry.emplace<ecs::CustomProbeTag>(entity);
            registry.emplace<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
                entity, ecs::BuiltinMaterialPropertyUnity_SHCoefficients{group.customSH});
            break;
        case ecs_lighting::ProbeUsage::Blend: {
            registry.emplace<ecs::BlendProbeTag>(entity);
            if (probes != nullptr && !probes->probes.empty()) {
                ecs::SHCoefficients sh;
                const Vec3 position(localToWorld.value.values[12],
                                    localToWorld.value.values[13],
                                    localToWorld.value.values[14]);
                if (!ecs_lighting::interpolateProbeSH(*probes, position, sh, error)) {
                    return false;
                }
                registry.emplace<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
                    entity, ecs::BuiltinMaterialPropertyUnity_SHCoefficients{sh});
            }
            break;
        }
        }

        if (!blob.previousTransforms.empty()) {
            ecs::BuiltinMaterialPropertyUnity_MatrixPreviousM previous;
            previous.value = blob.previousTransforms[index];
            registry.emplace<ecs::BuiltinMaterialPropertyUnity_MatrixPreviousM>(entity, previous);
        }

        if (group.isStatic) {
            registry.emplace<ecs::StaticTag>(entity);
        }
    }

    return true;
}

bool importEcsSidecar(ecs::World& world, const AssetRegistry& assets,
                      const std::filesystem::path& sidecarPath,
                      asset::LightmapSet* lightmaps, EcsSidecarImportStats* stats,
                      std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (stats != nullptr) {
        *stats = {};
    }

    EcsSidecar sidecar;
    if (!loadEcsSidecar(sidecarPath, sidecar, error)) {
        return false;
    }

    asset::LightmapSet loadedLightmaps;
    if (!ecs_lighting::loadLightmapSet(sidecar.lightmaps, sidecarPath.parent_path(),
                                       loadedLightmaps, error)) {
        return false;
    }

    const std::filesystem::path baseDirectory = sidecarPath.parent_path();
    for (const InstanceGroup& group : sidecar.instanceGroups) {
        const std::filesystem::path transformsPath =
            group.transforms.is_absolute() ? group.transforms : baseDirectory / group.transforms;
        InstanceBlob blob;
        if (!loadInstanceBlob(transformsPath, blob, error)) {
            return false;
        }
        if (!importInstanceGroup(world, assets, group, blob, error, &sidecar.probes)) {
            return false;
        }
        if (stats != nullptr) {
            ++stats->instanceGroups;
            stats->entities += group.count;
        }
    }

    if (stats != nullptr) {
        stats->lightmapLayers = loadedLightmaps.colors.size();
        stats->lightmapDirectionLayers = loadedLightmaps.directions.size();
        stats->lightmapShadowMaskLayers = loadedLightmaps.shadowMasks.size();
        stats->probes = sidecar.probes.probes.size();
    }
    if (lightmaps != nullptr) {
        *lightmaps = std::move(loadedLightmaps);
    }
    return true;
}

SceneAssetImport importSceneAssets(const render::RenderScene& scene, AssetRegistry& assets) {
    SceneAssetImport result;

    if (!validateMaterialTextures(scene, &result.error)) {
        return result;
    }

    result.textures.reserve(scene.images.size());
    for (std::size_t index = 0; index < scene.images.size(); ++index) {
        const std::string name = imageName(scene.images[index], index);
        asset::ImageAsset image = scene.images[index];
        image.name = name;
        result.textures.push_back(assets.addImage(name, std::move(image)));
    }

    result.meshes.reserve(scene.meshes.size());
    for (std::size_t index = 0; index < scene.meshes.size(); ++index) {
        const std::string name = meshName(scene.meshes[index], index);
        asset::Mesh mesh = scene.meshes[index];
        mesh.name = name;
        result.meshes.push_back(assets.addMesh(name, std::move(mesh)));
    }

    result.materials.reserve(scene.materials.size());
    for (std::size_t index = 0; index < scene.materials.size(); ++index) {
        const std::string name = materialName(scene.materials[index], index);
        asset::Material material = scene.materials[index];
        material.name = name;

        const auto remap = [&result](asset::TextureRef& ref) {
            if (ref.imageIndex >= 0) {
                ref.imageIndex = static_cast<int>(
                    result.textures[static_cast<std::size_t>(ref.imageIndex)].value);
            }
        };
        remap(material.baseColorTexture);
        remap(material.metallicRoughnessTexture);
        remap(material.normalTexture);
        remap(material.occlusionTexture);
        remap(material.emissiveTexture);

        result.materials.push_back(assets.addMaterial(name, std::move(material)));
    }

    return result;
}

bool importRenderScene(ecs::World& world, AssetRegistry& assets, const render::RenderScene& scene,
                       const SceneImportOptions& options, SceneImportStats* stats,
                       std::string* error) {
    if (stats != nullptr) {
        *stats = {};
    }
    if (!validateSceneObjects(scene, error)) {
        return false;
    }

    const SceneAssetImport imported = importSceneAssets(scene, assets);
    if (!imported.ok()) {
        return setError(error, imported.error);
    }

    std::vector<SkinHandle> objectSkins(scene.objects.size());
    for (std::size_t objectIndex = 0; objectIndex < scene.objects.size(); ++objectIndex) {
        const render::RenderObject& object = scene.objects[objectIndex];
        if (!object.skin.valid()) {
            continue;
        }
        const std::string name = (object.name.empty() ? "Object" + std::to_string(objectIndex)
                                                       : object.name) +
                                 ".skin";
        objectSkins[objectIndex] = assets.addSkin(name, object.skin);
    }

    std::size_t entityCount = 0;
    for (const render::RenderObject& object : scene.objects) {
        entityCount += scene.meshes[object.meshIndex].submeshes.size();
    }

    entt::registry& registry = world.registry();
    reserveStorage(registry, entityCount);
    for (std::size_t objectIndex = 0; objectIndex < scene.objects.size(); ++objectIndex) {
        const render::RenderObject& object = scene.objects[objectIndex];
        const asset::Mesh& mesh = scene.meshes[object.meshIndex];
        const MeshHandle meshHandle = imported.meshes[object.meshIndex];
        if (stats != nullptr) {
            ++stats->objects;
        }

        for (std::size_t submeshIndex = 0; submeshIndex < mesh.submeshes.size(); ++submeshIndex) {
            const asset::SubMesh& submesh = mesh.submeshes[submeshIndex];
            const MaterialHandle materialHandle = imported.materials[submesh.materialIndex];
            const asset::Material& material = assets.material(materialHandle);

            const entt::entity entity = world.create();
            const ecs::MaterialMeshInfo materialMeshInfo = ecs::MaterialMeshInfo::fromArrayIndices(
                static_cast<std::int32_t>(materialHandle.value),
                static_cast<std::int32_t>(meshHandle.value),
                static_cast<std::int8_t>(submeshIndex));

            ecs::RenderFilterSettings filter;
            filter.renderingLayerMask = object.lightLayerMask;
            filter.motionMode = options.staticScene ? ecs::MotionVectorGenerationMode::Camera
                                                    : ecs::MotionVectorGenerationMode::Object;

            registry.emplace<ecs::LocalToWorld>(entity, ecs::LocalToWorld{object.world});
            registry.emplace<ecs::RenderBounds>(entity, ecs::RenderBounds{mesh.bounds});
            registry.emplace<ecs::WorldRenderBounds>(
                entity, ecs::WorldRenderBounds{transformBounds(object.world, mesh.bounds)});
            registry.emplace<ecs::MaterialMeshInfo>(entity, materialMeshInfo);
            registry.emplace<ecs::RenderFilterSettings>(entity, filter);
            registry.emplace<ecs::WorldToLocalTag>(entity);
            registry.emplace<ecs::PerInstanceCullingTag>(entity);
            if (objectSkins[objectIndex].valid()) {
                registry.emplace<ecs::SkinAssetHandle>(entity,
                                                  ecs::SkinAssetHandle{objectSkins[objectIndex].value});
                if (stats != nullptr) {
                    ++stats->skinnedEntities;
                }
            }
            if (mesh.hasMorphTargets()) {
                ecs::BlendShapeWeights weights;
                weights.count = static_cast<std::uint32_t>(
                    std::min<std::size_t>(mesh.morphTargets.size(), weights.values.size()));
                for (std::uint32_t index = 0; index < weights.count; ++index) {
                    weights.values[index] =
                        index < mesh.morphWeights.size() ? mesh.morphWeights[index] : 0.0f;
                }
                registry.emplace<ecs::BlendShapeWeights>(entity, weights);
                if (stats != nullptr) {
                    ++stats->morphedEntities;
                }
            }

            if (options.staticScene) {
                registry.emplace<ecs::StaticTag>(entity);
            } else {
                ecs::BuiltinMaterialPropertyUnity_MatrixPreviousM previous;
                previous.value = object.prevWorld;
                registry.emplace<ecs::BuiltinMaterialPropertyUnity_MatrixPreviousM>(entity, previous);
            }

            if (material.alphaMode == asset::AlphaMode::Blend) {
                registry.emplace<ecs::DepthSortedTag>(entity);
            }

            if (stats != nullptr) {
                ++stats->entities;
                ++stats->submeshes;
            }
        }
    }

    if (options.freezeStaticScene) {
        ecs::freezeStaticRenderScene(registry, options.frozenTag);
        ecs::freezeStaticLODObjects(registry);
    }

    return true;
}

} // namespace hbg::ecs_asset


