#pragma once

#include "ecs/world.h"
#include "ecs_asset/asset_registry.h"
#include "ecs_asset/instance_blob.h"
#include "ecs_asset/priority_task_pool.h"
#include "ecs_asset/sidecar.h"
#include "render/scene/render_scene.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace hbg::ecs_asset {

struct SceneAssetPack {
    std::string name;
    std::filesystem::path source;
    std::uint64_t sourceVersion = 0;
    render::RenderScene scene;
};

struct SceneChunk {
    std::string name;
    std::vector<InstanceGroup> instanceGroups;
    std::vector<InstanceBlob> instanceBlobs;
    std::vector<SceneAssetPack> assetPacks;
    std::vector<LODGroup> lodGroups;
    asset::LightmapSet lightmaps;
    ecs_lighting::ProbeSet probes;
    std::vector<ecs_lighting::LightProbeVolume> probeVolumes;
};

struct SceneChunkDesc {
    std::string name;
    std::filesystem::path sidecar;
};

struct SceneStreamerOptions {
    unsigned workerCount = 0;
};

enum class SceneChunkState {
    NotLoaded,
    Loading,
    Loaded,
    Failed,
};

struct SceneStreamerStats {
    std::size_t loadedChunks = 0;
    std::size_t loadingChunks = 0;
    std::size_t queuedLoads = 0;
    std::size_t activeLoads = 0;
    std::size_t failedChunks = 0;
    std::size_t entities = 0;
    std::size_t lodGroups = 0;
    std::size_t lightmapChunks = 0;
    std::size_t lightmapSets = 0;
    std::size_t lightmapLayers = 0;
    std::size_t lightmapDirectionLayers = 0;
    std::size_t lightmapShadowMaskLayers = 0;
    std::size_t assetLeases = 0;
    std::size_t packAssets = 0;
    std::size_t cachedAssetPacks = 0;
};

bool loadSceneChunkFile(const SceneChunkDesc& desc, SceneChunk& chunk,
                        std::string* error = nullptr);
bool loadSceneChunkManifest(const std::filesystem::path& path,
                            std::vector<SceneChunkDesc>& chunks,
                            std::string* error = nullptr);

class SceneStreamer {
public:
    SceneStreamer(ecs::World& world, AssetRegistry& assets,
                  SceneStreamerOptions options = {});
    ~SceneStreamer();

    SceneStreamer(const SceneStreamer&) = delete;
    SceneStreamer& operator=(const SceneStreamer&) = delete;

    bool load(SceneChunk chunk, std::string* error = nullptr);
    bool loadFile(SceneChunkDesc desc, std::string* error = nullptr);
    bool requestLoad(SceneChunkDesc desc, std::string* error = nullptr);
    bool requestLoad(SceneChunkDesc desc, int priority, std::string* error = nullptr);
    bool cancelLoad(std::string_view name, std::string* error = nullptr);
    bool setLoadPriority(std::string_view name, int priority, std::string* error = nullptr);
    bool poll(std::string* error = nullptr);
    bool release(std::string_view name, std::string* error = nullptr);
    bool evictAssetPack(std::string_view chunkName, std::string* error = nullptr);

    SceneChunkState state(std::string_view name) const noexcept;
    std::size_t refCount(std::string_view name) const noexcept;
    std::size_t entityCount(std::string_view name) const noexcept;
    std::vector<std::string> chunkNames() const;
    SceneStreamerStats stats() const noexcept;
    const std::vector<asset::LightmapSet>& lightmapSets() const noexcept {
        return m_lightmapSets;
    }
    std::uint64_t lightmapRevision() const noexcept { return m_lightmapRevision; }

private:
    struct PreparedChunk {
        bool ok = false;
        SceneChunk chunk;
        std::string error;
    };

    struct AsyncLoad {
        std::mutex mutex;
        PreparedChunk prepared;
        bool ready = false;
        bool canceled = false;
    };

    struct AssetPackAssets {
        std::map<std::string, MeshHandle> meshes;
        std::map<std::string, MaterialHandle> materials;
        std::vector<MeshHandle> ownedMeshes;
        std::vector<MaterialHandle> ownedMaterials;
        std::vector<TextureHandle> ownedTextures;
        std::string signature;
        bool ownsAssets = false;
    };

    struct Entry {
        std::filesystem::path sidecar;
        SceneChunkState state = SceneChunkState::NotLoaded;
        std::uint32_t refCount = 0;
        std::string error;
        std::vector<entt::entity> entities;
        std::vector<entt::entity> lodGroupEntities;
        std::vector<MeshHandle> meshLeases;
        std::vector<MaterialHandle> materialLeases;
        std::vector<TextureHandle> textureLeases;
        std::uint32_t lightmapSet = 0;
        std::uint32_t lightmapLayerCount = 0;
        int loadPriority = 0;
        PriorityTaskPool::Handle load;
        std::shared_ptr<AsyncLoad> async;
    };

    bool importChunk(Entry& entry, SceneChunk&& chunk, std::string* error);
    bool importAssetPacks(const std::string& chunkName, const SceneChunk& chunk,
                          const AssetPackAssets*& assets, std::string* error);
    bool resolveGroupAsset(const InstanceGroup& group, const AssetPackAssets& packs,
                           MeshHandle& mesh, MaterialHandle& material,
                           std::string* error) const;
    bool collectAssetLeases(const std::vector<MeshHandle>& meshes,
                            const std::vector<MaterialHandle>& materials, Entry& entry,
                            std::string* error) const;
    bool appendChunkLightmaps(Entry& entry, asset::LightmapSet& lightmaps,
                              std::string* error);
    void removeChunkLightmaps(Entry& entry) noexcept;
    void acquireAssetLeases(Entry& entry);
    void clearAssetLeases(Entry& entry) noexcept;
    void releaseAssetLeases(Entry& entry) noexcept;
    void acquireAssetPackOwnership(AssetPackAssets& assets) noexcept;
    void releaseAssetPackOwnership(AssetPackAssets& assets) noexcept;
    void releaseCachedAssetPackOwnership(std::string_view chunkName) noexcept;
    void releaseAssetPackAssets(AssetPackAssets& assets) noexcept;
    void destroyEntities(Entry& entry) noexcept;

    ecs::World& m_world;
    AssetRegistry& m_assets;
    std::map<std::string, Entry> m_entries;
    std::map<std::string, AssetPackAssets> m_packCache;
    std::vector<asset::LightmapSet> m_lightmapSets;
    std::vector<std::uint64_t> m_lightmapSetHashes;
    std::vector<std::uint32_t> m_lightmapSetRefs;
    std::uint64_t m_lightmapRevision = 0;
    std::uint64_t m_assetGeneration = 0;
    PriorityTaskPool m_loadPool;
};

} // namespace hbg::ecs_asset
