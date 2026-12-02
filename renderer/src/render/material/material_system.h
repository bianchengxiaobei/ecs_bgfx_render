#pragma once

#include "asset/material.h"
#include "gfx/buffer.h"
#include "gfx/generated/uniforms.h"
#include "gfx/resource_manager.h"
#include "gfx/texture.h"
#include "render/scene/render_scene.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace hbg::render {

gfx::VertexLayout meshVertexLayout();

struct GpuMesh {
    struct WireframeRange {
        uint32_t indexOffset = 0;
        uint32_t indexCount = 0;
    };

    gfx::BufferHandle vertexBuffer;
    gfx::BufferHandle indexBuffer;
    gfx::BufferHandle wireframeIndexBuffer;
    uint32_t wireframeIndexCount = 0;
    std::vector<WireframeRange> wireframeRanges;
};

struct WireframeIndexData {
    std::vector<uint32_t> indices;
    std::vector<GpuMesh::WireframeRange> ranges;
};

WireframeIndexData buildWireframeIndexData(const asset::Mesh& mesh);

struct GpuMaterial {
    gfx::TextureHandle baseColorTexture;
    gfx::TextureHandle metallicRoughnessTexture;
    gfx::TextureHandle normalTexture;
    gfx::TextureHandle occlusionTexture;
    gfx::TextureHandle emissiveTexture;
    gfx::generated::MaterialUniforms uniforms;
    uint64_t variantKey = 0;
    uint64_t dependencyKey = 0;
};

struct MaterialSystemStats {
    std::size_t meshUploads = 0;
    std::size_t meshReleases = 0;
    std::size_t materialUploads = 0;
    std::size_t materialReleases = 0;
    std::size_t textureUploads = 0;
    std::size_t textureReleases = 0;
};

struct GpuDecalTextures {
    gfx::TextureHandle albedo;
    gfx::TextureHandle normal;
    gfx::TextureHandle mask;
};

struct MaterialSamplers {
    gfx::UniformHandle baseColorMap;
    gfx::UniformHandle metallicRoughnessMap;
    gfx::UniformHandle normalMap;
    gfx::UniformHandle occlusionMap;
    gfx::UniformHandle emissiveMap;

    bool init(gfx::ResourceManager& resources);
    void shutdown(gfx::ResourceManager& resources);
};

class MaterialSystem {
  public:
    MaterialSystem() = default;
    ~MaterialSystem() = default;

    MaterialSystem(const MaterialSystem&) = delete;
    MaterialSystem& operator=(const MaterialSystem&) = delete;

    bool init(gfx::ResourceManager& resources, const RenderScene& scene);
    bool sync(gfx::ResourceManager& resources, const RenderScene& scene);
    bool ensureWireframeBuffers(gfx::ResourceManager& resources, const RenderScene& scene);
    void shutdown(gfx::ResourceManager& resources);

    const std::vector<GpuMesh>& meshes() const { return m_meshes; }
    const std::vector<GpuMaterial>& materials() const { return m_materials; }
    const std::vector<GpuDecalTextures>& decals() const { return m_decals; }
    const MaterialSamplers& samplers() const { return m_samplers; }
    gfx::TextureHandle imageTexture(const RenderScene& scene, int imageIndex, bool srgb = true,
                                    bool normalMap = false);
    const MaterialSystemStats& stats() const { return m_stats; }

  private:
    void releaseTexturesForImage(gfx::ResourceManager& resources, std::uint64_t imageId);
    gfx::TextureHandle textureForImage(gfx::ResourceManager& resources, const RenderScene& scene,
                                       const asset::TextureRef& ref, bool srgb, bool normalMap);

    gfx::ResourceManager* m_resources = nullptr;
    std::vector<GpuMesh> m_meshes;
    std::vector<std::uint64_t> m_meshIds;
    std::vector<GpuMaterial> m_materials;
    std::vector<std::uint64_t> m_materialIds;
    std::vector<std::uint64_t> m_imageIds;
    std::vector<std::uint64_t> m_imageRevisions;
    std::vector<GpuDecalTextures> m_decals;
    std::unordered_map<uint64_t, gfx::TextureHandle> m_textureCache;
    MaterialSamplers m_samplers;
    gfx::TextureHandle m_whiteSrgb;
    gfx::TextureHandle m_whiteLinear;
    gfx::TextureHandle m_normalFlat;
    MaterialSystemStats m_stats;
    std::size_t m_imageCount = 0;
};

} // namespace hbg::render
