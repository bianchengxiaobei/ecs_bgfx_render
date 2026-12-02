#include "render/material/material_system.h"

#include "asset/texture_loader.h"
#include "core/log.h"
#include "shader/shader_key.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <unordered_set>

namespace hbg::render {
namespace {

gfx::UniformHandle createSampler(gfx::ResourceManager& resources, const char* name) {
    return resources.createUniform({name, gfx::UniformType::Sampler, 1});
}

gfx::TextureHandle createColorTexture(gfx::ResourceManager& resources, uint8_t r, uint8_t g, uint8_t b,
                                      uint8_t a, bool srgb, const char* name) {
    const std::array<uint8_t, 4> pixel = {r, g, b, a};
    gfx::TextureDesc desc;
    desc.width = 1;
    desc.height = 1;
    desc.format = gfx::TextureFormat::RGBA8;
    desc.data = pixel.data();
    desc.dataSize = static_cast<uint32_t>(pixel.size());
    desc.flags = BGFX_SAMPLER_UVW_CLAMP | (srgb ? BGFX_TEXTURE_SRGB : 0);
    desc.name = name;
    return resources.createTexture(desc);
}

} // namespace

gfx::VertexLayout meshVertexLayout() {
    gfx::VertexLayout layout;
    layout.add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float);
    layout.add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float);
    layout.add(bgfx::Attrib::Tangent, 4, bgfx::AttribType::Float);
    layout.add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float);
    layout.add(bgfx::Attrib::TexCoord1, 2, bgfx::AttribType::Float);
    layout.add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Float);
    layout.add(bgfx::Attrib::TexCoord2, 4, bgfx::AttribType::Float);
    layout.add(bgfx::Attrib::TexCoord3, 4, bgfx::AttribType::Float);
    layout.end();
    return layout;
}

namespace {

uint64_t sceneImageId(const RenderScene& scene, const std::size_t index) {
    if (index >= scene.images.size()) {
        return 0;
    }
    return index < scene.imageIds.size() ? scene.imageIds[index]
                                         : static_cast<uint64_t>(index) + 1;
}

uint64_t textureCacheKey(const uint64_t imageId, const bool srgb, const bool normalMap) {
    return (imageId << 2) | (srgb ? 1u : 0u) | (normalMap ? 2u : 0u);
}

uint64_t textureCacheImageId(const uint64_t key) {
    return key >> 2;
}

uint64_t hashCombine(const uint64_t hash, const uint64_t value) {
    return hash ^ (value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2));
}

uint64_t floatBits(const float value) {
    return std::bit_cast<std::uint32_t>(value);
}

uint64_t materialDependencyKey(const RenderScene& scene, const asset::Material& material) {
    uint64_t hash = 0x243f6a8885a308d3ull;
    const auto addTexture = [&](const asset::TextureRef& reference, const std::uint64_t role) {
        const std::uint64_t imageId =
            reference.valid() ? sceneImageId(scene, static_cast<std::size_t>(reference.imageIndex))
                              : 0;
        const std::size_t imageIndex =
            reference.valid() ? static_cast<std::size_t>(reference.imageIndex) : 0;
        const std::uint64_t imageRevision =
            reference.valid() && imageIndex < scene.imageRevisions.size()
                ? scene.imageRevisions[imageIndex]
                : 0;
        hash = hashCombine(hash, imageId);
        hash = hashCombine(hash, imageRevision);
        hash = hashCombine(hash, role);
        hash = hashCombine(hash, static_cast<std::uint64_t>(reference.uvSet));
    };
    addTexture(material.baseColorTexture, 0);
    addTexture(material.metallicRoughnessTexture, 1);
    addTexture(material.normalTexture, 2);
    addTexture(material.occlusionTexture, 3);
    addTexture(material.emissiveTexture, 4);
    hash = hashCombine(hash, static_cast<std::uint64_t>(material.type));
    hash = hashCombine(hash, static_cast<std::uint64_t>(material.alphaMode));
    hash = hashCombine(hash, material.doubleSided ? 1u : 0u);
    hash = hashCombine(hash, static_cast<std::uint64_t>(material.renderQueue));
    hash = hashCombine(hash, floatBits(material.baseColorFactor.x));
    hash = hashCombine(hash, floatBits(material.baseColorFactor.y));
    hash = hashCombine(hash, floatBits(material.baseColorFactor.z));
    hash = hashCombine(hash, floatBits(material.baseColorFactor.w));
    hash = hashCombine(hash, floatBits(material.metallic));
    hash = hashCombine(hash, floatBits(material.roughness));
    hash = hashCombine(hash, floatBits(material.emissiveFactor.x));
    hash = hashCombine(hash, floatBits(material.emissiveFactor.y));
    hash = hashCombine(hash, floatBits(material.emissiveFactor.z));
    hash = hashCombine(hash, floatBits(material.emissiveStrength));
    hash = hashCombine(hash, floatBits(material.normalScale));
    hash = hashCombine(hash, floatBits(material.occlusionStrength));
    hash = hashCombine(hash, floatBits(material.alphaCutoff));
    hash = hashCombine(hash, floatBits(material.alphaRemapMin));
    hash = hashCombine(hash, floatBits(material.alphaRemapMax));
    return hash;
}

} // namespace

