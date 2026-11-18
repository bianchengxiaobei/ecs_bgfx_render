#include "ecs_asset/scene_importer.h"

#include "core/bounds.h"
#include "ecs/components.h"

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
                         std::string* error) {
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

    entt::registry& registry = world.registry();
    reserveStorage(registry, blob.count);
    for (std::uint32_t index = 0; index < blob.count; ++index) {
        const entt::entity entity = world.create();

        ecs::LocalToWorld localToWorld;
        localToWorld.value = blob.transforms[index];
        registry.emplace<ecs::LocalToWorld>(entity, localToWorld);
        registry.emplace<ecs::WorldRenderBounds>(
            entity, ecs::WorldRenderBounds{transformBounds(localToWorld.value, mesh.bounds)});
        registry.emplace<ecs::RenderBounds>(entity, ecs::RenderBounds{mesh.bounds});
        registry.emplace<ecs::MaterialMeshInfo>(entity, materialMeshInfo);
        registry.emplace<ecs::RenderFilterSettings>(entity, group.filter);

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

    std::size_t entityCount = 0;
    for (const render::RenderObject& object : scene.objects) {
        entityCount += scene.meshes[object.meshIndex].submeshes.size();
    }

    entt::registry& registry = world.registry();
    reserveStorage(registry, entityCount);
    for (const render::RenderObject& object : scene.objects) {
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

    return true;
}

} // namespace hbg::ecs_asset


