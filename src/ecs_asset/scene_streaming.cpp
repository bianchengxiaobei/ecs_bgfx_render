#include "ecs_asset/scene_streaming.h"

#include "asset/gltf_loader.h"
#include "ecs/components.h"
#include "ecs_asset/scene_importer.h"
#include "ecs_lighting/lightmap.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <exception>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <system_error>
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

template <typename Handle>
void appendUnique(std::vector<Handle>& handles, const Handle handle) {
    if (std::find(handles.begin(), handles.end(), handle) == handles.end()) {
        handles.push_back(handle);
    }
}

std::string sceneMeshName(const render::RenderScene& scene, const std::size_t index) {
    return scene.meshes[index].name.empty() ? "Mesh" + std::to_string(index)
                                            : scene.meshes[index].name;
}

std::string sceneMaterialName(const render::RenderScene& scene, const std::size_t index) {
    return scene.materials[index].name.empty() ? "Material" + std::to_string(index)
                                               : scene.materials[index].name;
}

std::uint64_t hashCombine(const std::uint64_t hash, const std::uint64_t value) {
    return hash ^ (value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2));
}

std::uint64_t hashText(const std::string_view text) {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (const char character : text) {
        hash = hashCombine(hash, static_cast<unsigned char>(character));
    }
    return hash;
}

std::uint64_t hashLightmapSet(const asset::LightmapSet& set) {
    return set.contentHashValid ? set.contentHash
                                : asset::computeLightmapSetContentHash(set);
}

bool sameLightmapImage(const asset::ImageAsset& lhs, const asset::ImageAsset& rhs) {
    return lhs.width == rhs.width && lhs.height == rhs.height &&
           lhs.format == rhs.format && lhs.pixels == rhs.pixels;
}

bool sameLightmapSet(const asset::LightmapSet& lhs, const asset::LightmapSet& rhs) {
    if (lhs.colors.size() != rhs.colors.size() ||
        lhs.directions.size() != rhs.directions.size() ||
        lhs.shadowMasks.size() != rhs.shadowMasks.size()) {
        return false;
    }
    for (std::size_t index = 0; index < lhs.colors.size(); ++index) {
        if (!sameLightmapImage(lhs.colors[index], rhs.colors[index])) {
            return false;
        }
    }
    for (std::size_t index = 0; index < lhs.directions.size(); ++index) {
        if (!sameLightmapImage(lhs.directions[index], rhs.directions[index])) {
            return false;
        }
    }
    for (std::size_t index = 0; index < lhs.shadowMasks.size(); ++index) {
        if (!sameLightmapImage(lhs.shadowMasks[index], rhs.shadowMasks[index])) {
            return false;
        }
    }
    return true;
}

std::uint64_t sourceFileVersion(const std::filesystem::path& path) {
    std::error_code error;
    const auto writeTime = std::filesystem::last_write_time(path, error);
    if (error) {
        return 0;
    }
    const auto size = std::filesystem::file_size(path, error);
    if (error) {
        return 0;
    }
    return hashCombine(static_cast<std::uint64_t>(writeTime.time_since_epoch().count()),
                       static_cast<std::uint64_t>(size));
}

std::string percentDecode(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '%' && index + 2 < text.size()) {
            const auto hexValue = [](const char character) -> int {
                if (character >= '0' && character <= '9') {
                    return character - '0';
                }
                if (character >= 'a' && character <= 'f') {
                    return character - 'a' + 10;
                }
                if (character >= 'A' && character <= 'F') {
                    return character - 'A' + 10;
                }
                return -1;
            };
            const int high = hexValue(text[index + 1]);
            const int low = hexValue(text[index + 2]);
            if (high >= 0 && low >= 0) {
                result.push_back(static_cast<char>((high << 4) | low));
                index += 2;
                continue;
            }
        }
        result.push_back(text[index]);
    }
    return result;
}

