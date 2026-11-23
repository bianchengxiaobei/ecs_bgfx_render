#include "ecs_asset/scene_streaming.h"

#include "ecs_asset/ecs_render_scene.h"
#include "ecs_render/batch_table.h"
#include "ecs_render/dirty_tracker.h"
#include "ecs_render/extraction.h"
#include "ecs_render/render_world.h"

#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace hbg;
using namespace hbg::ecs;
using namespace hbg::ecs_asset;
using namespace hbg::ecs_render;

namespace {

Mat4 translation(const float x) {
    Mat4 matrix = Mat4::identity();
    matrix.values[12] = x;
    return matrix;
}

asset::Mesh makeCube() {
    asset::Mesh mesh;
    mesh.name = "cube";
    mesh.vertices.resize(3);
    mesh.indices = {0, 1, 2};
    mesh.bounds.min = Vec3(-0.5f, -0.5f, -0.5f);
    mesh.bounds.max = Vec3(0.5f, 0.5f, 0.5f);
    asset::SubMesh submesh;
    submesh.indexCount = 3;
    submesh.bounds = mesh.bounds;
    mesh.submeshes.push_back(submesh);
    return mesh;
}

void writeInstanceBlob(const std::filesystem::path& path, const std::uint32_t count) {
    constexpr std::uint32_t magic = 0x49534345u;
    constexpr std::uint32_t version = 1u;
    constexpr std::uint32_t stride = 64u;
    constexpr std::uint32_t flags = 0u;
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    file.write(reinterpret_cast<const char*>(&version), sizeof(version));
    file.write(reinterpret_cast<const char*>(&count), sizeof(count));
    file.write(reinterpret_cast<const char*>(&stride), sizeof(stride));
    file.write(reinterpret_cast<const char*>(&flags), sizeof(flags));
    for (std::uint32_t index = 0; index < count; ++index) {
        const Mat4 matrix = translation(static_cast<float>(index) * 0.1f);
        file.write(reinterpret_cast<const char*>(matrix.values.data()), sizeof(float) * 16);
    }
}

void writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary);
    file << text;
}

SceneChunk makeChunk(const std::string& name, const AssetRegistry& assets,
                     const std::uint32_t count) {
    SceneChunk chunk;
    chunk.name = name;
    InstanceGroup group;
    group.name = name;
    group.mesh = assets.meshName(MeshHandle{0});
    group.material = assets.materialName(MaterialHandle{0});
    group.count = count;
    group.isStatic = true;
    chunk.instanceGroups.push_back(std::move(group));
    InstanceBlob blob;
    blob.count = count;
    blob.transforms.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        blob.transforms.push_back(translation(static_cast<float>(index) * 0.1f));
    }
    chunk.instanceBlobs.push_back(std::move(blob));
    return chunk;
}

bool waitForSettled(SceneStreamer& streamer, const std::string& name, std::string* error) {
    for (int attempt = 0; attempt < 2000; ++attempt) {
        streamer.poll(error);
        if (streamer.state(name) != SceneChunkState::Loading) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

std::filesystem::path testDirectory() {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_streaming_test";
    std::error_code error;
    std::filesystem::remove_all(directory, error);
    std::filesystem::create_directories(directory, error);
    return directory;
}

} // namespace

TEST_CASE("loadSceneChunkManifest resolves entries and rejects duplicate names") {
    const std::filesystem::path directory = testDirectory();
    const std::filesystem::path manifest = directory / "scene.streaming.json";
    writeText(manifest, R"({
        "chunks": [
            { "name": "alpha", "sidecar": "alpha.ecs.json" },
            { "name": "beta", "sidecar": "beta.ecs.json" }
        ]
    })");

    std::vector<SceneChunkDesc> chunks;
    std::string error;
    REQUIRE(loadSceneChunkManifest(manifest, chunks, &error));
    CHECK(error.empty());
    REQUIRE(chunks.size() == 2);
    CHECK(chunks[0].name == "alpha");
    CHECK(chunks[0].sidecar == directory / "alpha.ecs.json");
    CHECK(chunks[1].name == "beta");

    writeText(manifest, R"({
        "chunks": [
            { "name": "alpha", "sidecar": "alpha.ecs.json" },
            { "name": "alpha", "sidecar": "beta.ecs.json" }
        ]
    })");
    CHECK_FALSE(loadSceneChunkManifest(manifest, chunks, &error));
    CHECK(error.find("duplicate") != std::string::npos);
}

