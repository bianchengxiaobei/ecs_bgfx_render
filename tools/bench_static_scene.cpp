#include "ecs_asset/asset_registry.h"
#include "ecs_asset/instance_blob.h"
#include "ecs_asset/scene_importer.h"
#include "ecs_render/extraction.h"
#include "ecs_render/render_world.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

double milliseconds(std::chrono::steady_clock::time_point begin,
                    std::chrono::steady_clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - begin).count();
}

hbg::asset::Mesh makeCubeMesh() {
    hbg::asset::Mesh mesh;
    mesh.name = "cube";
    mesh.vertices.resize(8);
    mesh.indices = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                    3, 2, 6, 3, 6, 7, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
    mesh.bounds.min = hbg::Vec3(-0.5f, -0.5f, -0.5f);
    mesh.bounds.max = hbg::Vec3(0.5f, 0.5f, 0.5f);

    hbg::asset::SubMesh submesh;
    submesh.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
    submesh.bounds = mesh.bounds;
    mesh.submeshes.push_back(submesh);
    return mesh;
}

} // namespace

int main(int argc, char** argv) {
    std::uint32_t count = 1000000;
    bool extract = true;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--no-extract") {
            extract = false;
        } else if (argument.rfind("--count=", 0) == 0) {
            count = static_cast<std::uint32_t>(std::strtoul(argument.c_str() + 8, nullptr, 10));
        } else {
            std::fprintf(stderr, "usage: %s [--count=N] [--no-extract]\n", argv[0]);
            return 2;
        }
    }

    hbg::ecs::World world;
    hbg::ecs_asset::AssetRegistry assets;
    const hbg::ecs_asset::MeshHandle mesh = assets.addMesh("cube", makeCubeMesh());
    const hbg::ecs_asset::MaterialHandle material =
        assets.addMaterial("default", hbg::asset::Material{});

    hbg::ecs_asset::InstanceGroup group;
    group.name = "static_bench";
    group.mesh = assets.meshName(mesh);
    group.material = assets.materialName(material);
    group.count = count;
    group.isStatic = true;
    group.filter.motionMode = hbg::ecs::MotionVectorGenerationMode::Camera;

    hbg::ecs_asset::InstanceBlob blob;
    blob.count = count;
    blob.transforms.resize(count);
    for (hbg::Mat4& transform : blob.transforms) {
        transform = hbg::Mat4::identity();
    }

    const auto importBegin = std::chrono::steady_clock::now();
    std::string error;
    if (!hbg::ecs_asset::importInstanceGroup(world, assets, group, blob, &error)) {
        std::fprintf(stderr, "import failed: %s\n", error.c_str());
        return 1;
    }
    const auto importEnd = std::chrono::steady_clock::now();

    hbg::ecs_render::RenderWorld renderWorld;
    renderWorld.reserve(count);
    const auto extractBegin = std::chrono::steady_clock::now();
    if (extract) {
        hbg::ecs_render::extractAll(world.registry(), renderWorld);
    }
    const auto extractEnd = std::chrono::steady_clock::now();

    std::printf("entities=%zu slots=%zu live=%zu import_ms=%.1f extract_ms=%.1f\n",
                world.size(), renderWorld.slotCount(), renderWorld.liveCount(),
                milliseconds(importBegin, importEnd), milliseconds(extractBegin, extractEnd));
    return 0;
}