std::uint64_t assetSourceVersion(const std::filesystem::path& path) {
    std::uint64_t version = sourceFileVersion(path);
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](const char character) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    });
    if (version == 0 || extension != ".gltf") {
        return version;
    }

    std::ifstream file(path);
    if (!file.good()) {
        return version;
    }
    json document;
    try {
        file >> document;
    } catch (const std::exception&) {
        return version;
    }

    const auto addDependency = [&](const json& entry) {
        if (!entry.is_object()) {
            return;
        }
        const auto uri = entry.find("uri");
        if (uri == entry.end() || !uri->is_string()) {
            return;
        }
        const std::string value = uri->get<std::string>();
        if (value.empty() || value.starts_with("data:")) {
            return;
        }
        const std::filesystem::path dependency =
            std::filesystem::path(percentDecode(value)).is_absolute()
                ? std::filesystem::path(percentDecode(value))
                : path.parent_path() / percentDecode(value);
        version = hashCombine(version,
                              hashText(dependency.lexically_normal().generic_string()));
        version = hashCombine(version, sourceFileVersion(dependency));
    };

    for (const char* key : {"buffers", "images"}) {
        const auto array = document.find(key);
        if (array != document.end() && array->is_array()) {
            for (const json& entry : *array) {
                addDependency(entry);
            }
        }
    }
    return version;
}

std::string assetPackSignature(const SceneChunk& chunk) {
    std::string signature;
    for (const SceneAssetPack& pack : chunk.assetPacks) {
        signature += pack.name;
        signature.push_back('\n');
        signature += pack.source.generic_string();
        signature.push_back('\n');
        signature += std::to_string(pack.sourceVersion);
        signature.push_back('\n');
        signature += std::to_string(pack.scene.meshes.size());
        signature.push_back(':');
        for (const asset::Mesh& mesh : pack.scene.meshes) {
            signature += mesh.name;
            signature.push_back(',');
        }
        signature.push_back('\n');
        signature += std::to_string(pack.scene.materials.size());
        signature.push_back(':');
        for (const asset::Material& material : pack.scene.materials) {
            signature += material.name;
            signature.push_back(',');
        }
        signature.push_back('\n');
        signature += std::to_string(pack.scene.images.size());
        signature.push_back(':');
        for (const asset::ImageAsset& image : pack.scene.images) {
            signature += image.name;
            signature.push_back(',');
        }
        signature.push_back('\n');
    }
    return signature;
}

