#include "app/backend.h"
#include "app/window.h"
#include "core/log.h"
#include "core/math.h"
#include "ecs/components.h"
#include "ecs/world.h"
#include "ecs_asset/asset_registry.h"
#include "ecs_asset/ecs_render_scene.h"
#include "ecs_asset/instance_blob.h"
#include "ecs_asset/scene_importer.h"
#include "ecs_render/batch_builder.h"
#include "ecs_render/batch_table.h"
#include "ecs_render/ecs_batch_draw_source.h"
#include "ecs_render/extraction.h"
#include "ecs_render/graphics_archetype.h"
#include "ecs_render/instance_batch_allocator.h"
#include "ecs_render/instance_store.h"
#include "ecs_render/upload.h"
#include "gfx/device.h"
#include "render/passes/forward_renderer.h"

#include <bgfx/bgfx.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace {

hbg::asset::Mesh makeCubeMesh() {
    hbg::asset::Mesh mesh;
    mesh.name = "cube";
    mesh.vertices.resize(8);
    mesh.vertices[0].position = hbg::Vec3(-0.5f, -0.5f, -0.5f);
    mesh.vertices[1].position = hbg::Vec3(0.5f, -0.5f, -0.5f);
    mesh.vertices[2].position = hbg::Vec3(0.5f, 0.5f, -0.5f);
    mesh.vertices[3].position = hbg::Vec3(-0.5f, 0.5f, -0.5f);
    mesh.vertices[4].position = hbg::Vec3(-0.5f, -0.5f, 0.5f);
    mesh.vertices[5].position = hbg::Vec3(0.5f, -0.5f, 0.5f);
    mesh.vertices[6].position = hbg::Vec3(0.5f, 0.5f, 0.5f);
    mesh.vertices[7].position = hbg::Vec3(-0.5f, 0.5f, 0.5f);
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

hbg::Mat4 translation(float x, float y, float z) {
    hbg::Mat4 matrix = hbg::Mat4::identity();
    matrix.values[12] = x;
    matrix.values[13] = y;
    matrix.values[14] = z;
    return matrix;
}

hbg::Mat4 groundTransform() {
    hbg::Mat4 matrix = translation(0.0f, -0.6f, 0.0f);
    matrix.values[0] = 20.0f;
    matrix.values[5] = 0.1f;
    matrix.values[10] = 20.0f;
    return matrix;
}

hbg::Mat4 dynamicGroundTransform() {
    hbg::Mat4 matrix = translation(0.0f, -4.2f, -6.0f);
    matrix.values[0] = 40.0f;
    matrix.values[5] = 0.1f;
    matrix.values[10] = 40.0f;
    return matrix;
}

hbg::Mat4 dynamicTransform(const std::uint32_t index, const std::uint32_t count,
                           const std::uint32_t columns, const float centerZ, const float time) {
    const std::uint32_t safeColumns = std::max<std::uint32_t>(1u, columns);
    const std::uint32_t rows = (count + safeColumns - 1u) / safeColumns;
    const std::uint32_t column = index % safeColumns;
    const std::uint32_t row = index / safeColumns;
    const float x =
        (static_cast<float>(column) - static_cast<float>(safeColumns - 1u) * 0.5f) * 0.12f +
        std::sin(time * 2.3f + static_cast<float>(index) * 0.01f) * 0.03f;
    const float y = (static_cast<float>(row) - static_cast<float>(rows - 1u) * 0.5f) * 0.12f +
                    std::cos(time * 1.7f + static_cast<float>(index) * 0.013f) * 0.03f;
    const float z = centerZ + std::sin(time * 0.8f + static_cast<float>(index) * 0.017f) * 0.02f;

    hbg::Mat4 matrix = hbg::Mat4::identity();
    matrix.values[0] = 0.05f;
    matrix.values[5] = 0.05f;
    matrix.values[10] = 0.05f;
    matrix.values[12] = x;
    matrix.values[13] = y;
    matrix.values[14] = z;
    return matrix;
}

hbg::Mat4 staticBenchTransform(const std::uint32_t index, const std::uint32_t visibleCount) {
    hbg::Mat4 matrix = hbg::Mat4::identity();
    matrix.values[0] = 0.03f;
    matrix.values[5] = 0.03f;
    matrix.values[10] = 0.03f;
    if (index >= visibleCount) {
        matrix.values[14] = 500.0f;
        return matrix;
    }

    const std::uint32_t columns = 400u;
    const std::uint32_t rows = (visibleCount + columns - 1u) / columns;
    const std::uint32_t column = index % columns;
    const std::uint32_t row = index / columns;
    matrix.values[12] = (static_cast<float>(column) - static_cast<float>(columns - 1u) * 0.5f) * 0.05f;
    matrix.values[13] =
        (static_cast<float>(row) - static_cast<float>(rows - 1u) * 0.5f) * 0.05f - 1.5f;
    matrix.values[14] = -6.0f;
    return matrix;
}

double milliseconds(std::chrono::steady_clock::time_point begin,
                    std::chrono::steady_clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - begin).count();
}

hbg::ecs::RenderFilterSettings dynamicFilter(const std::uint32_t index, const std::uint32_t frame,
                                             const bool toggleFilter,
                                             const bool includeShadowsOnly) {
    hbg::ecs::RenderFilterSettings filter;
    if (includeShadowsOnly && index % 32u == 0u) {
        filter.shadowCastingMode = hbg::ecs::ShadowCastingMode::ShadowsOnly;
    } else if (toggleFilter) {
        filter.shadowCastingMode = ((index + frame) % 2u) == 0u
                                       ? hbg::ecs::ShadowCastingMode::On
                                       : hbg::ecs::ShadowCastingMode::Off;
    }
    return filter;
}

