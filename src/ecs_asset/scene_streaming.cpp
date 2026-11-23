#include "ecs_asset/scene_streaming.h"

#include "ecs_asset/scene_importer.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <exception>
#include <fstream>
#include <utility>

namespace hbg::ecs_asset {
namespace {

using json = nlohmann::json;

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

std::string chunkName(const SceneChunkDesc& desc) {
    return desc.name.empty() ? desc.sidecar.stem().string() : desc.name;
}

} // namespace

bool loadSceneChunkFile(const SceneChunkDesc& desc, SceneChunk& chunk,
                        std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (desc.sidecar.empty()) {
        return setError(error, "scene chunk requires a sidecar path");
    }

    EcsSidecar sidecar;
    if (!loadEcsSidecar(desc.sidecar, sidecar, error)) {
        return false;
    }
    if (!sidecar.lightmaps.empty()) {
        return setError(error, "streaming chunks cannot own lightmaps; use scene-level lightmaps");
    }
    if (sidecar.instanceGroups.empty()) {
        return setError(error, "scene chunk has no instance groups");
    }

    SceneChunk loaded;
    loaded.name = chunkName(desc);
    if (loaded.name.empty()) {
        return setError(error, "scene chunk requires a name");
    }
    loaded.probes = std::move(sidecar.probes);
    loaded.instanceGroups = std::move(sidecar.instanceGroups);
    loaded.instanceBlobs.reserve(loaded.instanceGroups.size());

    const std::filesystem::path baseDirectory = desc.sidecar.parent_path();
    for (const InstanceGroup& group : loaded.instanceGroups) {
        const std::filesystem::path transformsPath =
            group.transforms.is_absolute() ? group.transforms
                                           : baseDirectory / group.transforms;
        InstanceBlob blob;
        if (!loadInstanceBlob(transformsPath, blob, error)) {
            return false;
        }
        loaded.instanceBlobs.push_back(std::move(blob));
    }

    chunk = std::move(loaded);
    return true;
}

bool loadSceneChunkManifest(const std::filesystem::path& path,
                            std::vector<SceneChunkDesc>& chunks,
                            std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    chunks.clear();

    std::ifstream file(path, std::ios::binary);
    if (!file.good()) {
        return setError(error, "failed to open streaming manifest: " + path.string());
    }

    json document;
    try {
        file >> document;
    } catch (const std::exception& exception) {
        return setError(error, "failed to parse streaming manifest: " +
                                   std::string(exception.what()));
    }
    if (!document.is_object()) {
        return setError(error, "streaming manifest must be an object");
    }

    const auto entries = document.find("chunks");
    if (entries == document.end() || !entries->is_array()) {
        return setError(error, "streaming manifest requires a chunks array");
    }

    const std::filesystem::path baseDirectory = path.parent_path();
    for (const json& value : *entries) {
        if (!value.is_object()) {
            return setError(error, "streaming manifest chunks entries must be objects");
        }
        const auto name = value.find("name");
        const auto sidecar = value.find("sidecar");
        if (name == value.end() || !name->is_string() || name->get<std::string>().empty()) {
            return setError(error, "streaming manifest chunk requires a non-empty name");
        }
        if (sidecar == value.end() || !sidecar->is_string() ||
            sidecar->get<std::string>().empty()) {
            return setError(error, "streaming manifest chunk requires a non-empty sidecar");
        }

        SceneChunkDesc desc;
        desc.name = name->get<std::string>();
        const std::filesystem::path sidecarPath = sidecar->get<std::string>();
        desc.sidecar = sidecarPath.is_absolute() ? sidecarPath
                                                 : baseDirectory / sidecarPath;
        const bool duplicate = std::any_of(
            chunks.begin(), chunks.end(),
            [&desc](const SceneChunkDesc& existing) { return existing.name == desc.name; });
        if (duplicate) {
            return setError(error, "streaming manifest contains duplicate chunk name: " +
                                       desc.name);
        }
        chunks.push_back(std::move(desc));
    }

    if (chunks.empty()) {
        return setError(error, "streaming manifest contains no chunks");
    }
    return true;
}

SceneStreamer::SceneStreamer(ecs::World& world, const AssetRegistry& assets)
    : m_world(world), m_assets(assets) {}

SceneStreamer::~SceneStreamer() {
    for (auto& [name, entry] : m_entries) {
        (void)name;
        if (entry.future.valid()) {
            entry.future.wait();
        }
        destroyEntities(entry);
    }
}

bool SceneStreamer::load(SceneChunk chunk, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (chunk.name.empty()) {
        return setError(error, "scene chunk requires a name");
    }
    if (chunk.instanceGroups.size() != chunk.instanceBlobs.size()) {
        return setError(error, "scene chunk groups and blobs have different sizes");
    }

    auto it = m_entries.find(chunk.name);
    if (it != m_entries.end()) {
        Entry& existing = it->second;
        if (existing.state == SceneChunkState::Loaded) {
            ++existing.refCount;
            return true;
        }
        if (existing.state == SceneChunkState::Loading) {
            return setError(error, "scene chunk is already loading: " + chunk.name);
        }
        if (existing.state == SceneChunkState::Failed) {
            existing.state = SceneChunkState::NotLoaded;
            existing.refCount = 0;
            existing.error.clear();
            existing.entities.clear();
            existing.sidecar.clear();
        }
    }

    Entry& entry = m_entries[chunk.name];
    entry.sidecar.clear();
    entry.state = SceneChunkState::Loading;
    entry.refCount = 1;
    entry.error.clear();
    entry.entities.clear();

    if (!importChunk(entry, std::move(chunk), error)) {
        entry.state = SceneChunkState::Failed;
        entry.refCount = 0;
        entry.error = error != nullptr ? *error : "scene chunk import failed";
        return false;
    }

    entry.state = SceneChunkState::Loaded;
    return true;
}

bool SceneStreamer::loadFile(SceneChunkDesc desc, std::string* error) {
    SceneChunk chunk;
    if (!loadSceneChunkFile(desc, chunk, error)) {
        return false;
    }
    return load(std::move(chunk), error);
}

bool SceneStreamer::requestLoad(SceneChunkDesc desc, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (desc.sidecar.empty()) {
        return setError(error, "scene chunk requires a sidecar path");
    }

    const std::string name = chunkName(desc);
    if (name.empty()) {
        return setError(error, "scene chunk requires a name");
    }

    auto it = m_entries.find(name);
    if (it != m_entries.end()) {
        Entry& existing = it->second;
        if (existing.state == SceneChunkState::Loaded ||
            existing.state == SceneChunkState::Loading) {
            if (existing.sidecar != desc.sidecar) {
                return setError(error, "scene chunk name is already bound to another sidecar: " +
                                           name);
            }
            ++existing.refCount;
            return true;
        }
        existing.entities.clear();
        existing.error.clear();
        existing.refCount = 0;
    }

    Entry& entry = m_entries[name];
    entry.sidecar = desc.sidecar;
    entry.state = SceneChunkState::Loading;
    entry.refCount = 1;
    entry.error.clear();
    entry.entities.clear();
    try {
        entry.future = std::async(
            std::launch::async, [desc = std::move(desc)]() mutable {
                PreparedChunk prepared;
                prepared.ok = loadSceneChunkFile(desc, prepared.chunk, &prepared.error);
                return prepared;
            });
    } catch (const std::exception& exception) {
        entry.state = SceneChunkState::Failed;
        entry.refCount = 0;
        entry.error = "failed to start scene chunk load: " + std::string(exception.what());
        return setError(error, entry.error);
    }
    return true;
}

bool SceneStreamer::poll(std::string* error) {
    if (error != nullptr) {
        error->clear();
    }

    bool success = true;
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        Entry& entry = it->second;
        if (entry.state != SceneChunkState::Loading || !entry.future.valid()) {
            ++it;
            continue;
        }
        if (entry.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++it;
            continue;
        }

        PreparedChunk prepared;
        try {
            prepared = entry.future.get();
        } catch (const std::exception& exception) {
            entry.state = SceneChunkState::Failed;
            entry.refCount = 0;
            entry.error = "scene chunk load failed: " + std::string(exception.what());
            if (error != nullptr) {
                *error = entry.error;
            }
            success = false;
            ++it;
            continue;
        }

        if (entry.refCount == 0) {
            it = m_entries.erase(it);
            continue;
        }
        if (!prepared.ok) {
            entry.state = SceneChunkState::Failed;
            entry.refCount = 0;
            entry.error = prepared.error;
            if (error != nullptr) {
                *error = entry.error;
            }
            success = false;
            ++it;
            continue;
        }
        if (!importChunk(entry, std::move(prepared.chunk), error)) {
            entry.state = SceneChunkState::Failed;
            entry.refCount = 0;
            entry.error = error != nullptr ? *error : "scene chunk import failed";
            if (error != nullptr) {
                *error = entry.error;
            }
            success = false;
            ++it;
            continue;
        }
        entry.state = SceneChunkState::Loaded;
        ++it;
    }
    return success;
}