bool MaterialSamplers::init(gfx::ResourceManager& resources) {
    baseColorMap = createSampler(resources, "s_baseColorMap");
    metallicRoughnessMap = createSampler(resources, "s_metallicRoughnessMap");
    normalMap = createSampler(resources, "s_normalMap");
    occlusionMap = createSampler(resources, "s_occlusionMap");
    emissiveMap = createSampler(resources, "s_emissiveMap");
    return baseColorMap.valid() && metallicRoughnessMap.valid() && normalMap.valid() &&
           occlusionMap.valid() && emissiveMap.valid();
}

void MaterialSamplers::shutdown(gfx::ResourceManager& resources) {
    if (baseColorMap.valid()) {
        resources.destroyUniform(baseColorMap);
    }
    if (metallicRoughnessMap.valid()) {
        resources.destroyUniform(metallicRoughnessMap);
    }
    if (normalMap.valid()) {
        resources.destroyUniform(normalMap);
    }
    if (occlusionMap.valid()) {
        resources.destroyUniform(occlusionMap);
    }
    if (emissiveMap.valid()) {
        resources.destroyUniform(emissiveMap);
    }
    baseColorMap = {};
    metallicRoughnessMap = {};
    normalMap = {};
    occlusionMap = {};
    emissiveMap = {};
}

WireframeIndexData buildWireframeIndexData(const asset::Mesh& mesh) {
    WireframeIndexData data;
    data.indices.reserve(mesh.indices.size() * 2);
    auto appendRange = [&](const uint32_t first, const uint32_t count) {
        GpuMesh::WireframeRange range;
        range.indexOffset = static_cast<uint32_t>(data.indices.size());
        const std::size_t end =
            std::min<std::size_t>(static_cast<std::size_t>(first) + count,
                                  mesh.indices.size());
        for (std::size_t index = first; index + 2 < end; index += 3) {
            const uint32_t a = mesh.indices[index + 0];
            const uint32_t b = mesh.indices[index + 1];
            const uint32_t c = mesh.indices[index + 2];
            data.indices.push_back(a);
            data.indices.push_back(b);
            data.indices.push_back(b);
            data.indices.push_back(c);
            data.indices.push_back(c);
            data.indices.push_back(a);
        }
        range.indexCount = static_cast<uint32_t>(data.indices.size()) - range.indexOffset;
        data.ranges.push_back(range);
    };
    if (mesh.submeshes.empty()) {
        appendRange(0, static_cast<uint32_t>(mesh.indices.size()));
    } else {
        for (const asset::SubMesh& submesh : mesh.submeshes) {
            appendRange(submesh.indexOffset, submesh.indexCount);
        }
    }
    return data;
}

bool MaterialSystem::init(gfx::ResourceManager& resources, const RenderScene& scene) {
    m_resources = &resources;
    if (!m_samplers.init(resources)) {
        HBG_LOGE("material system: failed to create material samplers");
        return false;
    }

    m_whiteSrgb = createColorTexture(resources, 255, 255, 255, 255, true, "material_white_srgb");
    m_whiteLinear = createColorTexture(resources, 255, 255, 255, 255, false, "material_white_linear");
    m_normalFlat = createColorTexture(resources, 128, 128, 255, 255, false, "material_normal_flat");
    if (!m_whiteSrgb.valid() || !m_whiteLinear.valid() || !m_normalFlat.valid()) {
        HBG_LOGE("material system: failed to create fallback textures");
        return false;
    }

    if (!sync(resources, scene)) {
        HBG_LOGE("material system: failed to append scene assets");
        return false;
    }

    HBG_LOGI("material system: {} meshes, {} materials, {} decals, {} textures", m_meshes.size(),
             m_materials.size(), m_decals.size(), m_textureCache.size());
    return true;
}

