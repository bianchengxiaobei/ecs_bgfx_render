#include "ecs_asset/asset_registry.h"

#include <utility>

namespace hbg::ecs_asset {
namespace {

bool acquireRef(std::vector<std::uint32_t>& refs, const bool valid, const std::uint32_t index) noexcept {
    if (!valid || index >= refs.size()) {
        return false;
    }
    ++refs[index];
    return true;
}

bool releaseRef(std::vector<std::uint32_t>& refs, const bool valid, const std::uint32_t index) noexcept {
    if (!valid || index >= refs.size() || refs[index] == 0) {
        return false;
    }
    --refs[index];
    return true;
}

std::uint32_t refCount(const std::vector<std::uint32_t>& refs, const bool valid,
                       const std::uint32_t index) noexcept {
    return valid && index < refs.size() ? refs[index] : 0;
}

bool registered(const std::vector<std::uint8_t>& flags, const bool valid,
                const std::uint32_t index) noexcept {
    return valid && index < flags.size() && flags[index] != 0;
}

template <typename Map>
void eraseName(Map& byName, const std::string& name, const std::uint32_t index) {
    const auto it = byName.find(name);
    if (it != byName.end() && it->second == index) {
        byName.erase(it);
    }
}

} // namespace

MeshHandle AssetRegistry::addMesh(std::string name, asset::Mesh mesh) {
    const std::uint32_t index = static_cast<std::uint32_t>(m_meshes.size());
    m_meshes.push_back(std::move(mesh));
    if (!name.empty()) {
        m_meshByName.emplace(name, index);
    }
    m_meshNames.push_back(std::move(name));
    m_meshRefs.push_back(1);
    m_meshRegistered.push_back(1);
    return MeshHandle{index};
}

MaterialHandle AssetRegistry::addMaterial(std::string name, asset::Material material) {
    const std::uint32_t index = static_cast<std::uint32_t>(m_materials.size());
    m_materials.push_back(std::move(material));
    if (!name.empty()) {
        m_materialByName.emplace(name, index);
    }
    m_materialNames.push_back(std::move(name));
    m_materialRefs.push_back(1);
    m_materialRegistered.push_back(1);
    return MaterialHandle{index};
}

SkinHandle AssetRegistry::addSkin(std::string name, asset::Skin skin) {
    const std::uint32_t index = static_cast<std::uint32_t>(m_skins.size());
    m_skins.push_back(std::move(skin));
    if (!name.empty()) {
        m_skinByName.emplace(name, index);
    }
    m_skinNames.push_back(std::move(name));
    m_skinRefs.push_back(1);
    m_skinRegistered.push_back(1);
    return SkinHandle{index};
}

TextureHandle AssetRegistry::addImage(std::string name, asset::ImageAsset image) {
    const std::uint32_t index = static_cast<std::uint32_t>(m_images.size());
    m_images.push_back(std::move(image));
    if (!name.empty()) {
        m_imageByName.emplace(name, index);
    }
    m_imageNames.push_back(std::move(name));
    m_imageRefs.push_back(1);
    m_imageRegistered.push_back(1);
    return TextureHandle{index};
}

MeshHandle AssetRegistry::findMesh(std::string_view name) const {
    const auto it = m_meshByName.find(std::string(name));
    return it == m_meshByName.end() ? MeshHandle{} : MeshHandle{it->second};
}

MaterialHandle AssetRegistry::findMaterial(std::string_view name) const {
    const auto it = m_materialByName.find(std::string(name));
    return it == m_materialByName.end() ? MaterialHandle{} : MaterialHandle{it->second};
}

TextureHandle AssetRegistry::findImage(std::string_view name) const {
    const auto it = m_imageByName.find(std::string(name));
    return it == m_imageByName.end() ? TextureHandle{} : TextureHandle{it->second};
}

SkinHandle AssetRegistry::findSkin(std::string_view name) const {
    const auto it = m_skinByName.find(std::string(name));
    return it == m_skinByName.end() ? SkinHandle{} : SkinHandle{it->second};
}

std::uint64_t AssetRegistry::meshAssetId(const MeshHandle handle) const noexcept {
    return isMeshRegistered(handle) ? static_cast<std::uint64_t>(handle.value) + 1 : 0;
}

std::uint64_t AssetRegistry::materialAssetId(const MaterialHandle handle) const noexcept {
    return isMaterialRegistered(handle) ? static_cast<std::uint64_t>(handle.value) + 1 : 0;
}

std::uint64_t AssetRegistry::imageAssetId(const TextureHandle handle) const noexcept {
    return isImageRegistered(handle) ? static_cast<std::uint64_t>(handle.value) + 1 : 0;
}

std::uint64_t AssetRegistry::skinAssetId(const SkinHandle handle) const noexcept {
    return isSkinRegistered(handle) ? static_cast<std::uint64_t>(handle.value) + 1 : 0;
}

bool AssetRegistry::acquire(const MeshHandle handle) noexcept {
    return isMeshRegistered(handle) && acquireRef(m_meshRefs, true, handle.value);
}

bool AssetRegistry::acquire(const MaterialHandle handle) noexcept {
    return isMaterialRegistered(handle) && acquireRef(m_materialRefs, true, handle.value);
}

bool AssetRegistry::acquire(const TextureHandle handle) noexcept {
    return isImageRegistered(handle) && acquireRef(m_imageRefs, true, handle.value);
}

bool AssetRegistry::acquire(const SkinHandle handle) noexcept {
    return isSkinRegistered(handle) && acquireRef(m_skinRefs, true, handle.value);
}

bool AssetRegistry::release(const MeshHandle handle) noexcept {
    return isMeshRegistered(handle) && releaseRef(m_meshRefs, true, handle.value);
}

bool AssetRegistry::release(const MaterialHandle handle) noexcept {
    return isMaterialRegistered(handle) && releaseRef(m_materialRefs, true, handle.value);
}

bool AssetRegistry::release(const TextureHandle handle) noexcept {
    return isImageRegistered(handle) && releaseRef(m_imageRefs, true, handle.value);
}

bool AssetRegistry::release(const SkinHandle handle) noexcept {
    return isSkinRegistered(handle) && releaseRef(m_skinRefs, true, handle.value);
}

bool AssetRegistry::unregister(const MeshHandle handle) noexcept {
    if (!isMeshRegistered(handle) || m_meshRefs[handle.value] != 0) {
        return false;
    }
    eraseName(m_meshByName, m_meshNames[handle.value], handle.value);
    m_meshes[handle.value] = {};
    std::string{}.swap(m_meshNames[handle.value]);
    m_meshRegistered[handle.value] = 0;
    return true;
}

bool AssetRegistry::unregister(const MaterialHandle handle) noexcept {
    if (!isMaterialRegistered(handle) || m_materialRefs[handle.value] != 0) {
        return false;
    }
    eraseName(m_materialByName, m_materialNames[handle.value], handle.value);
    m_materials[handle.value] = {};
    std::string{}.swap(m_materialNames[handle.value]);
    m_materialRegistered[handle.value] = 0;
    return true;
}

bool AssetRegistry::unregister(const TextureHandle handle) noexcept {
    if (!isImageRegistered(handle) || m_imageRefs[handle.value] != 0) {
        return false;
    }
    eraseName(m_imageByName, m_imageNames[handle.value], handle.value);
    m_images[handle.value] = {};
    std::string{}.swap(m_imageNames[handle.value]);
    m_imageRegistered[handle.value] = 0;
    return true;
}

bool AssetRegistry::unregister(const SkinHandle handle) noexcept {
    if (!isSkinRegistered(handle) || m_skinRefs[handle.value] != 0) {
        return false;
    }
    eraseName(m_skinByName, m_skinNames[handle.value], handle.value);
    m_skins[handle.value] = {};
    std::string{}.swap(m_skinNames[handle.value]);
    m_skinRegistered[handle.value] = 0;
    return true;
}

bool AssetRegistry::isMeshRegistered(const MeshHandle handle) const noexcept {
    return registered(m_meshRegistered, handle.valid(), handle.value);
}

bool AssetRegistry::isMaterialRegistered(const MaterialHandle handle) const noexcept {
    return registered(m_materialRegistered, handle.valid(), handle.value);
}

bool AssetRegistry::isImageRegistered(const TextureHandle handle) const noexcept {
    return registered(m_imageRegistered, handle.valid(), handle.value);
}

bool AssetRegistry::isSkinRegistered(const SkinHandle handle) const noexcept {
    return registered(m_skinRegistered, handle.valid(), handle.value);
}

std::uint32_t AssetRegistry::meshRefCount(const MeshHandle handle) const noexcept {
    return isMeshRegistered(handle) ? refCount(m_meshRefs, true, handle.value) : 0;
}

std::uint32_t AssetRegistry::materialRefCount(const MaterialHandle handle) const noexcept {
    return isMaterialRegistered(handle) ? refCount(m_materialRefs, true, handle.value) : 0;
}

std::uint32_t AssetRegistry::imageRefCount(const TextureHandle handle) const noexcept {
    return isImageRegistered(handle) ? refCount(m_imageRefs, true, handle.value) : 0;
}

std::uint32_t AssetRegistry::skinRefCount(const SkinHandle handle) const noexcept {
    return isSkinRegistered(handle) ? refCount(m_skinRefs, true, handle.value) : 0;
}

AssetRegistryStats AssetRegistry::stats() const noexcept {
    AssetRegistryStats result;
    for (std::size_t index = 0; index < m_meshes.size(); ++index) {
        if (m_meshRegistered[index] == 0) {
            continue;
        }
        const std::uint32_t count = m_meshRefs[index];
        ++result.meshes;
        result.meshReferences += count;
        result.leasedMeshes += count > 1 ? 1 : 0;
    }
    for (std::size_t index = 0; index < m_materials.size(); ++index) {
        if (m_materialRegistered[index] == 0) {
            continue;
        }
        const std::uint32_t count = m_materialRefs[index];
        ++result.materials;
        result.materialReferences += count;
        result.leasedMaterials += count > 1 ? 1 : 0;
    }
    for (std::size_t index = 0; index < m_images.size(); ++index) {
        if (m_imageRegistered[index] == 0) {
            continue;
        }
        const std::uint32_t count = m_imageRefs[index];
        ++result.images;
        result.imageReferences += count;
        result.leasedImages += count > 1 ? 1 : 0;
    }
    for (std::size_t index = 0; index < m_skins.size(); ++index) {
        if (m_skinRegistered[index] == 0) {
            continue;
        }
        const std::uint32_t count = m_skinRefs[index];
        ++result.skins;
        result.skinReferences += count;
        result.leasedSkins += count > 1 ? 1 : 0;
    }
    return result;
}

void AssetRegistry::clear() noexcept {
    m_meshes.clear();
    m_meshNames.clear();
    m_meshRefs.clear();
    m_meshRegistered.clear();
    m_meshByName.clear();
    m_materials.clear();
    m_materialNames.clear();
    m_materialRefs.clear();
    m_materialRegistered.clear();
    m_materialByName.clear();
    m_images.clear();
    m_imageNames.clear();
    m_imageRefs.clear();
    m_imageRegistered.clear();
    m_imageByName.clear();
    m_skins.clear();
    m_skinNames.clear();
    m_skinRefs.clear();
    m_skinRegistered.clear();
    m_skinByName.clear();
}

} // namespace hbg::ecs_asset