TEST_CASE("SceneStreamer refcounts chunks and recycles render and batch slots") {
    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});

    RenderWorld renderWorld;
    renderWorld.reserve(32);
    DirtyTracker dirty;
    DirtyObserver observer(world.registry(), renderWorld, dirty);

    SceneStreamer streamer(world, assets);
    REQUIRE(streamer.load(makeChunk("alpha", assets, 32)));
    CHECK(streamer.state("alpha") == SceneChunkState::Loaded);
    CHECK(streamer.entityCount("alpha") == 32);
    CHECK(world.size() == 32);

    REQUIRE(streamer.load(makeChunk("alpha", assets, 32)));
    CHECK(streamer.refCount("alpha") == 2);
    CHECK(streamer.entityCount("alpha") == 32);

    REQUIRE(streamer.release("alpha"));
    CHECK(streamer.refCount("alpha") == 1);
    CHECK(streamer.entityCount("alpha") == 32);

    extractDirty(world.registry(), renderWorld, dirty);
    REQUIRE(renderWorld.liveCount() == 32);

    BatchTable table;
    const BatchKey key = [] {
        BatchKey value;
        value.meshId = 0;
        value.materialId = 0;
        value.submesh = 0;
        value.filterIndex = 0;
        value.lodIndex = 0;
        value.propertyLayoutId = 0;
        value.pipelineState = 0;
        return value;
    }();
    for (const entt::entity entity : world.registry().view<LocalToWorld>()) {
        const std::uint32_t slot = renderWorld.find(entity);
        REQUIRE(slot != RenderWorld::kInvalidSlot);
        const BatchSlot batchSlot = table.acquire(key);
        REQUIRE(batchSlot.valid());
        REQUIRE(renderWorld.setBatch(slot, batchSlot.batch, batchSlot.slot));
    }
    CHECK(table.stats().liveInstances == 32);

    REQUIRE(streamer.release("alpha"));
    CHECK(streamer.state("alpha") == SceneChunkState::NotLoaded);
    CHECK(world.size() == 0);
    extractDirty(world.registry(), renderWorld, dirty);
    CHECK(renderWorld.liveCount() == 0);
    for (const RetiredBatchSlot& retired : renderWorld.retiredBatchSlots()) {
        CHECK(table.release(BatchSlot{retired.batch, retired.slot}));
    }
    renderWorld.clearRetiredBatchSlots();
    CHECK(table.stats().liveInstances == 0);

    REQUIRE(streamer.load(makeChunk("beta", assets, 32)));
    REQUIRE(streamer.load(makeChunk("beta", assets, 32)));
    extractDirty(world.registry(), renderWorld, dirty);
    CHECK(renderWorld.liveCount() == 32);
    for (const entt::entity entity : world.registry().view<LocalToWorld>()) {
        CHECK(renderWorld.find(entity) < 32);
    }
    REQUIRE(streamer.release("beta"));
    REQUIRE(streamer.release("beta"));
    extractDirty(world.registry(), renderWorld, dirty);
    CHECK(renderWorld.liveCount() == 0);
    CHECK(world.size() == 0);
}

TEST_CASE("SceneStreamer releases entities when destroyed") {
    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});
    {
        SceneStreamer streamer(world, assets);
        REQUIRE(streamer.load(makeChunk("alpha", assets, 4)));
        CHECK(world.size() == 4);
    }
    CHECK(world.size() == 0);
}

TEST_CASE("SceneStreamer async load commits valid chunks and rolls back failed groups") {
    const std::filesystem::path directory = testDirectory();
    writeInstanceBlob(directory / "alpha.ecsinst", 8);
    writeText(directory / "alpha.ecs.json", R"({
        "ecs": {
            "instanceGroups": [{
                "name": "alpha",
                "mesh": "cube",
                "material": "default",
                "count": 8,
                "transforms": "alpha.ecsinst",
                "static": true
            }]
        }
    })");

    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});
    SceneStreamer streamer(world, assets);
    std::string error;

    REQUIRE(streamer.requestLoad(SceneChunkDesc{"alpha", directory / "alpha.ecs.json"},
                                 &error));
    CHECK(streamer.state("alpha") == SceneChunkState::Loading);
    REQUIRE(waitForSettled(streamer, "alpha", &error));
    REQUIRE(streamer.state("alpha") == SceneChunkState::Loaded);
    CHECK(streamer.entityCount("alpha") == 8);
    CHECK(world.size() == 8);

    writeInstanceBlob(directory / "bad.ecsinst", 8);
    writeText(directory / "bad.ecs.json", R"({
        "ecs": {
            "instanceGroups": [
                {
                    "name": "good",
                    "mesh": "cube",
                    "material": "default",
                    "count": 8,
                    "transforms": "bad.ecsinst",
                    "static": true
                },
                {
                    "name": "missing",
                    "mesh": "missing_mesh",
                    "material": "default",
                    "count": 8,
                    "transforms": "bad.ecsinst",
                    "static": true
                }
            ]
        }
    })");
    REQUIRE(streamer.requestLoad(SceneChunkDesc{"bad", directory / "bad.ecs.json"},
                                 &error));
    REQUIRE(waitForSettled(streamer, "bad", &error));
    CHECK(streamer.state("bad") == SceneChunkState::Failed);
    CHECK(streamer.entityCount("bad") == 0);
    CHECK(world.size() == 8);

    writeText(directory / "bad.ecs.json", R"({
        "ecs": {
            "instanceGroups": [{
                "name": "alpha",
                "mesh": "cube",
                "material": "default",
                "count": 8,
                "transforms": "bad.ecsinst",
                "static": true
            }]
        }
    })");
    REQUIRE(streamer.requestLoad(SceneChunkDesc{"bad", directory / "bad.ecs.json"},
                                 &error));
    REQUIRE(waitForSettled(streamer, "bad", &error));
    CHECK(streamer.state("bad") == SceneChunkState::Loaded);
    CHECK(streamer.entityCount("bad") == 8);
    CHECK(world.size() == 16);

    REQUIRE(streamer.release("alpha"));
    REQUIRE(streamer.release("bad"));
    CHECK(world.size() == 0);
}