bool MaterialSystem::sync(gfx::ResourceManager& resources, const RenderScene& scene) {
    if (m_resources == nullptr || m_resources != &resources) {
        HBG_LOGE("material system: sync requires the resource manager used at init");
        return false;
    }

    const std::size_t oldMeshCount = m_meshes.size();
    const std::size_t oldMaterialCount = m_materials.size();
    const std::size_t oldDecalCount = m_decals.size();
    const std::size_t oldImageCount = m_imageCount;
    const auto idAt = [](const std::vector<std::uint64_t>& ids, const std::size_t index) {
        return index < ids.size() ? ids[index] : static_cast<std::uint64_t>(index) + 1;
    };

    std::vector<std::uint64_t> newImageIds;
    newImageIds.reserve(scene.images.size());
    for (std::size_t index = 0; index < scene.images.size(); ++index) {
        newImageIds.push_back(idAt(scene.imageIds, index));
    }
    std::vector<std::uint64_t> newImageRevisions;
    newImageRevisions.reserve(scene.images.size());
    for (std::size_t index = 0; index < scene.images.size(); ++index) {
        newImageRevisions.push_back(
            index < scene.imageRevisions.size() ? scene.imageRevisions[index] : 0);
    }
    const bool imagesChanged = newImageIds != m_imageIds || newImageRevisions != m_imageRevisions;
    const std::unordered_set<std::uint64_t> newImageSet(newImageIds.begin(), newImageIds.end());
    for (const std::uint64_t oldId : m_imageIds) {
        if (!newImageSet.contains(oldId)) {
            releaseTexturesForImage(resources, oldId);
        }
    }
    const std::size_t revisionCount = std::min(newImageRevisions.size(), m_imageRevisions.size());
    for (std::size_t index = 0; index < revisionCount; ++index) {
        if (newImageRevisions[index] != m_imageRevisions[index]) {
            const std::uint64_t oldId = index < m_imageIds.size() ? m_imageIds[index] : 0;
            if (oldId != 0 && newImageSet.contains(oldId)) {
                releaseTexturesForImage(resources, oldId);
            }
        }
    }
    m_imageIds = newImageIds;
    m_imageRevisions = std::move(newImageRevisions);

    const gfx::VertexLayout layout = meshVertexLayout();
    const auto destroyMesh = [&resources](GpuMesh& mesh) {
        if (mesh.wireframeIndexBuffer.valid()) {
            resources.destroyBuffer(mesh.wireframeIndexBuffer);
        }
        if (mesh.indexBuffer.valid()) {
            resources.destroyBuffer(mesh.indexBuffer);
        }
        if (mesh.vertexBuffer.valid()) {
            resources.destroyBuffer(mesh.vertexBuffer);
        }
        mesh = {};
    };
    const auto createMesh = [&](const asset::Mesh& mesh, GpuMesh& gpuMesh) {
        if (!mesh.vertices.empty()) {
            gfx::BufferDesc vertexDesc;
            vertexDesc.type = gfx::BufferType::Vertex;
            vertexDesc.data = mesh.vertices.data();
            vertexDesc.size = static_cast<uint32_t>(mesh.vertices.size() * sizeof(asset::MeshVertex));
            vertexDesc.count = static_cast<uint32_t>(mesh.vertices.size());
            vertexDesc.layout = &layout;
            vertexDesc.name = mesh.name + ".vb";
            gpuMesh.vertexBuffer = resources.createBuffer(vertexDesc);
        }
        if (!mesh.indices.empty()) {
            gfx::BufferDesc indexDesc;
            indexDesc.type = gfx::BufferType::Index;
            indexDesc.data = mesh.indices.data();
            indexDesc.size = static_cast<uint32_t>(mesh.indices.size() * sizeof(uint32_t));
            indexDesc.count = static_cast<uint32_t>(mesh.indices.size());
            indexDesc.flags = BGFX_BUFFER_INDEX32;
            indexDesc.name = mesh.name + ".ib";
            gpuMesh.indexBuffer = resources.createBuffer(indexDesc);
        }
        return gpuMesh.vertexBuffer.valid() && gpuMesh.indexBuffer.valid();
    };

    std::vector<std::uint64_t> newMeshIds;
    newMeshIds.reserve(scene.meshes.size());
    for (std::size_t index = 0; index < scene.meshes.size(); ++index) {
        newMeshIds.push_back(idAt(scene.meshIds, index));
    }
    std::unordered_map<std::uint64_t, std::size_t> oldMeshById;
    for (std::size_t index = 0; index < m_meshes.size(); ++index) {
        oldMeshById.emplace(idAt(m_meshIds, index), index);
    }
    std::vector<GpuMesh> newMeshes(newMeshIds.size());
    std::vector<std::uint8_t> oldMeshUsed(m_meshes.size(), 0);
    std::vector<std::uint8_t> createdMeshes(newMeshIds.size(), 0);
    std::size_t createdMeshCount = 0;
    for (std::size_t index = 0; index < newMeshIds.size(); ++index) {
        const auto old = oldMeshById.find(newMeshIds[index]);
        if (old != oldMeshById.end() && oldMeshUsed[old->second] == 0) {
            newMeshes[index] = m_meshes[old->second];
            oldMeshUsed[old->second] = 1;
            continue;
        }

        if (!createMesh(scene.meshes[index], newMeshes[index])) {
            destroyMesh(newMeshes[index]);
            for (std::size_t rollback = 0; rollback < index; ++rollback) {
                if (createdMeshes[rollback] != 0) {
                    destroyMesh(newMeshes[rollback]);
                }
            }
            HBG_LOGE("material system: failed to create GPU buffers for mesh '{}'",
                     scene.meshes[index].name);
            return false;
        }
        createdMeshes[index] = 1;
        ++createdMeshCount;
    }
    for (std::size_t index = 0; index < m_meshes.size(); ++index) {
        if (oldMeshUsed[index] == 0) {
            destroyMesh(m_meshes[index]);
            ++m_stats.meshReleases;
        }
    }
    m_stats.meshUploads += createdMeshCount;
    m_meshes = std::move(newMeshes);
    m_meshIds = std::move(newMeshIds);

    std::vector<std::uint64_t> newMaterialIds;
    newMaterialIds.reserve(scene.materials.size());
    for (std::size_t index = 0; index < scene.materials.size(); ++index) {
        newMaterialIds.push_back(idAt(scene.materialIds, index));
    }
    std::unordered_map<std::uint64_t, std::size_t> oldMaterialById;
    for (std::size_t index = 0; index < m_materials.size(); ++index) {
        oldMaterialById.emplace(idAt(m_materialIds, index), index);
    }
    std::vector<GpuMaterial> newMaterials(newMaterialIds.size());
    std::vector<std::uint8_t> oldMaterialUsed(m_materials.size(), 0);
    const auto buildMaterial = [&](const asset::Material& material) {
        GpuMaterial gpuMaterial;
        gpuMaterial.baseColorTexture =
            textureForImage(resources, scene, material.baseColorTexture, true, false);
        gpuMaterial.metallicRoughnessTexture =
            textureForImage(resources, scene, material.metallicRoughnessTexture, false, false);
        gpuMaterial.normalTexture =
            textureForImage(resources, scene, material.normalTexture, false, true);
        gpuMaterial.occlusionTexture =
            textureForImage(resources, scene, material.occlusionTexture, false, false);
        gpuMaterial.emissiveTexture =
            textureForImage(resources, scene, material.emissiveTexture, true, false);
        gpuMaterial.dependencyKey = materialDependencyKey(scene, material);

        Vec4 baseColorFactor = material.baseColorFactor;
        float alphaCutoff = material.alphaCutoff;
        if (material.alphaMode == asset::AlphaMode::Mask) {
            const float remapMin = std::min(material.alphaRemapMin, material.alphaRemapMax);
            const float remapMax = std::max(material.alphaRemapMin, material.alphaRemapMax);
            alphaCutoff -= remapMin * baseColorFactor.w;
            baseColorFactor.w *= remapMax - remapMin;
        }
        gpuMaterial.uniforms.baseColorFactor = baseColorFactor;
        gpuMaterial.uniforms.metallicRoughness =
            Vec4(material.metallic, material.roughness, material.normalScale, alphaCutoff);
        gpuMaterial.uniforms.emissiveFactor =
            Vec4(material.emissiveFactor.x * material.emissiveStrength,
                 material.emissiveFactor.y * material.emissiveStrength,
                 material.emissiveFactor.z * material.emissiveStrength, material.occlusionStrength);

        uint32_t variant = shader::MaterialVariantNone;
        if (material.normalTexture.valid()) {
            variant |= shader::MaterialVariantNormalMap;
        }
        if (material.metallicRoughnessTexture.valid() || material.occlusionTexture.valid()) {
            variant |= shader::MaterialVariantMaskMap;
        }
        if (material.alphaMode == asset::AlphaMode::Mask) {
            variant |= shader::MaterialVariantAlphaClip;
        }
        if (material.doubleSided) {
            variant |= shader::MaterialVariantDoubleSided;
        }
        if (material.alphaMode == asset::AlphaMode::Blend) {
            variant |= shader::MaterialVariantTransparent;
        }
        gpuMaterial.variantKey = variant;
        return gpuMaterial;
    };
    for (std::size_t index = 0; index < newMaterialIds.size(); ++index) {
        const asset::Material& material = scene.materials[index];
        const std::uint64_t dependencyKey = materialDependencyKey(scene, material);
        const auto old = oldMaterialById.find(newMaterialIds[index]);
        if (old != oldMaterialById.end() && oldMaterialUsed[old->second] == 0 &&
            m_materials[old->second].dependencyKey == dependencyKey) {
            newMaterials[index] = m_materials[old->second];
            oldMaterialUsed[old->second] = 1;
            continue;
        }
        newMaterials[index] = buildMaterial(material);
        ++m_stats.materialUploads;
    }
    for (std::size_t index = 0; index < m_materials.size(); ++index) {
        if (oldMaterialUsed[index] == 0) {
            ++m_stats.materialReleases;
        }
    }
    m_materials = std::move(newMaterials);
    m_materialIds = std::move(newMaterialIds);

    if (imagesChanged || m_decals.size() != scene.decals.size()) {
        const auto textureForDecal = [&](int imageIndex, bool srgb, bool normalMap) {
            if (imageIndex < 0) {
                return gfx::TextureHandle{};
            }
            asset::TextureRef ref;
            ref.imageIndex = imageIndex;
            return textureForImage(resources, scene, ref, srgb, normalMap);
        };
        m_decals.clear();
        m_decals.reserve(scene.decals.size());
        for (const render::Decal& decal : scene.decals) {
            GpuDecalTextures textures;
            textures.albedo = textureForDecal(decal.albedoImage, true, false);
            textures.normal = textureForDecal(decal.normalImage, false, true);
            textures.mask = textureForDecal(decal.maskImage, false, false);
            m_decals.push_back(textures);
        }
    }

    m_imageCount = scene.images.size();
    if (m_meshes.size() != oldMeshCount || m_materials.size() != oldMaterialCount ||
        m_decals.size() != oldDecalCount || m_imageCount != oldImageCount) {
        HBG_LOGI("material system: synced assets (meshes={}, materials={}, images={}, decals={})",
                 m_meshes.size(), m_materials.size(), m_imageCount, m_decals.size());
    }
    return true;
}

