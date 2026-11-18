#include "app/backend.h"
#include "app/window.h"
#include "core/log.h"
#include "core/math.h"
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
                                           const hbg::render::RenderScene& templateScene,
                                           bool includeGround) {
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
        ground.world = groundTransform();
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
    std::string mode = "ecs";
    std::string screenshot;
    bool shadows = false;
    bool deferred = false;
    bool motion = false;
    bool transparent = false;
    bool unlit = false;
    bgfx::RendererType::Enum backend = bgfx::RendererType::Direct3D11;

    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--mode=reference") {
            mode = "reference";
        } else if (argument == "--mode=ecs") {
            mode = "ecs";
        } else if (argument.rfind("--frames=", 0) == 0) {
            frames = static_cast<std::uint32_t>(std::strtoul(argument.c_str() + 9, nullptr, 10));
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
        } else if (argument.rfind("--backend=", 0) == 0) {
            const auto parsed = hbg::parseBackend(argument.substr(10));
            if (!parsed.has_value()) {
                std::fprintf(stderr, "unknown backend: %s\n", argument.c_str() + 10);
                return 2;
            }
            backend = *parsed;
        } else {
            std::fprintf(stderr, "usage: %s [--mode=ecs|reference] [--backend=d3d11|vulkan] "
                                 "[--frames=N] [--screenshot=path] [--shadows] [--deferred] [--motion] "
                                 "[--transparent] [--unlit]\n",
                         argv[0]);
            return 2;
        }
    }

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

    hbg::ecs_asset::InstanceGroup group;
    group.mesh = assets.meshName(meshHandle);
    group.material = assets.materialName(materialHandle);
    group.count = 3;
    group.isStatic = true;

    hbg::ecs_asset::InstanceBlob blob;
    blob.count = 3;
    if (transparent) {
        blob.transforms = {translation(0.0f, 0.0f, 0.8f), translation(0.0f, 0.0f, 0.0f),
                           translation(0.0f, 0.0f, -0.8f)};
    } else {
        blob.transforms = {translation(-1.5f, 0.0f, 0.0f), translation(0.0f, 0.0f, 0.0f),
                           translation(1.5f, 0.0f, 0.0f)};
    }
    std::vector<hbg::Mat4> previousTransforms;
    if (motion) {
        previousTransforms.reserve(blob.transforms.size());
        for (const hbg::Mat4& transform : blob.transforms) {
            hbg::Mat4 previous = transform;
            previous.values[12] -= 0.5f;
            previousTransforms.push_back(previous);
        }
        blob.previousTransforms = previousTransforms;
    }

    std::string error;
    if (!hbg::ecs_asset::importInstanceGroup(world, assets, group, blob, &error)) {
        std::fprintf(stderr, "ecs import failed: %s\n", error.c_str());
        return 1;
    }

    if (shadows) {
        hbg::ecs_asset::InstanceGroup groundGroup;
        groundGroup.mesh = assets.meshName(meshHandle);
        groundGroup.material = assets.materialName(materialHandle);
        groundGroup.count = 1;
        groundGroup.isStatic = true;
        hbg::ecs_asset::InstanceBlob groundBlob;
        groundBlob.count = 1;
        groundBlob.transforms = {groundTransform()};
        if (motion) {
            groundBlob.previousTransforms = groundBlob.transforms;
        }
        if (!hbg::ecs_asset::importInstanceGroup(world, assets, groundGroup, groundBlob, &error)) {
            std::fprintf(stderr, "ecs ground import failed: %s\n", error.c_str());
            return 1;
        }
    }

    hbg::ecs_render::RenderWorld renderWorld;
    hbg::ecs_render::extractAll(world.registry(), renderWorld);

    hbg::render::RenderScene templateScene;
    templateScene.cameras.push_back(makeCamera(width, height));
    templateScene.lights.push_back(makeLight());

    hbg::ecs_asset::EcsRenderSceneBridge bridge;
    if (!bridge.init(assets, &templateScene, &error) || !bridge.sync(assets, renderWorld, &error)) {
        std::fprintf(stderr, "ecs bridge failed: %s\n", error.c_str());
        return 1;
    }

    hbg::render::RenderScene reference;
    if (mode == "reference") {
        reference =
            makeReferenceScene(assets, blob.transforms, previousTransforms, templateScene, shadows);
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

    if (mode == "ecs") {
        ecsStore = std::make_unique<hbg::ecs_render::InstanceStore>();
        hbg::ecs_render::InstanceStoreConfig storeConfig;
        storeConfig.allocatorBytes = 8ull << 20;
        storeConfig.initialBufferBytes = 64ull << 10;
        storeConfig.maxBufferBytes = 1ull << 20;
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
            *ecsBatches, *ecsStore, archetype, 1024);
        if (!ecsBuilder->rebuild(renderWorld, &error)) {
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
        ecsSource->rebuild();
        renderer.setDrawSource(ecsSource.get());
    }

    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        renderer.render(scene, width, height, static_cast<float>(frame) / 60.0f);
        if (frame + 1 == frames && !screenshot.empty()) {
            bgfx::requestScreenShot(BGFX_INVALID_HANDLE, screenshot.c_str());
        }
        bgfx::frame();
        device.resources().endFrame();
        if (ecsBuilder) {
            ecsBuilder->endFrame();
        }
    }

    const hbg::render::ForwardRenderer::FrameDiagnostics diagnostics = renderer.frameDiagnostics();
    const bgfx::Stats* stats = bgfx::getStats();
    const std::uint32_t drawCalls = stats != nullptr ? stats->numDraw : 0;
    std::printf("mode=%s objects=%zu meshes=%zu materials=%zu draws=%u passes=%u ecs_source=%d "
                "ecs_batches=%u ecs_transparent=%u shadows=%d deferred=%d deferred_active=%d motion=%d "
                "transparent=%d unlit=%d\n",
                mode.c_str(), scene.objects.size(), scene.meshes.size(), scene.materials.size(),
                drawCalls, diagnostics.passCount, diagnostics.ecsDrawSource ? 1 : 0,
                diagnostics.ecsDrawBatches, diagnostics.ecsTransparentItems, shadows ? 1 : 0,
                deferred ? 1 : 0, diagnostics.deferred ? 1 : 0, motion ? 1 : 0,
                transparent ? 1 : 0, unlit ? 1 : 0);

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
    return 0;
}