bool SceneStreamer::release(std::string_view name, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    auto it = m_entries.find(std::string(name));
    if (it == m_entries.end() || it->second.refCount == 0) {
        return setError(error, "scene chunk is not acquired: " + std::string(name));
    }

    Entry& entry = it->second;
    --entry.refCount;
    if (entry.refCount != 0) {
        return true;
    }
    if (entry.state == SceneChunkState::Loading) {
        return true;
    }

    destroyEntities(entry);
    m_entries.erase(it);
    return true;
}

SceneChunkState SceneStreamer::state(const std::string_view name) const noexcept {
    const auto it = m_entries.find(std::string(name));
    return it == m_entries.end() ? SceneChunkState::NotLoaded : it->second.state;
}

std::size_t SceneStreamer::refCount(const std::string_view name) const noexcept {
    const auto it = m_entries.find(std::string(name));
    return it == m_entries.end() ? 0 : it->second.refCount;
}

std::size_t SceneStreamer::entityCount(const std::string_view name) const noexcept {
    const auto it = m_entries.find(std::string(name));
    return it == m_entries.end() ? 0 : it->second.entities.size();
}

std::vector<std::string> SceneStreamer::chunkNames() const {
    std::vector<std::string> names;
    names.reserve(m_entries.size());
    for (const auto& [name, entry] : m_entries) {
        (void)entry;
        names.push_back(name);
    }
    return names;
}

SceneStreamerStats SceneStreamer::stats() const noexcept {
    SceneStreamerStats result;
    for (const auto& [name, entry] : m_entries) {
        (void)name;
        switch (entry.state) {
        case SceneChunkState::Loaded:
            ++result.loadedChunks;
            result.entities += entry.entities.size();
            break;
        case SceneChunkState::Loading:
            ++result.loadingChunks;
            break;
        case SceneChunkState::Failed:
            ++result.failedChunks;
            break;
        case SceneChunkState::NotLoaded:
            break;
        }
    }
    return result;
}

bool SceneStreamer::importChunk(Entry& entry, SceneChunk&& chunk, std::string* error) {
    for (std::size_t index = 0; index < chunk.instanceGroups.size(); ++index) {
        if (!importInstanceGroup(m_world, m_assets, chunk.instanceGroups[index],
                                 chunk.instanceBlobs[index], error, &chunk.probes,
                                 &entry.entities)) {
            destroyEntities(entry);
            return false;
        }
    }
    return true;
}

void SceneStreamer::destroyEntities(Entry& entry) noexcept {
    for (const entt::entity entity : entry.entities) {
        m_world.destroy(entity);
    }
    entry.entities.clear();
}

} // namespace hbg::ecs_asset