void MaterialSystem::releaseTexturesForImage(gfx::ResourceManager& resources,
                                             const std::uint64_t imageId) {
    for (auto it = m_textureCache.begin(); it != m_textureCache.end();) {
        if (textureCacheImageId(it->first) != imageId) {
            ++it;
            continue;
        }
        if (it->second.valid()) {
            resources.destroyTexture(it->second);
            ++m_stats.textureReleases;
        }
        it = m_textureCache.erase(it);
    }
}

bool MaterialSystem::ensureWireframeBuffers(gfx::ResourceManager& resources, const RenderScene& scene) {
    if (m_meshes.size() != scene.meshes.size()) {
        return false;
    }

    for (std::size_t meshIndex = 0; meshIndex < m_meshes.size(); ++meshIndex) {
        GpuMesh& gpuMesh = m_meshes[meshIndex];
        const asset::Mesh& mesh = scene.meshes[meshIndex];
        if (gpuMesh.wireframeIndexBuffer.valid() || mesh.indices.empty()) {
            continue;
        }

        WireframeIndexData wireframe = buildWireframeIndexData(mesh);
        if (wireframe.indices.empty()) {
            continue;
        }

        gfx::BufferDesc desc;
        desc.type = gfx::BufferType::Index;
        desc.data = wireframe.indices.data();
        desc.size = static_cast<uint32_t>(wireframe.indices.size() * sizeof(uint32_t));
        desc.count = static_cast<uint32_t>(wireframe.indices.size());
        desc.flags = BGFX_BUFFER_INDEX32;
        desc.name = mesh.name + ".wire.ib";
        gpuMesh.wireframeIndexBuffer = resources.createBuffer(desc);
        gpuMesh.wireframeIndexCount = static_cast<uint32_t>(wireframe.indices.size());
        gpuMesh.wireframeRanges = std::move(wireframe.ranges);
        if (!gpuMesh.wireframeIndexBuffer.valid()) {
            HBG_LOGE("material system: failed to create wireframe index buffer for '{}'", mesh.name);
            return false;
        }
    }
    return true;
}