void applyFilter(hbg::render::RenderObject& object,
                 const hbg::ecs::RenderFilterSettings& filter) {
    object.lightLayerMask = static_cast<std::uint16_t>(filter.renderingLayerMask & 0xffffu);
    object.shadowCastingMode = static_cast<hbg::render::ShadowCastingMode>(filter.shadowCastingMode);
    object.motionMode =
        static_cast<hbg::render::MotionVectorGenerationMode>(filter.motionMode);
    object.receiveShadows = filter.receiveShadows;
    object.staticShadowCaster = filter.staticShadowCaster;
}

hbg::render::Camera makeCamera(std::uint16_t width, std::uint16_t height) {
    hbg::render::Camera camera;
    camera.world = hbg::inverse(hbg::lookAtRH(hbg::Vec3(0.0f, 1.5f, 6.0f), hbg::Vec3(0.0f, 0.0f, 0.0f),
                                             hbg::Vec3(0.0f, 1.0f, 0.0f)));
    camera.yfov = 1.0f;
    camera.aspect = static_cast<float>(width) / static_cast<float>(height);
    camera.nearClip = 0.1f;
    camera.farClip = 100.0f;
    return camera;
}

hbg::render::Light makeLight() {
    hbg::render::Light light;
    light.name = "sun";
    light.type = hbg::render::LightType::Directional;
    light.color = hbg::Vec3(1.0f, 0.95f, 0.9f);
    light.intensity = 4.0f;
    light.castShadows = true;
    light.shadowConfigured = true;
    light.world = hbg::Mat4::identity();
    return light;
}

hbg::render::RenderScene makeReferenceScene(const hbg::ecs_asset::AssetRegistry& assets,
                                           const std::vector<hbg::Mat4>& transforms,
                                           const std::vector<hbg::Mat4>& previousTransforms,
                                           const std::vector<hbg::ecs::RenderFilterSettings>& filters,
                                           const hbg::render::RenderScene& templateScene,
                                           const hbg::Mat4& groundMatrix, bool includeGround) {
    hbg::render::RenderScene scene;
    scene.sourcePath = "reference";
    scene.cameras = templateScene.cameras;
    scene.lights = templateScene.lights;

    for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(assets.imageCount()); ++index) {
        scene.images.push_back(assets.image(hbg::ecs_asset::TextureHandle{index}));
    }
    for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(assets.materialCount()); ++index) {
        scene.materials.push_back(assets.material(hbg::ecs_asset::MaterialHandle{index}));
    }
    for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(assets.meshCount()); ++index) {
        scene.meshes.push_back(assets.mesh(hbg::ecs_asset::MeshHandle{index}));
    }

    const hbg::asset::Mesh& mesh = scene.meshes.front();
    if (includeGround) {
        hbg::render::RenderObject ground;
        ground.meshIndex = 0;
        ground.world = groundMatrix;
        ground.prevWorld = ground.world;
        ground.worldBounds = hbg::transformBounds(ground.world, mesh.bounds);
        scene.objects.push_back(ground);
    }
    for (std::size_t index = 0; index < transforms.size(); ++index) {
        const hbg::Mat4& transform = transforms[index];
        hbg::render::RenderObject object;
        object.meshIndex = 0;
        object.world = transform;
        object.prevWorld =
            index < previousTransforms.size() ? previousTransforms[index] : transform;
        object.worldBounds = hbg::transformBounds(transform, mesh.bounds);
        if (index < filters.size()) {
            applyFilter(object, filters[index]);
        }
        scene.objects.push_back(object);
    }
    scene.recomputeBounds();
    return scene;
}

hbg::gfx::VertexLayout makeInstanceLayout() {
    hbg::gfx::VertexLayout layout;
    layout.add(bgfx::Attrib::TexCoord0, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord1, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord2, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord3, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord4, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord5, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord6, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord7, 4, bgfx::AttribType::Float)
        .end();
    return layout;
}

bool validateInstanceStore(hbg::gfx::ResourceManager& resources) {
    hbg::ecs_render::InstanceStore store;
    const hbg::gfx::VertexLayout layout = makeInstanceLayout();

    hbg::ecs_render::InstanceStoreConfig config;
    config.allocatorBytes = 8ull << 20;
    config.initialBufferBytes = 64ull << 10;
    config.maxBufferBytes = 1ull << 20;
    config.copyChunkBytes = 16ull << 10;
    config.name = "ecs.smoke.instanceStore";

    if (!store.initialize(&resources, layout, config)) {
        return false;
    }

    hbg::ecs_render::UploadQueue uploads(store, 3);
    const hbg::ecs_render::GpuAllocation first = store.allocate(64ull << 10);
    std::vector<std::byte> data(64ull << 10, std::byte{0x3c});
    if (first.empty() || !uploads.enqueue(first.begin, data.data(), data.size()) || !uploads.flush()) {
        store.shutdown();
        return false;
    }

    const hbg::ecs_render::GpuAllocation second = store.allocate(64ull << 10);
    if (second.empty() || !uploads.enqueue(second.begin, data.data(), data.size()) || !uploads.flush() ||
        store.capacity() < (128ull << 10) || !store.validate()) {
        store.shutdown();
        return false;
    }

    uploads.endFrame();
    uploads.endFrame();
    uploads.endFrame();
    store.shutdown();
    return true;
}

} // namespace

