#include "ecs_asset/asset_registry.h"

#include <utility>

namespace hbg::ecs_asset {

MeshHandle AssetRegistry::addMesh(std::string name, asset::Mesh mesh) {
    const std::uint32_t index = static_cast<std::uint32_t>(m_meshes.size());
    m_meshes.push_back(std::move(mesh));
    if (!name.empty()) {
        m_meshByName.emplace(name, index);
    }
    m_meshNames.push_back(std::move(name));
    return MeshHandle{index};
}

MaterialHandle AssetRegistry::addMaterial(std::string name, asset::Material material) {
    const std::uint32_t index = static_cast<std::uint32_t>(m_materials.size());
    m_materials.push_back(std::move(material));
    if (!name.empty()) {
        m_materialByName.emplace(name, index);
    }
    m_materialNames.push_back(std::move(name));
    return MaterialHandle{index};
}

TextureHandle AssetRegistry::addImage(std::string name, asset::ImageAsset image) {
    const std::uint32_t index = static_cast<std::uint32_t>(m_images.size());
    m_images.push_back(std::move(image));
    if (!name.empty()) {
        m_imageByName.emplace(name, index);
    }
    m_imageNames.push_back(std::move(name));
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

void AssetRegistry::clear() noexcept {
    m_meshes.clear();
    m_meshNames.clear();
    m_meshByName.clear();
    m_materials.clear();
    m_materialNames.clear();
    m_materialByName.clear();
    m_images.clear();
    m_imageNames.clear();
    m_imageByName.clear();
}

} // namespace hbg::ecs_asset