gfx::TextureHandle MaterialSystem::imageTexture(const RenderScene& scene, int imageIndex, bool srgb,
                                                bool normalMap) {
    asset::TextureRef ref;
    ref.imageIndex = imageIndex;
    ref.uvSet = 0;
    return textureForImage(*m_resources, scene, ref, srgb, normalMap);
}

gfx::TextureHandle MaterialSystem::textureForImage(gfx::ResourceManager& resources, const RenderScene& scene,
                                                   const asset::TextureRef& ref, bool srgb, bool normalMap) {
    if (!ref.valid() || static_cast<std::size_t>(ref.imageIndex) >= scene.images.size()) {
        return normalMap ? m_normalFlat : (srgb ? m_whiteSrgb : m_whiteLinear);
    }

    const std::uint64_t imageId =
        sceneImageId(scene, static_cast<std::size_t>(ref.imageIndex));
    if (imageId == 0) {
        return normalMap ? m_normalFlat : (srgb ? m_whiteSrgb : m_whiteLinear);
    }

    const uint64_t key = textureCacheKey(imageId, srgb, normalMap);
    const auto cached = m_textureCache.find(key);
    if (cached != m_textureCache.end()) {
        return cached->second;
    }

    const asset::ImageAsset& image = scene.images[static_cast<std::size_t>(ref.imageIndex)];
    const gfx::TextureHandle texture =
        asset::TextureLoader::createTexture(resources, image, srgb, image.name);
    if (!texture.valid()) {
        HBG_LOGW("material system: failed to upload image '{}', using fallback", image.name);
        return normalMap ? m_normalFlat : (srgb ? m_whiteSrgb : m_whiteLinear);
    }
    m_textureCache.emplace(key, texture);
    ++m_stats.textureUploads;
    return texture;
}

