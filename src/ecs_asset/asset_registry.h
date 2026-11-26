#pragma once

#include "asset/material.h"
#include "asset/mesh.h"
#include "asset/skin.h"
#include "asset/texture_loader.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hbg::ecs_asset {

struct MeshHandle {
    std::uint32_t value = UINT32_MAX;

    bool valid() const { return value != UINT32_MAX; }
    friend bool operator==(const MeshHandle&, const MeshHandle&) = default;
};

struct MaterialHandle {
    std::uint32_t value = UINT32_MAX;

    bool valid() const { return value != UINT32_MAX; }
    friend bool operator==(const MaterialHandle&, const MaterialHandle&) = default;
};

struct SkinHandle {
    std::uint32_t value = UINT32_MAX;

    bool valid() const { return value != UINT32_MAX; }
    friend bool operator==(const SkinHandle&, const SkinHandle&) = default;
};

struct TextureHandle {
    std::uint32_t value = UINT32_MAX;

    bool valid() const { return value != UINT32_MAX; }
    friend bool operator==(const TextureHandle&, const TextureHandle&) = default;
};

struct AssetRegistryStats {
    std::size_t meshes = 0;
    std::size_t materials = 0;
    std::size_t images = 0;
    std::size_t skins = 0;
    std::uint64_t meshReferences = 0;
    std::uint64_t materialReferences = 0;
    std::uint64_t imageReferences = 0;
    std::uint64_t skinReferences = 0;
    std::size_t leasedMeshes = 0;
    std::size_t leasedMaterials = 0;
    std::size_t leasedImages = 0;
    std::size_t leasedSkins = 0;

    std::uint64_t references() const noexcept {
        return meshReferences + materialReferences + imageReferences + skinReferences;
    }
    std::size_t leasedAssets() const noexcept {
        return leasedMeshes + leasedMaterials + leasedImages + leasedSkins;
    }
};

class AssetRegistry {
public:
    MeshHandle addMesh(std::string name, asset::Mesh mesh);
    MaterialHandle addMaterial(std::string name, asset::Material material);
    TextureHandle addImage(std::string name, asset::ImageAsset image);
    SkinHandle addSkin(std::string name, asset::Skin skin);

    MeshHandle findMesh(std::string_view name) const;
    MaterialHandle findMaterial(std::string_view name) const;
    TextureHandle findImage(std::string_view name) const;
    SkinHandle findSkin(std::string_view name) const;

    std::uint64_t meshAssetId(MeshHandle handle) const noexcept;
    std::uint64_t materialAssetId(MaterialHandle handle) const noexcept;
    std::uint64_t imageAssetId(TextureHandle handle) const noexcept;
    std::uint64_t skinAssetId(SkinHandle handle) const noexcept;

    bool acquire(MeshHandle handle) noexcept;
    bool acquire(MaterialHandle handle) noexcept;
    bool acquire(TextureHandle handle) noexcept;
    bool acquire(SkinHandle handle) noexcept;
    bool release(MeshHandle handle) noexcept;
    bool release(MaterialHandle handle) noexcept;
    bool release(TextureHandle handle) noexcept;
    bool release(SkinHandle handle) noexcept;
    bool unregister(MeshHandle handle) noexcept;
    bool unregister(MaterialHandle handle) noexcept;
    bool unregister(TextureHandle handle) noexcept;
    bool unregister(SkinHandle handle) noexcept;

    bool isMeshRegistered(MeshHandle handle) const noexcept;
    bool isMaterialRegistered(MaterialHandle handle) const noexcept;
    bool isImageRegistered(TextureHandle handle) const noexcept;
    bool isSkinRegistered(SkinHandle handle) const noexcept;

    std::uint32_t meshRefCount(MeshHandle handle) const noexcept;
    std::uint32_t materialRefCount(MaterialHandle handle) const noexcept;
    std::uint32_t imageRefCount(TextureHandle handle) const noexcept;
    std::uint32_t skinRefCount(SkinHandle handle) const noexcept;

    AssetRegistryStats stats() const noexcept;

    const asset::Mesh& mesh(MeshHandle handle) const { return m_meshes[handle.value]; }
    const asset::Material& material(MaterialHandle handle) const { return m_materials[handle.value]; }
    const asset::ImageAsset& image(TextureHandle handle) const { return m_images[handle.value]; }
    const asset::Skin& skin(SkinHandle handle) const { return m_skins[handle.value]; }
    asset::Skin& skin(SkinHandle handle) { return m_skins[handle.value]; }

    const std::string& meshName(MeshHandle handle) const { return m_meshNames[handle.value]; }
    const std::string& materialName(MaterialHandle handle) const { return m_materialNames[handle.value]; }
    const std::string& imageName(TextureHandle handle) const { return m_imageNames[handle.value]; }
    const std::string& skinName(SkinHandle handle) const { return m_skinNames[handle.value]; }

    std::size_t meshCount() const noexcept { return m_meshes.size(); }
    std::size_t materialCount() const noexcept { return m_materials.size(); }
    std::size_t imageCount() const noexcept { return m_images.size(); }
    std::size_t skinCount() const noexcept { return m_skins.size(); }

    void clear() noexcept;

private:
    std::vector<asset::Mesh> m_meshes;
    std::vector<std::string> m_meshNames;
    std::vector<std::uint32_t> m_meshRefs;
    std::vector<std::uint8_t> m_meshRegistered;
    std::unordered_map<std::string, std::uint32_t> m_meshByName;

    std::vector<asset::Material> m_materials;
    std::vector<std::string> m_materialNames;
    std::vector<std::uint32_t> m_materialRefs;
    std::vector<std::uint8_t> m_materialRegistered;
    std::unordered_map<std::string, std::uint32_t> m_materialByName;

    std::vector<asset::ImageAsset> m_images;
    std::vector<std::string> m_imageNames;
    std::vector<std::uint32_t> m_imageRefs;
    std::vector<std::uint8_t> m_imageRegistered;
    std::unordered_map<std::string, std::uint32_t> m_imageByName;

    std::vector<asset::Skin> m_skins;
    std::vector<std::string> m_skinNames;
    std::vector<std::uint32_t> m_skinRefs;
    std::vector<std::uint8_t> m_skinRegistered;
    std::unordered_map<std::string, std::uint32_t> m_skinByName;
};

} // namespace hbg::ecs_asset
