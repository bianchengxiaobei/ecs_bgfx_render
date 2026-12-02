#include "ecs_asset/scene_importer.h"

#include "core/bounds.h"
#include "ecs/components.h"
#include "ecs/systems/frozen.h"
#include "ecs/systems/lod.h"
#include "ecs_lighting/lightmap.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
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

std::string withPrefix(const std::string_view prefix, std::string name) {
    if (prefix.empty()) {
        return name;
    }
    return std::string(prefix) + name;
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

bool createLODGroupEntity(ecs::World& world, const LODGroup& group, entt::entity& entity,
                          std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    entity = entt::null;
    if (group.levels.empty() || group.levels.size() > 8) {
        return setError(error, "LOD group requires between one and eight levels");
    }
    if (!std::isfinite(group.size) || group.size <= 0.0f) {
        return setError(error, "LOD group size must be finite and greater than zero");
    }
    if (!std::isfinite(group.referencePoint.x) || !std::isfinite(group.referencePoint.y) ||
        !std::isfinite(group.referencePoint.z)) {
        return setError(error, "LOD group reference point must be finite");
    }

    const float infinity = std::numeric_limits<float>::infinity();
    ecs::MeshLODGroupComponent component;
    component.lodDistances0 = Vec4(infinity, infinity, infinity, infinity);
    component.lodDistances1 = Vec4(infinity, infinity, infinity, infinity);
    component.localReferencePoint = group.referencePoint;

    for (std::size_t index = 0; index < group.levels.size(); ++index) {
        const LODLevel& level = group.levels[index];
        if (!std::isfinite(level.screenRelativeHeight) || level.screenRelativeHeight <= 0.0f) {
            return setError(
                error,
                "LOD level screenRelativeHeight must be finite and greater than zero");
        }
        if (index > 0 &&
            level.screenRelativeHeight >= group.levels[index - 1].screenRelativeHeight) {
            return setError(error,
                            "LOD level screenRelativeHeight must decrease with each level");
        }
        const float distance = group.size / level.screenRelativeHeight;
        if (!std::isfinite(distance)) {
            return setError(error, "LOD level distance must be finite");
        }
        switch (index) {
        case 0:
            component.lodDistances0.x = distance;
            break;
        case 1:
            component.lodDistances0.y = distance;
            break;
        case 2:
            component.lodDistances0.z = distance;
            break;
        case 3:
            component.lodDistances0.w = distance;
            break;
        case 4:
            component.lodDistances1.x = distance;
            break;
        case 5:
            component.lodDistances1.y = distance;
            break;
        case 6:
            component.lodDistances1.z = distance;
            break;
        case 7:
            component.lodDistances1.w = distance;
            break;
        default:
            break;
        }
    }

    entity = world.create();
    entt::registry& registry = world.registry();
    registry.emplace<ecs::LocalToWorld>(entity, ecs::LocalToWorld{Mat4::identity()});
    registry.emplace<ecs::MeshLODGroupComponent>(entity, component);
    registry.emplace<ecs::LODGroupWorldReferencePoint>(
        entity, ecs::LODGroupWorldReferencePoint{group.referencePoint});
    return true;
}

bool importInstanceGroup(ecs::World& world, const AssetRegistry& assets,
                         const InstanceGroup& group, const InstanceBlob& blob,
                         std::string* error, const ecs_lighting::ProbeSet* probes,
                         std::vector<entt::entity>* importedEntities,
                         const std::vector<ecs_lighting::LightProbeVolume>* probeVolumes,
                         const InstanceLOD* lod,
                         const std::vector<ecs_lighting::ApvVolume>* apvVolumes) {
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
    return importInstanceGroup(world, assets, group, blob, meshHandle, materialHandle, error,
                               probes, importedEntities, probeVolumes, lod, apvVolumes);
}

bool importInstanceGroup(ecs::World& world, const AssetRegistry& assets,
                         const InstanceGroup& group, const InstanceBlob& blob,
                         const MeshHandle meshHandle, const MaterialHandle materialHandle,
                         std::string* error, const ecs_lighting::ProbeSet* probes,
                         std::vector<entt::entity>* importedEntities,
                         const std::vector<ecs_lighting::LightProbeVolume>* probeVolumes,
                         const InstanceLOD* lod,
                         const std::vector<ecs_lighting::ApvVolume>* apvVolumes) {
    if (!meshHandle.valid()) {
        return setError(error, "instance group references an unknown mesh: " + group.mesh);
    }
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
    const ecs_lighting::LightProbeVolume* proxyVolume = nullptr;
    std::uint32_t proxyVolumeIndex = 0;
    if (group.probeUsage == ecs_lighting::ProbeUsage::ProxyVolume) {
        if (group.probeVolume.empty()) {
            return setError(error, "proxy volume probe instance group requires volume");
        }
        if (probeVolumes == nullptr || probeVolumes->empty()) {
            return setError(error, "proxy volume probe instance group requires probe volumes");
        }
        const auto it = std::find_if(
            probeVolumes->begin(), probeVolumes->end(),
            [&group](const ecs_lighting::LightProbeVolume& volume) {
                return volume.name == group.probeVolume;
            });
        if (it == probeVolumes->end()) {
            return setError(error, "instance group references an unknown probe volume: " +
                                       group.probeVolume);
        }
        proxyVolumeIndex =
            static_cast<std::uint32_t>(std::distance(probeVolumes->begin(), it));
        proxyVolume = &*it;
        if (!ecs_lighting::validateLightProbeVolume(*proxyVolume, error)) {
            return false;
        }
    }
    const ecs_lighting::ApvVolume* apvVolume = nullptr;
    std::uint32_t apvVolumeIndex = 0;
    if (group.probeUsage == ecs_lighting::ProbeUsage::AdaptiveProbeVolume) {
        if (group.probeVolume.empty()) {
            return setError(error, "APV probe instance group requires volume");
        }
        if (apvVolumes == nullptr || apvVolumes->empty()) {
            return setError(error, "APV probe instance group requires APV volumes");
        }
        const auto it = std::find_if(
            apvVolumes->begin(), apvVolumes->end(),
            [&group](const ecs_lighting::ApvVolume& volume) {
                return volume.name == group.probeVolume;
            });
        if (it == apvVolumes->end()) {
            return setError(error, "instance group references an unknown APV volume: " +
                                       group.probeVolume);
        }
        apvVolumeIndex = static_cast<std::uint32_t>(std::distance(apvVolumes->begin(), it));
        apvVolume = &*it;
        if (!ecs_lighting::validateApvVolume(*apvVolume, error)) {
            return false;
        }
    }

    const ecs::MeshLODGroupComponent* lodGroupComponent = nullptr;
    if (lod != nullptr && lod->lodMask != 0) {
        if (lod->lodMask < 0 || (lod->lodMask & ~0xff) != 0) {
            return setError(error, "instance group LOD mask must contain bits 0 through 7");
        }
        lodGroupComponent = world.registry().try_get<ecs::MeshLODGroupComponent>(lod->group);
        if (lodGroupComponent == nullptr) {
            return setError(error, "instance group references an unknown LOD group");
        }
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

        if (lodGroupComponent != nullptr) {
            const Vec3 position(localToWorld.value.values[12], localToWorld.value.values[13],
                                localToWorld.value.values[14]);
            registry.emplace<ecs::MeshLODComponent>(
                entity, ecs::MeshLODComponent{lod->group, entt::null, lod->lodMask});
            registry.emplace<ecs::LODRange>(entity,
                                            ecs::makeLODRange(*lodGroupComponent, lod->lodMask));
            registry.emplace<ecs::LODWorldReferencePoint>(
                entity, ecs::LODWorldReferencePoint{position});
            registry.emplace<ecs::RootLODRange>(
                entity, ecs::RootLODRange{ecs::LODRange{0.0f, 1048576.0f}});
            registry.emplace<ecs::RootLODWorldReferencePoint>(
                entity, ecs::RootLODWorldReferencePoint{Vec3{}});
        }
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
                            Vec4(static_cast<float>(group.lightmapIndex),
                                 static_cast<float>(group.lightmapSet), 0.0f, 0.0f)});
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
        case ecs_lighting::ProbeUsage::ProxyVolume: {
            registry.emplace<ecs::ProxyVolumeProbeTag>(
                entity, ecs::ProxyVolumeProbeTag{proxyVolumeIndex});
            const Vec3 position(localToWorld.value.values[12],
                                localToWorld.value.values[13],
                                localToWorld.value.values[14]);
            ecs::SHCoefficients sh;
            if (!ecs_lighting::sampleLightProbeVolumeSH(*proxyVolume, position, sh, error)) {
                return false;
            }
            registry.emplace<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
                entity, ecs::BuiltinMaterialPropertyUnity_SHCoefficients{sh});
            break;
        }
        case ecs_lighting::ProbeUsage::AdaptiveProbeVolume: {
            registry.emplace<ecs::ApvProbeTag>(
                entity, ecs::ApvProbeTag{apvVolumeIndex});
            const Vec3 position(localToWorld.value.values[12],
                                localToWorld.value.values[13],
                                localToWorld.value.values[14]);
            ecs::SHCoefficients sh;
            if (!ecs_lighting::sampleApvVolumeSH(*apvVolume, position, sh, error)) {
                return false;
            }
            registry.emplace<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
                entity, ecs::BuiltinMaterialPropertyUnity_SHCoefficients{sh});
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

    std::vector<ecs_lighting::ApvVolume> apvVolumes;
    apvVolumes.reserve(sidecar.apvVolumes.size());
    for (const ecs_lighting::ApvVolumeDesc& desc : sidecar.apvVolumes) {
        const std::filesystem::path path =
            desc.data.is_absolute() ? desc.data : sidecarPath.parent_path() / desc.data;
        ecs_lighting::ApvVolume volume;
        if (!ecs_lighting::loadApvVolume(path, volume, error)) {
            return false;
        }
        if (!ecs_lighting::validateApvVolumeDesc(desc, volume, error)) {
            return false;
        }
        volume.name = desc.name;
        volume.fallback = desc.fallback;
        volume.fallbackVolumeName = desc.fallbackVolume;
        apvVolumes.push_back(std::move(volume));
    }

    std::vector<entt::entity> importedEntities;
    std::vector<entt::entity> createdLODGroups;
    const auto cleanup = [&world, &importedEntities, &createdLODGroups]() {
        for (const entt::entity entity : importedEntities) {
            world.destroy(entity);
        }
        importedEntities.clear();
        for (const entt::entity entity : createdLODGroups) {
            world.destroy(entity);
        }
        createdLODGroups.clear();
    };
    const auto fail = [&cleanup, error](std::string message) {
        cleanup();
        return setError(error, std::move(message));
    };

    std::map<std::string, entt::entity> lodGroupEntities;
    std::map<std::string, const LODGroup*> lodGroups;
    for (const LODGroup& lodGroup : sidecar.lodGroups) {
        entt::entity entity = entt::null;
        if (!createLODGroupEntity(world, lodGroup, entity, error)) {
            cleanup();
            return false;
        }
        createdLODGroups.push_back(entity);
        lodGroupEntities.emplace(lodGroup.name, entity);
        lodGroups.emplace(lodGroup.name, &lodGroup);
    }

    const std::filesystem::path baseDirectory = sidecarPath.parent_path();
    for (const InstanceGroup& group : sidecar.instanceGroups) {
        const std::filesystem::path transformsPath =
            group.transforms.is_absolute() ? group.transforms : baseDirectory / group.transforms;
        InstanceBlob blob;
        if (!loadInstanceBlob(transformsPath, blob, error)) {
            cleanup();
            return false;
        }

        const auto importLevel = [&](const InstanceGroup& levelGroup,
                                     const InstanceLOD* lod) {
            if (!importInstanceGroup(world, assets, levelGroup, blob, error, &sidecar.probes,
                                     &importedEntities, &sidecar.probeVolumes, lod,
                                     &apvVolumes)) {
                return false;
            }
            if (stats != nullptr) {
                stats->entities += levelGroup.count;
            }
            return true;
        };

        if (group.lodGroup.empty()) {
            if (!importLevel(group, nullptr)) {
                cleanup();
                return false;
            }
        } else {
            const auto lodGroupIt = lodGroups.find(group.lodGroup);
            const auto entityIt = lodGroupEntities.find(group.lodGroup);
            if (lodGroupIt == lodGroups.end() || entityIt == lodGroupEntities.end()) {
                return fail("instance group references an unknown LOD group: " + group.lodGroup);
            }
            const LODGroup& lodGroup = *lodGroupIt->second;
            for (std::size_t levelIndex = 0; levelIndex < lodGroup.levels.size(); ++levelIndex) {
                const LODLevel& level = lodGroup.levels[levelIndex];
                InstanceGroup levelGroup = group;
                levelGroup.mesh = level.mesh;
                if (!level.material.empty()) {
                    levelGroup.material = level.material;
                }
                levelGroup.lodGroup.clear();
                const InstanceLOD lod{entityIt->second,
                                      static_cast<std::int32_t>(1u << levelIndex)};
                if (!importLevel(levelGroup, &lod)) {
                    cleanup();
                    return false;
                }
            }
        }

        if (stats != nullptr) {
            ++stats->instanceGroups;
        }
    }

    if (stats != nullptr) {
        stats->lodGroups = sidecar.lodGroups.size();
        stats->lightmapLayers = loadedLightmaps.colors.size();
        stats->lightmapDirectionLayers = loadedLightmaps.directions.size();
        stats->lightmapShadowMaskLayers = loadedLightmaps.shadowMasks.size();
        stats->probes = sidecar.probes.probes.size();
        stats->probeVolumes = sidecar.probeVolumes.size();
        for (const ecs_lighting::LightProbeVolume& volume : sidecar.probeVolumes) {
            stats->probeVolumeProbes += volume.sh.size();
        }
        stats->apvVolumes = apvVolumes.size();
        for (const ecs_lighting::ApvVolume& volume : apvVolumes) {
            stats->apvCells += volume.cells.size();
            stats->apvBricks += volume.bricks.size();
            stats->apvProbes += volume.probes.size();
        }
    }
    if (lightmaps != nullptr) {
        *lightmaps = std::move(loadedLightmaps);
    }
    return true;
}

SceneAssetImport importSceneAssets(const render::RenderScene& scene, AssetRegistry& assets,
                                   const std::string_view namePrefix) {
    SceneAssetImport result;

    if (!validateMaterialTextures(scene, &result.error)) {
        return result;
    }

    result.textures.reserve(scene.images.size());
    for (std::size_t index = 0; index < scene.images.size(); ++index) {
        const std::string name = withPrefix(namePrefix, imageName(scene.images[index], index));
        asset::ImageAsset image = scene.images[index];
        image.name = name;
        result.textures.push_back(assets.addImage(name, std::move(image)));
    }

    result.meshes.reserve(scene.meshes.size());
    for (std::size_t index = 0; index < scene.meshes.size(); ++index) {
        const std::string name = withPrefix(namePrefix, meshName(scene.meshes[index], index));
        asset::Mesh mesh = scene.meshes[index];
        mesh.name = name;
        result.meshes.push_back(assets.addMesh(name, std::move(mesh)));
    }

    result.materials.reserve(scene.materials.size());
    for (std::size_t index = 0; index < scene.materials.size(); ++index) {
        const std::string name =
            withPrefix(namePrefix, materialName(scene.materials[index], index));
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