void MaterialSystem::shutdown(gfx::ResourceManager& resources) {
    for (const auto& [key, texture] : m_textureCache) {
        (void)key;
        if (texture.valid()) {
            resources.destroyTexture(texture);
        }
    }
    m_textureCache.clear();

    if (m_normalFlat.valid()) {
        resources.destroyTexture(m_normalFlat);
    }
    if (m_whiteLinear.valid()) {
        resources.destroyTexture(m_whiteLinear);
    }
    if (m_whiteSrgb.valid()) {
        resources.destroyTexture(m_whiteSrgb);
    }
    m_normalFlat = {};
    m_whiteLinear = {};
    m_whiteSrgb = {};

    for (GpuMesh& mesh : m_meshes) {
        if (mesh.wireframeIndexBuffer.valid()) {
            resources.destroyBuffer(mesh.wireframeIndexBuffer);
        }
        if (mesh.indexBuffer.valid()) {
            resources.destroyBuffer(mesh.indexBuffer);
        }
        if (mesh.vertexBuffer.valid()) {
            resources.destroyBuffer(mesh.vertexBuffer);
        }
    }
    m_meshes.clear();
    m_meshIds.clear();

    m_samplers.shutdown(resources);
    m_materials.clear();
    m_materialIds.clear();
    m_imageIds.clear();
    m_decals.clear();
    m_resources = nullptr;
}

} // namespace hbg::render