int main(int argc, char** argv) {
    hbg::log::init();

    std::uint16_t width = 1280;
    std::uint16_t height = 720;
    std::uint32_t frames = 3;
    std::uint32_t dynamic = 0;
    std::uint32_t staticCount = 0;
    std::uint32_t visibleCount = 100000;
    std::string mode = "ecs";
    std::string screenshot;
    bool shadows = false;
    bool deferred = false;
    bool motion = false;
    bool transparent = false;
    bool unlit = false;
    bool toggleFilter = false;
    bool toggleShadows = false;
    bool ecsBench = false;
    bool staticExplicit = false;
    bgfx::RendererType::Enum backend = bgfx::RendererType::Direct3D11;

    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--mode=reference") {
            mode = "reference";
        } else if (argument == "--mode=ecs") {
            mode = "ecs";
        } else if (argument.rfind("--frames=", 0) == 0) {
            frames = static_cast<std::uint32_t>(std::strtoul(argument.c_str() + 9, nullptr, 10));
        } else if (argument.rfind("--width=", 0) == 0) {
            width = static_cast<std::uint16_t>(std::strtoul(argument.c_str() + 8, nullptr, 10));
        } else if (argument.rfind("--height=", 0) == 0) {
            height = static_cast<std::uint16_t>(std::strtoul(argument.c_str() + 9, nullptr, 10));
        } else if (argument.rfind("--screenshot=", 0) == 0) {
            screenshot = argument.substr(13);
        } else if (argument == "--shadows") {
            shadows = true;
        } else if (argument == "--deferred") {
            deferred = true;
        } else if (argument == "--motion") {
            motion = true;
        } else if (argument == "--transparent") {
            transparent = true;
        } else if (argument == "--unlit") {
            unlit = true;
        } else if (argument == "--dynamic") {
            dynamic = 10000;
        } else if (argument.rfind("--dynamic=", 0) == 0) {
            dynamic = static_cast<std::uint32_t>(std::strtoul(argument.c_str() + 10, nullptr, 10));
        } else if (argument == "--ecs-bench") {
            ecsBench = true;
        } else if (argument.rfind("--static=", 0) == 0) {
            staticCount = static_cast<std::uint32_t>(std::strtoul(argument.c_str() + 9, nullptr, 10));
            staticExplicit = true;
        } else if (argument.rfind("--visible=", 0) == 0) {
            visibleCount = static_cast<std::uint32_t>(std::strtoul(argument.c_str() + 10, nullptr, 10));
        } else if (argument == "--toggle-filter") {
            toggleFilter = true;
        } else if (argument == "--toggle-shadows") {
            toggleShadows = true;
        } else if (argument.rfind("--backend=", 0) == 0) {
            const auto parsed = hbg::parseBackend(argument.substr(10));
            if (!parsed.has_value()) {
                std::fprintf(stderr, "unknown backend: %s\n", argument.c_str() + 10);
                return 2;
            }
            backend = *parsed;
        } else {
            std::fprintf(stderr, "usage: %s [--mode=ecs|reference] [--backend=d3d11|vulkan] "
                                 "[--frames=N] [--width=N] [--height=N] [--dynamic[=N]] "
                                 "[--ecs-bench] [--static=N] [--visible=N] [--screenshot=path] "
                                 "[--shadows] [--toggle-shadows] [--toggle-filter] [--deferred] "
                                 "[--motion] [--transparent] [--unlit]\n",
                         argv[0]);
            return 2;
        }
    }

    if (ecsBench && !staticExplicit) {
        staticCount = dynamic < 1000000u ? 1000000u - dynamic : 0u;
    }
    if (staticCount > 0 && mode == "reference") {
        std::fprintf(stderr, "--static/--ecs-bench supports only --mode=ecs\n");
        return 2;
    }
    const std::uint32_t instanceCount =
        staticCount > 0 ? staticCount + dynamic : (dynamic > 0 ? dynamic : 3u);
    visibleCount = std::min(visibleCount, instanceCount);
    const std::uint32_t staticVisibleCount =
        staticCount > 0 ? std::min(staticCount, visibleCount > dynamic ? visibleCount - dynamic : 0u)
                        : 0u;

    hbg::ecs::World world;
    hbg::ecs_asset::AssetRegistry assets;
    hbg::asset::Material material;
    std::string materialName = "default";
    if (transparent) {
        material.name = "transparent";
        material.alphaMode = hbg::asset::AlphaMode::Blend;
        material.renderQueue = hbg::asset::kRenderQueueTransparent;
        material.baseColorFactor = hbg::Vec4(0.35f, 0.65f, 1.0f, 0.45f);
        materialName = "transparent";
    }
    if (unlit) {
        material.name = "unlit";
        material.type = hbg::asset::MaterialType::Unlit;
        material.baseColorFactor = hbg::Vec4(0.85f, 0.2f, 0.1f, 1.0f);
        materialName = "unlit";
    }
    const hbg::ecs_asset::MeshHandle meshHandle = assets.addMesh("cube", makeCubeMesh());
    const hbg::ecs_asset::MaterialHandle materialHandle =
        assets.addMaterial(materialName, material);

    hbg::ecs_asset::InstanceGroup staticGroup;
    hbg::ecs_asset::InstanceBlob staticBlob;
    if (staticCount > 0) {
        staticGroup.mesh = assets.meshName(meshHandle);
        staticGroup.material = assets.materialName(materialHandle);
        staticGroup.count = staticCount;
        staticGroup.isStatic = true;
        staticGroup.filter.motionMode = hbg::ecs::MotionVectorGenerationMode::Camera;
        staticBlob.count = staticCount;
        staticBlob.transforms.resize(staticCount);
        for (std::uint32_t index = 0; index < staticCount; ++index) {
            staticBlob.transforms[index] = staticBenchTransform(index, staticVisibleCount);
        }
    }

    const std::uint32_t dynamicColumns = staticCount > 0 ? 160u : 200u;
    const float dynamicCenterZ = staticCount > 0 ? -5.5f : -6.0f;
    hbg::ecs_asset::InstanceGroup dynamicGroup;
    hbg::ecs_asset::InstanceBlob dynamicBlob;
    std::vector<hbg::ecs::RenderFilterSettings> dynamicFilters;
    if (dynamic > 0) {
        dynamicGroup.mesh = assets.meshName(meshHandle);
        dynamicGroup.material = assets.materialName(materialHandle);
        dynamicGroup.count = dynamic;
        dynamicGroup.isStatic = false;
        dynamicBlob.count = dynamic;
        dynamicBlob.transforms.reserve(dynamic);
        dynamicFilters.resize(dynamic);
        for (std::uint32_t index = 0; index < dynamic; ++index) {
            dynamicBlob.transforms.push_back(
                dynamicTransform(index, dynamic, dynamicColumns, dynamicCenterZ, 0.0f));
            dynamicFilters[index] =
                dynamicFilter(index, 0, toggleFilter, staticCount == 0);
        }
        dynamicBlob.previousTransforms = dynamicBlob.transforms;
    }

    hbg::ecs_asset::InstanceGroup defaultGroup;
    hbg::ecs_asset::InstanceBlob defaultBlob;
    if (staticCount == 0 && dynamic == 0) {
        defaultGroup.mesh = assets.meshName(meshHandle);
        defaultGroup.material = assets.materialName(materialHandle);
        defaultGroup.count = 3;
        defaultGroup.isStatic = true;
        defaultBlob.count = 3;
        if (transparent) {
            defaultBlob.transforms = {translation(0.0f, 0.0f, 0.8f),
                                      translation(0.0f, 0.0f, 0.0f),
                                      translation(0.0f, 0.0f, -0.8f)};
        } else {
            defaultBlob.transforms = {translation(-1.5f, 0.0f, 0.0f),
                                      translation(0.0f, 0.0f, 0.0f),
                                      translation(1.5f, 0.0f, 0.0f)};
        }
    }
    hbg::ecs_asset::InstanceBlob& blob =
        dynamic > 0 ? dynamicBlob : (staticCount > 0 ? staticBlob : defaultBlob);
    std::vector<hbg::Mat4> previousTransforms = blob.previousTransforms;
    if (motion && dynamic == 0 && staticCount == 0) {
        previousTransforms.clear();
        previousTransforms.reserve(blob.transforms.size());
        for (const hbg::Mat4& transform : blob.transforms) {
            hbg::Mat4 previous = transform;
            previous.values[12] -= 0.5f;
            previousTransforms.push_back(previous);
        }
        blob.previousTransforms = previousTransforms;
    }

    double importMs = 0.0;
    double extractMs = 0.0;
    double batchMs = 0.0;
    double sourceMs = 0.0;
    double averageFrameMs = 0.0;
    double steadyFrameMs = 0.0;
    std::string error;
    const auto importBegin = std::chrono::steady_clock::now();
    if (staticCount > 0 &&
        !hbg::ecs_asset::importInstanceGroup(world, assets, staticGroup, staticBlob, &error)) {
        std::fprintf(stderr, "ecs static import failed: %s\n", error.c_str());
        return 1;
    }
    if (dynamic > 0 &&
        !hbg::ecs_asset::importInstanceGroup(world, assets, dynamicGroup, dynamicBlob, &error)) {
        std::fprintf(stderr, "ecs dynamic import failed: %s\n", error.c_str());
        return 1;
    }
    if (staticCount == 0 && dynamic == 0 &&
        !hbg::ecs_asset::importInstanceGroup(world, assets, defaultGroup, defaultBlob, &error)) {
        std::fprintf(stderr, "ecs default import failed: %s\n", error.c_str());
        return 1;
    }
    const auto importEnd = std::chrono::steady_clock::now();
    importMs = milliseconds(importBegin, importEnd);

    std::vector<entt::entity> dynamicEntities;
    if (dynamic > 0) {
        auto view = world.registry().view<hbg::ecs::LocalToWorld>(entt::exclude<hbg::ecs::StaticTag>);
        for (const entt::entity entity : view) {
            dynamicEntities.push_back(entity);
        }
        if (dynamicEntities.size() != dynamic) {
            std::fprintf(stderr, "dynamic entity count mismatch: %zu\n", dynamicEntities.size());
            return 1;
        }

        const hbg::asset::Mesh& cube = assets.mesh(meshHandle);
        for (std::uint32_t index = 0; index < dynamic; ++index) {
            const entt::entity entity = dynamicEntities[index];
            const hbg::Mat4 initial =
                dynamicTransform(index, dynamic, dynamicColumns, dynamicCenterZ, 0.0f);
            world.registry().patch<hbg::ecs::LocalToWorld>(
                entity, [&initial](hbg::ecs::LocalToWorld& component) { component.value = initial; });
            world.registry().patch<hbg::ecs::BuiltinMaterialPropertyUnity_MatrixPreviousM>(
                entity, [&initial](hbg::ecs::BuiltinMaterialPropertyUnity_MatrixPreviousM& component) {
                    component.value = initial;
                });
            world.registry().patch<hbg::ecs::WorldRenderBounds>(
                entity, [&cube, &initial](hbg::ecs::WorldRenderBounds& component) {
                    component.value = hbg::transformBounds(initial, cube.bounds);
                });
            world.registry().patch<hbg::ecs::RenderFilterSettings>(
                entity, [&dynamicFilters, index](hbg::ecs::RenderFilterSettings& component) {
                    component = dynamicFilters[index];
                });
        }
    }

    const hbg::Mat4 groundMatrix = dynamic > 0 ? dynamicGroundTransform() : groundTransform();
    if (shadows) {
        hbg::ecs_asset::InstanceGroup groundGroup;
        groundGroup.mesh = assets.meshName(meshHandle);
        groundGroup.material = assets.materialName(materialHandle);
        groundGroup.count = 1;
        groundGroup.isStatic = true;
        hbg::ecs_asset::InstanceBlob groundBlob;
        groundBlob.count = 1;
        groundBlob.transforms = {groundMatrix};
        if (motion) {
            groundBlob.previousTransforms = groundBlob.transforms;
        }
        if (!hbg::ecs_asset::importInstanceGroup(world, assets, groundGroup, groundBlob, &error)) {
            std::fprintf(stderr, "ecs ground import failed: %s\n", error.c_str());
            return 1;
        }
    }

    hbg::ecs_render::RenderWorld renderWorld;
    renderWorld.reserve(instanceCount);
    const auto extractBegin = std::chrono::steady_clock::now();
    hbg::ecs_render::extractAll(world.registry(), renderWorld);
    const auto extractEnd = std::chrono::steady_clock::now();
    extractMs = milliseconds(extractBegin, extractEnd);

    std::vector<std::uint32_t> dynamicSlots;
    if (dynamic > 0 && staticCount > 0) {
        dynamicSlots.reserve(dynamic);
        for (const entt::entity entity : dynamicEntities) {
            const std::uint32_t slot = renderWorld.find(entity);
            if (slot == hbg::ecs_render::RenderWorld::kInvalidSlot) {
                std::fprintf(stderr, "missing render slot for dynamic entity\n");
                return 1;
            }
            dynamicSlots.push_back(slot);
        }
    }

    hbg::render::RenderScene templateScene;
    templateScene.cameras.push_back(makeCamera(width, height));
    templateScene.lights.push_back(makeLight());

    hbg::ecs_asset::EcsRenderSceneBridge bridge;
    if (!bridge.init(assets, &templateScene, &error) ||
        !bridge.sync(assets, renderWorld, &error, mode == "reference")) {
        std::fprintf(stderr, "ecs bridge failed: %s\n", error.c_str());
        return 1;
    }

    std::vector<hbg::Mat4> referenceTransforms;
    std::vector<hbg::Mat4> referencePreviousTransforms;
    std::vector<hbg::ecs::RenderFilterSettings> referenceFilters;
    const std::size_t referenceObjectOffset = shadows ? 1u : 0u;
    hbg::render::RenderScene reference;
    if (mode == "reference") {
        referenceTransforms = blob.transforms;
        referencePreviousTransforms = previousTransforms;
        if (dynamic > 0) {
            referenceTransforms.clear();
            referencePreviousTransforms.clear();
            referenceFilters.reserve(dynamic);
            referenceTransforms.reserve(dynamic);
            referencePreviousTransforms.reserve(dynamic);
            for (const entt::entity entity : dynamicEntities) {
                referenceTransforms.push_back(
                    world.registry().get<hbg::ecs::LocalToWorld>(entity).value);
                const auto* previous =
                    world.registry().try_get<hbg::ecs::BuiltinMaterialPropertyUnity_MatrixPreviousM>(
                        entity);
                referencePreviousTransforms.push_back(previous != nullptr
                                                          ? previous->value
                                                          : referenceTransforms.back());
                referenceFilters.push_back(
                    world.registry().get<hbg::ecs::RenderFilterSettings>(entity));
            }
        }
        reference = makeReferenceScene(assets, referenceTransforms, referencePreviousTransforms,
                                       referenceFilters, templateScene, groundMatrix, shadows);
    }
    hbg::render::RenderScene& scene = mode == "reference" ? reference : bridge.scene();

    hbg::Window window;
    hbg::WindowDesc windowDesc;
    windowDesc.width = width;
    windowDesc.height = height;
    windowDesc.title = "ecs render smoke";
    windowDesc.resizable = false;
    if (!window.init(windowDesc)) {
        std::fprintf(stderr, "window initialization failed\n");
        return 1;
    }

    hbg::gfx::Device device;
    hbg::gfx::DeviceDesc deviceDesc;
    deviceDesc.backend = backend;
    deviceDesc.nativeWindow = window.nativeHandle();
    deviceDesc.width = width;
    deviceDesc.height = height;
    deviceDesc.vsync = false;
    if (!device.init(deviceDesc)) {
        std::fprintf(stderr, "device initialization failed\n");
        window.shutdown();
        return 1;
    }

    hbg::render::ForwardRenderer renderer;
    if (!renderer.init(device.resources(), scene, width, height)) {
        std::fprintf(stderr, "forward renderer initialization failed\n");
        renderer.shutdown(device.resources());
        device.shutdown();
        window.shutdown();
        return 1;
    }
    hbg::render::FrameSettings frameSettings =
        hbg::render::FrameSettings::defaults(hbg::render::FrameSettingsRenderType::Camera);
    frameSettings.setLitShaderMode(deferred ? hbg::render::LitShaderMode::Deferred
                                            : hbg::render::LitShaderMode::Forward);
    hbg::render::PipelineSettings pipelineSettings = hbg::render::PipelineSettings::defaults();
    if (deferred) {
        pipelineSettings.supportedLitShaderMode = hbg::render::SupportedLitShaderMode::Both;
    }
    if (motion) {
        frameSettings.setEnabled(hbg::render::FrameSettingsField::MotionVectors, true);
        frameSettings.setEnabled(hbg::render::FrameSettingsField::ObjectMotionVectors, true);
    }
    renderer.setSettings(pipelineSettings, frameSettings);
    renderer.setShadowsEnabled(shadows);
    renderer.setDebugDisplayMode(motion ? hbg::render::DebugDisplayMode::MotionVectors
                                        : hbg::render::DebugDisplayMode::None);

    if (!validateInstanceStore(device.resources())) {
        std::fprintf(stderr, "instance store validation failed\n");
        renderer.shutdown(device.resources());
        device.shutdown();
        window.shutdown();
        return 1;
    }

    std::unique_ptr<hbg::ecs_render::InstanceStore> ecsStore;
    std::unique_ptr<hbg::ecs_render::GraphicsArchetypeRegistry> ecsArchetypes;
    std::unique_ptr<hbg::ecs_render::InstanceStoreBatchAllocator> ecsAllocator;
    std::unique_ptr<hbg::ecs_render::BatchTable> ecsBatches;
    std::unique_ptr<hbg::ecs_render::EcsBatchBuilder> ecsBuilder;
    std::unique_ptr<hbg::ecs_render::EcsBatchDrawSource> ecsSource;
    std::unique_ptr<hbg::ecs_render::DirtyTracker> ecsDirty;
    std::unique_ptr<hbg::ecs_render::DirtyObserver> ecsObserver;

    if (mode == "ecs") {
        ecsStore = std::make_unique<hbg::ecs_render::InstanceStore>();
        hbg::ecs_render::InstanceStoreConfig storeConfig;
        const std::uint64_t instanceBytes =
            static_cast<std::uint64_t>(instanceCount) * 128ull;
        storeConfig.allocatorBytes = std::max(8ull << 20, instanceBytes * 2ull);
        storeConfig.initialBufferBytes = std::max(64ull << 10, instanceBytes);
        storeConfig.maxBufferBytes = std::max(1ull << 20, instanceBytes * 2ull);
        storeConfig.copyChunkBytes = 16ull << 10;
        storeConfig.name = "ecs.smoke.instanceStore";
        if (!ecsStore->initialize(&device.resources(), makeInstanceLayout(), storeConfig)) {
            std::fprintf(stderr, "ecs instance store initialization failed\n");
            renderer.shutdown(device.resources());
            device.shutdown();
            window.shutdown();
            return 1;
        }

        ecsArchetypes = std::make_unique<hbg::ecs_render::GraphicsArchetypeRegistry>();
        const std::uint32_t archetype =
            ecsArchetypes->findOrAdd(hbg::ecs_render::GraphicsArchetype({}, 64));
        ecsAllocator = std::make_unique<hbg::ecs_render::InstanceStoreBatchAllocator>(
            *ecsStore, *ecsArchetypes);
        ecsBatches = std::make_unique<hbg::ecs_render::BatchTable>(
            hbg::ecs_render::BatchTableConfig{65536, 2, ecsAllocator.get()});
        ecsBuilder = std::make_unique<hbg::ecs_render::EcsBatchBuilder>(
            *ecsBatches, *ecsStore, archetype, staticCount > 0 ? 1000u : 1024u);
        const auto batchBegin = std::chrono::steady_clock::now();
        const bool built = ecsBuilder->rebuild(renderWorld, &error);
        batchMs = milliseconds(batchBegin, std::chrono::steady_clock::now());
        if (!built) {
            std::fprintf(stderr, "ecs batch build failed: %s\n", error.c_str());
            renderer.setDrawSource(nullptr);
            ecsBuilder.reset();
            ecsBatches.reset();
            ecsAllocator.reset();
            ecsStore->shutdown();
            renderer.shutdown(device.resources());
            device.shutdown();
            window.shutdown();
            return 1;
        }

        ecsSource = std::make_unique<hbg::ecs_render::EcsBatchDrawSource>(
            *ecsBatches, *ecsStore, renderWorld, bridge, scene);
        const auto sourceBegin = std::chrono::steady_clock::now();
        ecsSource->rebuild();
        sourceMs = milliseconds(sourceBegin, std::chrono::steady_clock::now());
        renderer.setDrawSource(ecsSource.get());

        if (dynamic > 0 || staticCount > 0) {
            ecsDirty = std::make_unique<hbg::ecs_render::DirtyTracker>();
            ecsDirty->reserve(renderWorld.slotCount());
            if (dynamic > 0) {
                ecsObserver = std::make_unique<hbg::ecs_render::DirtyObserver>(
                    world.registry(), renderWorld, *ecsDirty);
            }
        }
    }

    std::uint32_t dynamicUpdates = 0;
    const std::uint32_t initialSlotsWritten = ecsBuilder ? ecsBuilder->slotsWritten() : 0;
    const std::uint64_t initialBytesWritten = ecsBuilder ? ecsBuilder->bytesWritten() : 0;
    std::uint32_t lastSlotsWritten = 0;
    std::uint64_t lastBytesWritten = 0;
    int exitCode = 0;
    const auto frameBegin = std::chrono::steady_clock::now();
    const std::uint32_t warmupFrames = frames > 10u ? 10u : 0u;
    std::vector<double> frameDurations;
    frameDurations.reserve(frames);
    double dynamicPatchTotalMs = 0.0;
    double extractDirtyTotalMs = 0.0;
    double builderUpdateTotalMs = 0.0;
    double sourceRebuildTotalMs = 0.0;
    double renderTotalMs = 0.0;
    std::uint32_t profileFrames = 0;

    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        const auto currentFrameBegin = std::chrono::steady_clock::now();
        double dynamicPatchMs = 0.0;
        double extractDirtyMs = 0.0;
        double builderUpdateMs = 0.0;
        double sourceRebuildMs = 0.0;
        double renderMs = 0.0;
        if (frame > 0 && dynamic > 0) {
            const auto dynamicPatchBegin = std::chrono::steady_clock::now();
            const float time = static_cast<float>(frame) / 60.0f;
            const hbg::asset::Mesh& cube = assets.mesh(meshHandle);
            for (std::uint32_t index = 0; index < dynamic; ++index) {
                const entt::entity entity = dynamicEntities[index];
                hbg::ecs::LocalToWorld& localToWorld =
                    world.registry().get<hbg::ecs::LocalToWorld>(entity);
                const hbg::Mat4 previous = localToWorld.value;
                const hbg::Mat4 current =
                    dynamicTransform(index, dynamic, dynamicColumns, dynamicCenterZ, time);
                const hbg::ecs::RenderFilterSettings filter =
                    dynamicFilter(index, frame, toggleFilter, staticCount == 0);
                dynamicFilters[index] = filter;

                world.registry()
                    .get<hbg::ecs::BuiltinMaterialPropertyUnity_MatrixPreviousM>(entity)
                    .value = previous;
                world.registry().get<hbg::ecs::WorldRenderBounds>(entity).value =
                    hbg::transformBounds(current, cube.bounds);
                if (staticCount > 0 && ecsDirty != nullptr) {
                    world.registry().get<hbg::ecs::RenderFilterSettings>(entity) = filter;
                    localToWorld.value = current;
                    hbg::ecs_render::DirtyFlags flags =
                        hbg::ecs_render::DirtyFlags::Transform |
                        hbg::ecs_render::DirtyFlags::Bounds |
                        hbg::ecs_render::DirtyFlags::Property;
                    if (toggleFilter) {
                        flags |= hbg::ecs_render::DirtyFlags::Structural;
                    }
                    ecsDirty->mark(dynamicSlots[index], flags);
                } else {
                    if (toggleFilter) {
                        world.registry().patch<hbg::ecs::RenderFilterSettings>(
                            entity, [&filter](hbg::ecs::RenderFilterSettings& component) {
                                component = filter;
                            });
                    } else {
                        world.registry().get<hbg::ecs::RenderFilterSettings>(entity) = filter;
                    }
                    localToWorld.value = current;
                    world.registry().patch<hbg::ecs::LocalToWorld>(
                        entity, [](hbg::ecs::LocalToWorld&) {});
                }

                if (mode == "reference") {
                    hbg::render::RenderObject& object =
                        reference.objects[referenceObjectOffset + index];
                    object.world = current;
                    object.prevWorld = previous;
                    object.worldBounds = hbg::transformBounds(current, cube.bounds);
                    applyFilter(object, filter);
                }
            }
            dynamicPatchMs =
                milliseconds(dynamicPatchBegin, std::chrono::steady_clock::now());

            ++dynamicUpdates;
            if (mode == "reference") {
                reference.recomputeBounds();
            }
            if (ecsBuilder != nullptr && ecsDirty != nullptr) {
                const auto extractDirtyBegin = std::chrono::steady_clock::now();
                hbg::ecs_render::extractDirty(world.registry(), renderWorld, *ecsDirty);
                extractDirtyMs =
                    milliseconds(extractDirtyBegin, std::chrono::steady_clock::now());
                const auto builderUpdateBegin = std::chrono::steady_clock::now();
                if (!ecsBuilder->update(renderWorld, *ecsDirty, &error)) {
                    std::fprintf(stderr, "ecs batch update failed: %s\n", error.c_str());
                    exitCode = 1;
                    break;
                }
                builderUpdateMs =
                    milliseconds(builderUpdateBegin, std::chrono::steady_clock::now());
                lastSlotsWritten = ecsBuilder->slotsWritten();
                lastBytesWritten = ecsBuilder->bytesWritten();
                const std::uint64_t minimumBytes =
                    static_cast<std::uint64_t>(dynamic) * ecsStore->stride();
                if (lastSlotsWritten < dynamic || lastSlotsWritten > dynamic * 2u ||
                    lastBytesWritten < minimumBytes || lastBytesWritten > minimumBytes * 2ull) {
                    std::fprintf(stderr,
                                 "ecs incremental upload mismatch: slots=%u bytes=%llu expected=%u..%u/%llu..%llu\n",
                                 lastSlotsWritten,
                                 static_cast<unsigned long long>(lastBytesWritten), dynamic,
                                 dynamic * 2u,
                                 static_cast<unsigned long long>(minimumBytes),
                                 static_cast<unsigned long long>(minimumBytes * 2ull));
                    exitCode = 1;
                    break;
                }
                const auto sourceRebuildBegin = std::chrono::steady_clock::now();
                ecsSource->rebuild();
                sourceRebuildMs =
                    milliseconds(sourceRebuildBegin, std::chrono::steady_clock::now());
                ecsDirty->endFrame();
            }
        }

        if (staticCount > 0 && ecsBuilder != nullptr && ecsDirty != nullptr) {
            if (!ecsBuilder->update(renderWorld, *ecsDirty, &error)) {
                std::fprintf(stderr, "ecs static batch update failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            const std::uint32_t staticSlots = ecsBuilder->slotsWritten();
            const std::uint64_t staticBytes = ecsBuilder->bytesWritten();
            if (staticSlots != 0 || staticBytes != 0) {
                std::fprintf(stderr, "static scene uploaded data: slots=%u bytes=%llu\n",
                             staticSlots, static_cast<unsigned long long>(staticBytes));
                exitCode = 1;
                break;
            }
            if (dynamic == 0) {
                lastSlotsWritten = staticSlots;
                lastBytesWritten = staticBytes;
            }
            ecsDirty->endFrame();
        }

        if (toggleShadows) {
            renderer.setShadowsEnabled(shadows && (frame % 2u) == 0u);
        }
        const auto renderBegin = std::chrono::steady_clock::now();
        renderer.render(scene, width, height, static_cast<float>(frame) / 60.0f);
        renderMs = milliseconds(renderBegin, std::chrono::steady_clock::now());
        if (frame + 1 == frames && !screenshot.empty()) {
            bgfx::requestScreenShot(BGFX_INVALID_HANDLE, screenshot.c_str());
        }
        bgfx::frame();
        device.resources().endFrame();
        if (ecsBuilder) {
            ecsBuilder->endFrame();
        }
        if (frame >= warmupFrames && !(frame + 1 == frames && !screenshot.empty())) {
            frameDurations.push_back(
                milliseconds(currentFrameBegin, std::chrono::steady_clock::now()));
            dynamicPatchTotalMs += dynamicPatchMs;
            extractDirtyTotalMs += extractDirtyMs;
            builderUpdateTotalMs += builderUpdateMs;
            sourceRebuildTotalMs += sourceRebuildMs;
            renderTotalMs += renderMs;
            ++profileFrames;
        }
    }

    const auto frameEnd = std::chrono::steady_clock::now();
    if (frames > 0) {
        averageFrameMs = milliseconds(frameBegin, frameEnd) / static_cast<double>(frames);
    }
    steadyFrameMs = averageFrameMs;
    if (!frameDurations.empty()) {
        std::sort(frameDurations.begin(), frameDurations.end());
        steadyFrameMs = frameDurations[frameDurations.size() / 2u];
    }
    const hbg::render::ForwardRenderer::FrameDiagnostics diagnostics = renderer.frameDiagnostics();
    const bgfx::Stats* stats = bgfx::getStats();
    const std::uint32_t drawCalls = stats != nullptr ? stats->numDraw : 0;
    double cpuSubmitMs = 0.0;
    double gpuFrameMs = 0.0;
    if (stats != nullptr) {
        cpuSubmitMs = stats->cpuTimerFreq > 0
                          ? static_cast<double>(stats->cpuTimeFrame) * 1000.0 /
                                static_cast<double>(stats->cpuTimerFreq)
                          : 0.0;
        gpuFrameMs = stats->gpuTimerFreq > 0
                         ? static_cast<double>(stats->gpuTimeEnd - stats->gpuTimeBegin) * 1000.0 /
                               static_cast<double>(stats->gpuTimerFreq)
                         : 0.0;
        if (gpuFrameMs <= 0.0 && stats->latencyGpu > 0) {
            gpuFrameMs = static_cast<double>(stats->latencyGpu) / 1000000.0;
        }
    }
    const std::uint32_t visibleTarget = staticCount > 0 ? visibleCount : 0;
    std::printf("mode=%s objects=%zu instances=%u meshes=%zu materials=%zu draws=%u passes=%u "
                "ecs_source=%d ecs_batches=%u visible_instances=%llu ecs_transparent=%u static=%u "
                "visible=%u dynamic=%u dynamic_updates=%u ecs_initial_slots=%u "
                "ecs_initial_bytes=%llu ecs_last_slots=%u ecs_last_bytes=%llu shadows=%d deferred=%d "
                "deferred_active=%d motion=%d transparent=%d unlit=%d\n",
                mode.c_str(), scene.objects.size(), instanceCount, scene.meshes.size(),
                scene.materials.size(), drawCalls, diagnostics.passCount,
                diagnostics.ecsDrawSource ? 1 : 0, diagnostics.ecsDrawBatches,
                static_cast<unsigned long long>(diagnostics.opaqueInstances),
                diagnostics.ecsTransparentItems, staticCount, visibleTarget, dynamic, dynamicUpdates,
                initialSlotsWritten,
                static_cast<unsigned long long>(initialBytesWritten), lastSlotsWritten,
                static_cast<unsigned long long>(lastBytesWritten), shadows ? 1 : 0,
                deferred ? 1 : 0, diagnostics.deferred ? 1 : 0, motion ? 1 : 0,
                transparent ? 1 : 0, unlit ? 1 : 0);
    if (staticCount > 0) {
        const hbg::ecs_render::BatchTableStats batchStats =
            ecsBatches ? ecsBatches->stats() : hbg::ecs_render::BatchTableStats{};
        const hbg::ecs_render::InstanceStoreStats storeStats =
            ecsStore ? ecsStore->stats() : hbg::ecs_render::InstanceStoreStats{};
        const double profileScale = profileFrames > 0 ? 1.0 / profileFrames : 0.0;
        std::printf("bench static=%u dynamic=%u instances=%u visible=%u import_ms=%.1f "
                    "extract_ms=%.1f batch_ms=%.1f source_ms=%.1f avg_frame_ms=%.3f "
                    "steady_frame_ms=%.3f fps=%.1f avg_fps=%.1f cpu_submit_ms=%.3f "
                    "gpu_frame_ms=%.3f patch_ms=%.2f dirty_ms=%.2f update_ms=%.2f rebuild_ms=%.2f "
                    "render_ms=%.2f draw=%u passes=%u ecs_batches=%u visible_instances=%llu "
                    "batch_active=%u batch_capacity=%llu batch_gpu_bytes=%llu store_physical=%llu "
                    "store_used=%llu gpu_memory=%lld rt_memory=%lld\n",
                    staticCount, dynamic, instanceCount, visibleCount, importMs, extractMs, batchMs,
                    sourceMs, averageFrameMs, steadyFrameMs,
                    steadyFrameMs > 0.0 ? 1000.0 / steadyFrameMs : 0.0,
                    averageFrameMs > 0.0 ? 1000.0 / averageFrameMs : 0.0, cpuSubmitMs, gpuFrameMs,
                    dynamicPatchTotalMs * profileScale, extractDirtyTotalMs * profileScale,
                    builderUpdateTotalMs * profileScale, sourceRebuildTotalMs * profileScale,
                    renderTotalMs * profileScale, drawCalls, diagnostics.passCount,
                    diagnostics.ecsDrawBatches,
                    static_cast<unsigned long long>(diagnostics.opaqueInstances),
                    batchStats.activeBatches,
                    static_cast<unsigned long long>(batchStats.totalCapacity),
                    static_cast<unsigned long long>(batchStats.gpuBytes),
                    static_cast<unsigned long long>(storeStats.physicalBytes),
                    static_cast<unsigned long long>(storeStats.usedBytes),
                    stats != nullptr ? static_cast<long long>(stats->gpuMemoryUsed) : 0ll,
                    stats != nullptr ? static_cast<long long>(stats->rtMemoryUsed) : 0ll);
    }

    ecsObserver.reset();
    ecsDirty.reset();
    renderer.setDrawSource(nullptr);
    ecsSource.reset();
    ecsBuilder.reset();
    ecsBatches.reset();
    ecsAllocator.reset();
    if (ecsStore) {
        ecsStore->shutdown();
    }
    renderer.shutdown(device.resources());
    device.shutdown();
    window.shutdown();
    return exitCode;
}