bool collectMaterialImages(const AssetRegistry& assets, const MaterialHandle materialHandle,
                           std::vector<TextureHandle>& images, std::string* error) {
    const asset::Material& material = assets.material(materialHandle);
    const asset::TextureRef references[] = {
        material.baseColorTexture, material.metallicRoughnessTexture,
        material.normalTexture, material.occlusionTexture, material.emissiveTexture};
    for (const asset::TextureRef& reference : references) {
        if (!reference.valid()) {
            continue;
        }
        if (static_cast<std::size_t>(reference.imageIndex) >= assets.imageCount()) {
            return setError(error, "streaming material '" + material.name +
                                       "' references an unknown image");
        }
        appendUnique(images, TextureHandle{static_cast<std::uint32_t>(reference.imageIndex)});
    }
    return true;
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
    if (sidecar.instanceGroups.empty()) {
        return setError(error, "scene chunk has no instance groups");
    }

    SceneChunk loaded;
    loaded.name = chunkName(desc);
    if (loaded.name.empty()) {
        return setError(error, "scene chunk requires a name");
    }
    loaded.probes = std::move(sidecar.probes);
    loaded.probeVolumes = std::move(sidecar.probeVolumes);
    loaded.instanceGroups = std::move(sidecar.instanceGroups);
    loaded.lodGroups = std::move(sidecar.lodGroups);

    const std::filesystem::path baseDirectory = desc.sidecar.parent_path();
    if (!ecs_lighting::loadLightmapSet(sidecar.lightmaps, baseDirectory, loaded.lightmaps,
                                       error)) {
        return false;
    }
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

    loaded.assetPacks.reserve(sidecar.assetPacks.size());
    for (const AssetPack& pack : sidecar.assetPacks) {
        const std::filesystem::path gltfPath =
            pack.gltf.is_absolute() ? pack.gltf : baseDirectory / pack.gltf;
        asset::GltfLoadResult result = asset::GltfLoader::load(gltfPath);
        if (!result.ok()) {
            return setError(error, "failed to load chunk asset pack '" + pack.name +
                                       "': " + result.error);
        }
        loaded.assetPacks.push_back(SceneAssetPack{pack.name, gltfPath,
                                                   assetSourceVersion(gltfPath),
                                                   std::move(*result.scene)});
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

SceneStreamer::SceneStreamer(ecs::World& world, AssetRegistry& assets,
                             const SceneStreamerOptions options)
    : m_world(world), m_assets(assets), m_loadPool(options.workerCount) {}

SceneStreamer::~SceneStreamer() {
    for (auto& [name, entry] : m_entries) {
        (void)name;
        if (entry.async != nullptr) {
            std::lock_guard lock(entry.async->mutex);
            entry.async->canceled = true;
            entry.async->prepared = {};
        }
        m_loadPool.cancel(entry.load);
        destroyEntities(entry);
        releaseAssetLeases(entry);
    }
    for (auto& [name, assets] : m_packCache) {
        (void)name;
        releaseAssetPackAssets(assets);
    }
    m_packCache.clear();
    m_lightmapSets.clear();
    m_lightmapSetHashes.clear();
    m_lightmapSetRefs.clear();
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

    const std::string key = chunk.name;
    auto it = m_entries.find(key);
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
            destroyEntities(existing);
            removeChunkLightmaps(existing);
            existing.sidecar.clear();
        }
    }

    Entry& entry = m_entries[key];
    entry.sidecar.clear();
    entry.state = SceneChunkState::Loading;
    entry.refCount = 1;
    entry.error.clear();
    entry.loadPriority = 0;
    entry.load = {};
    entry.async.reset();
    destroyEntities(entry);
    removeChunkLightmaps(entry);
    releaseAssetLeases(entry);

    if (!importChunk(entry, std::move(chunk), error)) {
        entry.state = SceneChunkState::Failed;
        entry.refCount = 0;
        entry.error = error != nullptr ? *error : "scene chunk import failed";
        releaseAssetLeases(entry);
        removeChunkLightmaps(entry);
        releaseCachedAssetPackOwnership(key);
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
    return requestLoad(std::move(desc), 0, error);
}

bool SceneStreamer::requestLoad(SceneChunkDesc desc, const int priority,
                                std::string* error) {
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
            if (existing.state == SceneChunkState::Loading &&
                priority > existing.loadPriority) {
                existing.loadPriority = priority;
                m_loadPool.reprioritize(existing.load, priority);
            }
            return true;
        }
        destroyEntities(existing);
        removeChunkLightmaps(existing);
        releaseAssetLeases(existing);
        existing.error.clear();
        existing.refCount = 0;
        existing.load = {};
        existing.async.reset();
    }

    Entry& entry = m_entries[name];
    entry.sidecar = desc.sidecar;
    entry.state = SceneChunkState::Loading;
    entry.refCount = 1;
    entry.error.clear();
    entry.loadPriority = priority;
    destroyEntities(entry);
    removeChunkLightmaps(entry);
    releaseAssetLeases(entry);
    try {
        const auto async = std::make_shared<AsyncLoad>();
        entry.async = async;
        entry.load = m_loadPool.submit(
            priority, [desc = std::move(desc), async]() mutable {
                PreparedChunk prepared;
                try {
                    prepared.ok =
                        loadSceneChunkFile(desc, prepared.chunk, &prepared.error);
                } catch (const std::exception& exception) {
                    prepared.error =
                        "scene chunk load failed: " + std::string(exception.what());
                } catch (...) {
                    prepared.error = "scene chunk load failed";
                }
                std::lock_guard lock(async->mutex);
                if (!async->canceled) {
                    async->prepared = std::move(prepared);
                    async->ready = true;
                }
            });
    } catch (const std::exception& exception) {
        entry.state = SceneChunkState::Failed;
        entry.refCount = 0;
        entry.error = "failed to start scene chunk load: " + std::string(exception.what());
        entry.load = {};
        entry.async.reset();
        releaseCachedAssetPackOwnership(name);
        return setError(error, entry.error);
    }
    return true;
}

