#pragma once

#include "ecs/world.h"
#include "ecs_asset/asset_registry.h"
#include "ecs_asset/instance_blob.h"
#include "ecs_asset/sidecar.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <future>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace hbg::ecs_asset {

struct SceneChunk {
    std::string name;
    std::vector<InstanceGroup> instanceGroups;
    std::vector<InstanceBlob> instanceBlobs;
    ecs_lighting::ProbeSet probes;
};

struct SceneChunkDesc {
    std::string name;
    std::filesystem::path sidecar;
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
    std::size_t failedChunks = 0;
    std::size_t entities = 0;
};

bool loadSceneChunkFile(const SceneChunkDesc& desc, SceneChunk& chunk,
                        std::string* error = nullptr);
bool loadSceneChunkManifest(const std::filesystem::path& path,
                            std::vector<SceneChunkDesc>& chunks,
                            std::string* error = nullptr);

class SceneStreamer {
public:
    SceneStreamer(ecs::World& world, const AssetRegistry& assets);
    ~SceneStreamer();

    SceneStreamer(const SceneStreamer&) = delete;
    SceneStreamer& operator=(const SceneStreamer&) = delete;

    bool load(SceneChunk chunk, std::string* error = nullptr);
    bool loadFile(SceneChunkDesc desc, std::string* error = nullptr);
    bool requestLoad(SceneChunkDesc desc, std::string* error = nullptr);
    bool poll(std::string* error = nullptr);
    bool release(std::string_view name, std::string* error = nullptr);

    SceneChunkState state(std::string_view name) const noexcept;
    std::size_t refCount(std::string_view name) const noexcept;
    std::size_t entityCount(std::string_view name) const noexcept;
    std::vector<std::string> chunkNames() const;
    SceneStreamerStats stats() const noexcept;

private:
    struct PreparedChunk {
        bool ok = false;
        SceneChunk chunk;
        std::string error;
    };

    struct Entry {
        std::filesystem::path sidecar;
        SceneChunkState state = SceneChunkState::NotLoaded;
        std::uint32_t refCount = 0;
        std::string error;
        std::vector<entt::entity> entities;
        std::future<PreparedChunk> future;
    };

    bool importChunk(Entry& entry, SceneChunk&& chunk, std::string* error);
    void destroyEntities(Entry& entry) noexcept;

    ecs::World& m_world;
    const AssetRegistry& m_assets;
    std::map<std::string, Entry> m_entries;
};

} // namespace hbg::ecs_asset