bool SceneStreamer::cancelLoad(const std::string_view name, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    auto it = m_entries.find(std::string(name));
    if (it == m_entries.end() || it->second.state != SceneChunkState::Loading) {
        return setError(error, "scene chunk is not loading: " + std::string(name));
    }

    Entry& entry = it->second;
    if (entry.async != nullptr) {
        std::lock_guard lock(entry.async->mutex);
        entry.async->canceled = true;
        entry.async->prepared = {};
    }
    m_loadPool.cancel(entry.load);
    destroyEntities(entry);
    releaseAssetLeases(entry);
    removeChunkLightmaps(entry);
    releaseCachedAssetPackOwnership(it->first);
    m_entries.erase(it);
    return true;
}

bool SceneStreamer::setLoadPriority(const std::string_view name, const int priority,
                                    std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    auto it = m_entries.find(std::string(name));
    if (it == m_entries.end() || it->second.state != SceneChunkState::Loading) {
        return setError(error, "scene chunk is not loading: " + std::string(name));
    }

    Entry& entry = it->second;
    entry.loadPriority = priority;
    m_loadPool.reprioritize(entry.load, priority);
    return true;
}

bool SceneStreamer::poll(std::string* error) {
    if (error != nullptr) {
        error->clear();
    }

    bool success = true;
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        Entry& entry = it->second;
        if (entry.state != SceneChunkState::Loading) {
            ++it;
            continue;
        }
        if (entry.refCount == 0) {
            if (entry.async != nullptr) {
                std::lock_guard lock(entry.async->mutex);
                entry.async->canceled = true;
                entry.async->prepared = {};
            }
            m_loadPool.cancel(entry.load);
            removeChunkLightmaps(entry);
            releaseCachedAssetPackOwnership(it->first);
            it = m_entries.erase(it);
            continue;
        }

        PreparedChunk prepared;
        bool ready = false;
        if (entry.async != nullptr) {
            std::lock_guard lock(entry.async->mutex);
            if (entry.async->ready) {
                prepared = std::move(entry.async->prepared);
                entry.async->ready = false;
                ready = true;
            }
        }
        if (!ready) {
            if (entry.load && PriorityTaskPool::isDone(entry.load)) {
                entry.state = SceneChunkState::Failed;
                entry.refCount = 0;
                entry.error = "scene chunk load task ended without a result";
                entry.load = {};
                entry.async.reset();
                releaseAssetLeases(entry);
                removeChunkLightmaps(entry);
                releaseCachedAssetPackOwnership(it->first);
                if (error != nullptr) {
                    *error = entry.error;
                }
                success = false;
            }
            ++it;
            continue;
        }

        entry.load = {};
        entry.async.reset();
        if (!prepared.ok) {
            entry.state = SceneChunkState::Failed;
            entry.refCount = 0;
            entry.error = prepared.error;
            releaseAssetLeases(entry);
            releaseCachedAssetPackOwnership(it->first);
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
            releaseAssetLeases(entry);
            removeChunkLightmaps(entry);
            releaseCachedAssetPackOwnership(it->first);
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

bool SceneStreamer::evictAssetPack(std::string_view chunkName, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }

    const std::string key(chunkName);
    const auto entry = m_entries.find(key);
    if (entry != m_entries.end() &&
        (entry->second.state == SceneChunkState::Loaded ||
         entry->second.state == SceneChunkState::Loading)) {
        return setError(error, "cannot evict asset pack while chunk is loaded: " + key);
    }

    auto it = m_packCache.find(key);
    if (it == m_packCache.end()) {
        return setError(error, "scene chunk has no cached asset pack: " + key);
    }

    releaseAssetPackAssets(it->second);
    m_packCache.erase(it);
    return true;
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
        if (entry.async != nullptr) {
            std::lock_guard lock(entry.async->mutex);
            entry.async->canceled = true;
            entry.async->prepared = {};
        }
        m_loadPool.cancel(entry.load);
        releaseCachedAssetPackOwnership(name);
        m_entries.erase(it);
        return true;
    }

    destroyEntities(entry);
    releaseAssetLeases(entry);
    removeChunkLightmaps(entry);
    m_entries.erase(it);
    releaseCachedAssetPackOwnership(name);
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
    result.queuedLoads = m_loadPool.queued();
    result.activeLoads = m_loadPool.active();
    result.lightmapSets = m_lightmapSets.size();
    for (const asset::LightmapSet& set : m_lightmapSets) {
        result.lightmapLayers += set.colors.size();
        result.lightmapDirectionLayers += set.directions.size();
        result.lightmapShadowMaskLayers += set.shadowMasks.size();
    }
    for (const auto& [name, entry] : m_entries) {
        (void)name;
        switch (entry.state) {
        case SceneChunkState::Loaded:
            ++result.loadedChunks;
            result.entities += entry.entities.size();
            result.lodGroups += entry.lodGroupEntities.size();
            if (entry.lightmapLayerCount != 0) {
                ++result.lightmapChunks;
            }
            result.assetLeases += entry.meshLeases.size() + entry.materialLeases.size() +
                                  entry.textureLeases.size();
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
    result.cachedAssetPacks = m_packCache.size();
    for (const auto& [name, pack] : m_packCache) {
        (void)name;
        result.packAssets += pack.ownedMeshes.size() + pack.ownedMaterials.size() +
                             pack.ownedTextures.size();
    }
    return result;
}

bool SceneStreamer::importAssetPacks(const std::string& chunkName, const SceneChunk& chunk,
                                      const AssetPackAssets*& assets, std::string* error) {
    const std::string signature = assetPackSignature(chunk);
    const auto cached = m_packCache.find(chunkName);
    if (cached != m_packCache.end()) {
        if (cached->second.signature == signature) {
            acquireAssetPackOwnership(cached->second);
            assets = &cached->second;
            return true;
        }
        releaseAssetPackAssets(cached->second);
        m_packCache.erase(cached);
    }
    if (chunk.assetPacks.empty()) {
        assets = nullptr;
        return true;
    }

    AssetPackAssets imported;
    imported.signature = signature;
    imported.ownsAssets = true;
    const std::string prefix =
        chunkName + "#" + std::to_string(m_assetGeneration++) + "/";
    for (const SceneAssetPack& pack : chunk.assetPacks) {
        const std::string packPrefix = prefix + pack.name + "/";
        SceneAssetImport result = importSceneAssets(pack.scene, m_assets, packPrefix);
        if (!result.ok()) {
            releaseAssetPackAssets(imported);
            return setError(error, "failed to import chunk asset pack '" + pack.name +
                                       "': " + result.error);
        }
        for (std::size_t index = 0; index < result.meshes.size(); ++index) {
            imported.meshes.emplace(pack.name + "/" + sceneMeshName(pack.scene, index),
                                    result.meshes[index]);
            imported.meshes.emplace(sceneMeshName(pack.scene, index), result.meshes[index]);
            imported.ownedMeshes.push_back(result.meshes[index]);
        }
        for (std::size_t index = 0; index < result.materials.size(); ++index) {
            imported.materials.emplace(pack.name + "/" +
                                           sceneMaterialName(pack.scene, index),
                                       result.materials[index]);
            imported.materials.emplace(sceneMaterialName(pack.scene, index),
                                       result.materials[index]);
            imported.ownedMaterials.push_back(result.materials[index]);
        }
        imported.ownedTextures.insert(imported.ownedTextures.end(), result.textures.begin(),
                                      result.textures.end());
    }

    auto [it, inserted] = m_packCache.emplace(chunkName, std::move(imported));
    (void)inserted;
    assets = &it->second;
    return true;
}

bool SceneStreamer::resolveGroupAsset(const InstanceGroup& group, const AssetPackAssets& packs,
                                      MeshHandle& mesh, MaterialHandle& material,
                                      std::string* error) const {
    const auto localMesh = packs.meshes.find(group.mesh);
    if (localMesh != packs.meshes.end()) {
        mesh = localMesh->second;
    } else {
        mesh = m_assets.findMesh(group.mesh);
    }
    if (!mesh.valid()) {
        return setError(error, "instance group references an unknown mesh: " + group.mesh);
    }

    const auto localMaterial = packs.materials.find(group.material);
    if (localMaterial != packs.materials.end()) {
        material = localMaterial->second;
    } else {
        material = m_assets.findMaterial(group.material);
    }
    if (!material.valid()) {
        return setError(error,
                        "instance group references an unknown material: " + group.material);
    }
    return true;
}

bool SceneStreamer::collectAssetLeases(const std::vector<MeshHandle>& meshes,
                                       const std::vector<MaterialHandle>& materials, Entry& entry,
                                       std::string* error) const {
    entry.meshLeases.clear();
    entry.materialLeases.clear();
    entry.textureLeases.clear();
    if (meshes.size() != materials.size()) {
        return setError(error, "scene chunk groups and materials have different sizes");
    }

    for (std::size_t index = 0; index < meshes.size(); ++index) {
        appendUnique(entry.meshLeases, meshes[index]);
        appendUnique(entry.materialLeases, materials[index]);
        if (!collectMaterialImages(m_assets, materials[index], entry.textureLeases, error)) {
            return false;
        }
    }
    return true;
}

bool SceneStreamer::appendChunkLightmaps(Entry& entry, asset::LightmapSet& lightmaps,
                                         std::string* error) {
    if (!ecs_lighting::validateLightmapSet(lightmaps, error)) {
        return false;
    }
    if (lightmaps.colors.empty()) {
        entry.lightmapSet = 0;
        entry.lightmapLayerCount = 0;
        return true;
    }

    lightmaps.refreshContentHash();
    if (!lightmaps.refreshPackedData()) {
        return setError(error, "failed to pack the lightmap set for upload");
    }
    const std::uint64_t hash = hashLightmapSet(lightmaps);
    for (std::size_t index = 0; index < m_lightmapSets.size(); ++index) {
        if (m_lightmapSetHashes[index] == hash &&
            sameLightmapSet(m_lightmapSets[index], lightmaps)) {
            entry.lightmapSet = static_cast<std::uint32_t>(index);
            entry.lightmapLayerCount =
                static_cast<std::uint32_t>(lightmaps.colors.size());
            ++m_lightmapSetRefs[index];
            return true;
        }
    }
    entry.lightmapSet = static_cast<std::uint32_t>(m_lightmapSets.size());
    entry.lightmapLayerCount = static_cast<std::uint32_t>(lightmaps.colors.size());
    m_lightmapSets.push_back(std::move(lightmaps));
    m_lightmapSetHashes.push_back(hash);
    m_lightmapSetRefs.push_back(1);
    ++m_lightmapRevision;
    return true;
}

void SceneStreamer::removeChunkLightmaps(Entry& entry) noexcept {
    const std::uint32_t setIndex = entry.lightmapSet;
    const std::uint32_t count = entry.lightmapLayerCount;
    if (count == 0) {
        return;
    }
    entry.lightmapSet = 0;
    entry.lightmapLayerCount = 0;
    if (setIndex >= m_lightmapSets.size() || m_lightmapSetRefs[setIndex] == 0) {
        return;
    }
    if (--m_lightmapSetRefs[setIndex] != 0) {
        return;
    }

    m_lightmapSets.erase(m_lightmapSets.begin() + setIndex);
    m_lightmapSetHashes.erase(m_lightmapSetHashes.begin() + setIndex);
    m_lightmapSetRefs.erase(m_lightmapSetRefs.begin() + setIndex);
    for (auto& [name, other] : m_entries) {
        (void)name;
        if (&other == &entry || other.lightmapLayerCount == 0 ||
            other.lightmapSet <= setIndex) {
            continue;
        }
        --other.lightmapSet;
        for (const entt::entity entity : other.entities) {
            auto* index = m_world.registry()
                              .try_get<ecs::BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
            if (index == nullptr) {
                continue;
            }
            index->value.y = std::max(0.0f, index->value.y - 1.0f);
            m_world.registry().patch<ecs::BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
        }
    }
    ++m_lightmapRevision;
}

void SceneStreamer::acquireAssetLeases(Entry& entry) {
    for (const MeshHandle handle : entry.meshLeases) {
        (void)m_assets.acquire(handle);
    }
    for (const MaterialHandle handle : entry.materialLeases) {
        (void)m_assets.acquire(handle);
    }
    for (const TextureHandle handle : entry.textureLeases) {
        (void)m_assets.acquire(handle);
    }
}

void SceneStreamer::clearAssetLeases(Entry& entry) noexcept {
    entry.meshLeases.clear();
    entry.materialLeases.clear();
    entry.textureLeases.clear();
}

void SceneStreamer::acquireAssetPackOwnership(AssetPackAssets& assets) noexcept {
    if (assets.ownsAssets) {
        return;
    }
    for (const MeshHandle handle : assets.ownedMeshes) {
        (void)m_assets.acquire(handle);
    }
    for (const MaterialHandle handle : assets.ownedMaterials) {
        (void)m_assets.acquire(handle);
    }
    for (const TextureHandle handle : assets.ownedTextures) {
        (void)m_assets.acquire(handle);
    }
    assets.ownsAssets = true;
}

void SceneStreamer::releaseAssetPackOwnership(AssetPackAssets& assets) noexcept {
    if (!assets.ownsAssets) {
        return;
    }
    for (const MeshHandle handle : assets.ownedMeshes) {
        (void)m_assets.release(handle);
    }
    for (const MaterialHandle handle : assets.ownedMaterials) {
        (void)m_assets.release(handle);
    }
    for (const TextureHandle handle : assets.ownedTextures) {
        (void)m_assets.release(handle);
    }
    assets.ownsAssets = false;
}

void SceneStreamer::releaseCachedAssetPackOwnership(const std::string_view chunkName) noexcept {
    const auto it = m_packCache.find(std::string(chunkName));
    if (it != m_packCache.end()) {
        releaseAssetPackOwnership(it->second);
    }
}

void SceneStreamer::releaseAssetPackAssets(AssetPackAssets& assets) noexcept {
    releaseAssetPackOwnership(assets);
    for (const MeshHandle handle : assets.ownedMeshes) {
        (void)m_assets.unregister(handle);
    }
    for (const MaterialHandle handle : assets.ownedMaterials) {
        (void)m_assets.unregister(handle);
    }
    for (const TextureHandle handle : assets.ownedTextures) {
        (void)m_assets.unregister(handle);
    }
    assets = {};
}

void SceneStreamer::releaseAssetLeases(Entry& entry) noexcept {
    for (const MeshHandle handle : entry.meshLeases) {
        (void)m_assets.release(handle);
    }
    for (const MaterialHandle handle : entry.materialLeases) {
        (void)m_assets.release(handle);
    }
    for (const TextureHandle handle : entry.textureLeases) {
        (void)m_assets.release(handle);
    }
    clearAssetLeases(entry);
}

bool SceneStreamer::importChunk(Entry& entry, SceneChunk&& chunk, std::string* error) {
    const AssetPackAssets* packAssets = nullptr;
    if (!importAssetPacks(chunk.name, chunk, packAssets, error)) {
        return false;
    }
    AssetPackAssets emptyPacks;
    const AssetPackAssets& packs = packAssets != nullptr ? *packAssets : emptyPacks;

    for (const InstanceGroup& group : chunk.instanceGroups) {
        if (group.hasLightmap && group.lightmapIndex >= chunk.lightmaps.layerCount()) {
            destroyEntities(entry);
            return setError(error, "instance group references an unknown chunk lightmap: " +
                                       group.name);
        }
    }
    if (!appendChunkLightmaps(entry, chunk.lightmaps, error)) {
        destroyEntities(entry);
        return false;
    }
    std::map<std::string, entt::entity> lodGroupEntities;
    std::map<std::string, const LODGroup*> lodGroups;
    for (const LODGroup& group : chunk.lodGroups) {
        if (group.name.empty()) {
            destroyEntities(entry);
            return setError(error, "lod group requires a name");
        }
        if (lodGroups.contains(group.name)) {
            destroyEntities(entry);
            return setError(error, "duplicate lod group name: " + group.name);
        }
        entt::entity groupEntity = entt::null;
        if (!createLODGroupEntity(m_world, group, groupEntity, error)) {
            destroyEntities(entry);
            return false;
        }
        entry.lodGroupEntities.push_back(groupEntity);
        lodGroupEntities.emplace(group.name, groupEntity);
        lodGroups.emplace(group.name, &group);
    }

    struct ResolvedGroup {
        InstanceGroup group;
        std::size_t blobIndex = 0;
        MeshHandle mesh;
        MaterialHandle material;
        entt::entity lodGroup = entt::null;
        std::int32_t lodMask = 0;
    };

    std::vector<ResolvedGroup> imports;
    imports.reserve(chunk.instanceGroups.size());
    for (std::size_t index = 0; index < chunk.instanceGroups.size(); ++index) {
        const InstanceGroup& source = chunk.instanceGroups[index];
        if (source.lodGroup.empty()) {
            ResolvedGroup resolved;
            resolved.group = source;
            if (resolved.group.hasLightmap) {
                resolved.group.lightmapSet = entry.lightmapSet;
            }
            resolved.blobIndex = index;
            if (!resolveGroupAsset(resolved.group, packs, resolved.mesh, resolved.material,
                                   error)) {
                destroyEntities(entry);
                return false;
            }
            imports.push_back(std::move(resolved));
            continue;
        }

        const auto lodGroupIt = lodGroups.find(source.lodGroup);
        const auto entityIt = lodGroupEntities.find(source.lodGroup);
        if (lodGroupIt == lodGroups.end() || entityIt == lodGroupEntities.end()) {
            destroyEntities(entry);
            return setError(error, "instance group references an unknown LOD group: " +
                                       source.lodGroup);
        }
        const LODGroup& lodGroup = *lodGroupIt->second;
        for (std::size_t levelIndex = 0; levelIndex < lodGroup.levels.size(); ++levelIndex) {
            const LODLevel& level = lodGroup.levels[levelIndex];
            ResolvedGroup resolved;
            resolved.group = source;
            if (resolved.group.hasLightmap) {
                resolved.group.lightmapSet = entry.lightmapSet;
            }
            resolved.group.mesh = level.mesh;
            if (!level.material.empty()) {
                resolved.group.material = level.material;
            }
            resolved.group.lodGroup.clear();
            resolved.blobIndex = index;
            resolved.lodGroup = entityIt->second;
            resolved.lodMask = static_cast<std::int32_t>(1u << levelIndex);
            if (!resolveGroupAsset(resolved.group, packs, resolved.mesh, resolved.material,
                                   error)) {
                destroyEntities(entry);
                return false;
            }
            imports.push_back(std::move(resolved));
        }
    }

    std::vector<MeshHandle> meshes;
    std::vector<MaterialHandle> materials;
    meshes.reserve(imports.size());
    materials.reserve(imports.size());
    for (const ResolvedGroup& resolved : imports) {
        meshes.push_back(resolved.mesh);
        materials.push_back(resolved.material);
    }

    Entry acquired;
    if (!collectAssetLeases(meshes, materials, acquired, error)) {
        destroyEntities(entry);
        return false;
    }
    acquireAssetLeases(acquired);
    entry.meshLeases = std::move(acquired.meshLeases);
    entry.materialLeases = std::move(acquired.materialLeases);
    entry.textureLeases = std::move(acquired.textureLeases);
    for (const ResolvedGroup& resolved : imports) {
        const InstanceLOD lod{resolved.lodGroup, resolved.lodMask};
        if (!importInstanceGroup(m_world, m_assets, resolved.group,
                                 chunk.instanceBlobs[resolved.blobIndex], resolved.mesh,
                                 resolved.material, error, &chunk.probes, &entry.entities,
                                 &chunk.probeVolumes, resolved.lodMask != 0 ? &lod : nullptr)) {
            destroyEntities(entry);
            releaseAssetLeases(entry);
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
    for (const entt::entity entity : entry.lodGroupEntities) {
        m_world.destroy(entity);
    }
    entry.lodGroupEntities.clear();
}

} // namespace hbg::ecs_asset
