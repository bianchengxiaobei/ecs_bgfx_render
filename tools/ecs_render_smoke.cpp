#include "app/backend.h"
#include "app/debug_ui.h"
#include "app/window.h"
#include "asset/gltf_loader.h"
#include "core/log.h"
#include "core/math.h"
#include "ecs/components.h"
#include "ecs/systems/editor_actions.h"
#include "ecs/systems/frozen.h"
#include "ecs/world.h"
#include "ecs_asset/asset_registry.h"
#include "ecs_asset/ecs_render_scene.h"
#include "ecs_asset/instance_blob.h"
#include "ecs_asset/material_override.h"
#include "ecs_asset/scene_importer.h"
#include "ecs_asset/scene_streaming.h"
#include "ecs_debug/debug_settings.h"
#include "ecs_debug/stats.h"
#include "ecs_lighting/apv.h"
#include "ecs_lighting/probes.h"
#include "ecs_render/batch_builder.h"
#include "ecs_render/batch_table.h"
#include "ecs_render/culling.h"
#include "ecs_render/culling_splits.h"
#include "ecs_render/culling_views.h"
#include "ecs_render/draw_command.h"
#include "ecs_render/ecs_batch_draw_source.h"
#include "ecs_render/extraction.h"
#include "ecs_render/graphics_archetype.h"
#include "ecs_render/instance_batch_allocator.h"
#include "ecs_render/instance_store.h"
#include "ecs_render/lod.h"
#include "ecs_render/material_property_registry.h"
#include "ecs_render/upload.h"
#include "gfx/device.h"
#include "render/camera/view_state.h"
#include "render/passes/forward_renderer.h"

#include <bgfx/bgfx.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

struct TexturePropertyA {
    hbg::Vec4 value;
};
struct TexturePropertyB {
    hbg::Vec4 value;
};
struct TexturePropertyC {
    hbg::Vec4 value;
};
struct TexturePropertyD {
    hbg::Vec4 value;
};
struct TexturePropertyE {
    hbg::Vec4 value;
};
struct TexturePropertyF {
    hbg::Vec4 value;
};

struct SmokeCustomMaterialProperty {
    hbg::Vec4 value;
};

hbg::asset::Mesh makeCubeMesh(const bool withUv1 = true) {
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
    for (hbg::asset::MeshVertex& vertex : mesh.vertices) {
        vertex.tangent = hbg::Vec4(1.0f, 0.0f, 0.0f, 1.0f);
        vertex.texcoord0 = hbg::Vec2(0.5f, 0.5f);
        if (withUv1) {
            vertex.texcoord1 = hbg::Vec2(vertex.position.x + 0.5f, vertex.position.y + 0.5f);
        }
    }
    mesh.hasTangents = true;
    mesh.hasUv0 = true;
    mesh.hasUv1 = withUv1;
    mesh.bounds.min = hbg::Vec3(-0.5f, -0.5f, -0.5f);
    mesh.bounds.max = hbg::Vec3(0.5f, 0.5f, 0.5f);

    hbg::asset::SubMesh submesh;
    submesh.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
    submesh.bounds = mesh.bounds;
    mesh.submeshes.push_back(submesh);
    return mesh;
}

hbg::asset::Mesh makePlaneMesh() {
    hbg::asset::Mesh mesh;
    mesh.name = "plane";
    mesh.vertices.resize(4);
    mesh.vertices[0].position = hbg::Vec3(-1.0f, -1.0f, 0.0f);
    mesh.vertices[1].position = hbg::Vec3(1.0f, -1.0f, 0.0f);
    mesh.vertices[2].position = hbg::Vec3(1.0f, 1.0f, 0.0f);
    mesh.vertices[3].position = hbg::Vec3(-1.0f, 1.0f, 0.0f);
    mesh.indices = {0, 1, 2, 0, 2, 3};
    for (hbg::asset::MeshVertex& vertex : mesh.vertices) {
        vertex.normal = hbg::Vec3(0.0f, 0.0f, 1.0f);
        vertex.tangent = hbg::Vec4(1.0f, 0.0f, 0.0f, 1.0f);
        vertex.texcoord0 = hbg::Vec2(vertex.position.x * 0.5f + 0.5f,
                                     vertex.position.y * 0.5f + 0.5f);
    }
    mesh.hasNormals = true;
    mesh.hasTangents = true;
    mesh.hasUv0 = true;
    mesh.bounds.min = hbg::Vec3(-1.0f, -1.0f, 0.0f);
    mesh.bounds.max = hbg::Vec3(1.0f, 1.0f, 0.0f);

    hbg::asset::SubMesh submesh;
    submesh.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
    submesh.bounds = mesh.bounds;
    mesh.submeshes.push_back(submesh);
    return mesh;
}

hbg::Mat4 translation(float x, float y, float z);

hbg::asset::Mesh makeSkinBarMesh(const bool oneBone, const bool fourBone, const bool sparse,
                                   const bool morph, const bool skinned,
                                   const bool sparse12 = false,
                                   const std::uint32_t morphTargetCount = 1) {
    hbg::asset::Mesh mesh;
    mesh.name = "skin_bar";
    mesh.vertices.resize(6);
    for (std::uint32_t row = 0; row < 3; ++row) {
        const float y = static_cast<float>(row);
        mesh.vertices[row * 2 + 0].position = hbg::Vec3(-0.25f, y, 0.0f);
        mesh.vertices[row * 2 + 1].position = hbg::Vec3(0.25f, y, 0.0f);
        mesh.vertices[row * 2 + 0].texcoord0 = hbg::Vec2(0.0f, y * 0.5f);
        mesh.vertices[row * 2 + 1].texcoord0 = hbg::Vec2(1.0f, y * 0.5f);
    }
    mesh.indices = {0, 1, 3, 0, 3, 2, 2, 3, 5, 2, 5, 4};
    mesh.boneWeights.resize(6);
    for (std::uint32_t row = 0; row < 3; ++row) {
        const float w1 = row == 0 ? 0.0f : (row == 1 ? 0.5f : 1.0f);
        const float w0 = 1.0f - w1;
        for (std::uint32_t column = 0; column < 2; ++column) {
            const std::uint32_t index = row * 2 + column;
            const hbg::Vec4 joints = oneBone ? hbg::Vec4(1.0f, 0.0f, 0.0f, 0.0f)
                                             : (fourBone ? hbg::Vec4(0.0f, 1.0f, 0.0f, 1.0f)
                                                         : hbg::Vec4(0.0f, 1.0f, 0.0f, 0.0f));
            const hbg::Vec4 weights = oneBone ? hbg::Vec4(1.0f, 0.0f, 0.0f, 0.0f)
                                              : (fourBone ? hbg::Vec4(0.4f, 0.3f, 0.2f, 0.1f)
                                                          : hbg::Vec4(w0, w1, 0.0f, 0.0f));
            mesh.boneWeights[index].weights = sparse ? hbg::Vec4(0.125f, 0.125f, 0.125f, 0.125f) : weights;
            mesh.boneWeights[index].extraWeights = sparse ? hbg::Vec4(0.125f, 0.125f, 0.125f, 0.125f)
                                                          : hbg::Vec4(0.0f, 0.0f, 0.0f, 0.0f);
            mesh.boneWeights[index].joints = sparse
                ? std::array<std::uint32_t, 4>{0, 1, 2, 3}
                : (oneBone ? std::array<std::uint32_t, 4>{1, 0, 0, 0}
                           : (fourBone ? std::array<std::uint32_t, 4>{0, 1, 0, 1}
                                       : std::array<std::uint32_t, 4>{0, 1, 0, 0}));
            mesh.boneWeights[index].extraJoints = sparse
                ? std::array<std::uint32_t, 4>{4, 5, 6, 7}
                : std::array<std::uint32_t, 4>{0, 0, 0, 0};
            mesh.vertices[index].skinJoints = sparse ? hbg::Vec4(0.0f, 1.0f, 2.0f, 3.0f) : joints;
            mesh.vertices[index].skinWeights = sparse ? mesh.boneWeights[index].weights : weights;
        }
    }
    if (sparse12) {
        mesh.skinInfluenceRanges.resize(mesh.vertices.size());
        for (std::size_t vertex = 0; vertex < mesh.vertices.size(); ++vertex) {
            const std::uint32_t first = static_cast<std::uint32_t>(mesh.skinInfluences.size());
            for (std::uint32_t influence = 0; influence < 12; ++influence) {
                mesh.skinInfluences.push_back(
                    hbg::asset::SkinInfluence{1.0f / 12.0f, influence});
            }
            mesh.skinInfluenceRanges[vertex] =
                hbg::asset::SkinInfluenceRange{
                    first, static_cast<std::uint32_t>(mesh.skinInfluences.size()) - first};
            mesh.vertices[vertex].skinJoints = hbg::Vec4(0.0f, 1.0f, 2.0f, 3.0f);
            mesh.vertices[vertex].skinWeights = hbg::Vec4(0.25f, 0.25f, 0.25f, 0.25f);
        }
    }
    mesh.hasSkin = skinned;
    mesh.hasTangents = false;
    mesh.hasUv0 = true;
    mesh.hasUv1 = true;
    mesh.recomputeBounds();
    mesh.generateNormals();

    if (morph) {
        mesh.morphTargets.resize(morphTargetCount);
        for (std::uint32_t targetIndex = 0; targetIndex < morphTargetCount; ++targetIndex) {
            hbg::asset::MorphTarget& target = mesh.morphTargets[targetIndex];
            target.name = "Shift" + std::to_string(targetIndex + 1u);
            target.positionDeltas.assign(
                mesh.vertices.size(),
                hbg::Vec3(0.35f + 0.05f * static_cast<float>(targetIndex), 0.0f, 0.0f));
        }
        mesh.morphWeights.assign(morphTargetCount, 0.0f);
        mesh.morphWeights.back() = 1.0f;
    }

    hbg::asset::SubMesh submesh;
    submesh.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
    submesh.bounds = mesh.bounds;
    mesh.submeshes.push_back(submesh);
    return mesh;
}

constexpr float kSkinBoundsTestOffset = 20.0f;

hbg::asset::Skin makeSkinBar(const float angle, const bool sparse = false,
                             const float offsetX = 0.0f, const bool sparse12 = false,
                             const bool manyBones = false) {
    hbg::asset::Skin skin;
    skin.boneCount = manyBones ? 96u : (sparse12 ? 12u : (sparse ? 8u : 2u));
    hbg::Mat4 inverseBind0 = hbg::Mat4::identity();
    hbg::Mat4 inverseBind1 = translation(0.0f, -1.0f, 0.0f);
    hbg::Mat4 rotation = hbg::Mat4::identity();
    rotation.values[0] = std::cos(angle);
    rotation.values[1] = std::sin(angle);
    rotation.values[4] = -std::sin(angle);
    rotation.values[5] = std::cos(angle);
    const hbg::Mat4 joint1 = translation(0.0f, 1.0f, 0.0f) * rotation;
    skin.jointWorld = {hbg::Mat4::identity(), joint1};
    skin.inverseBindMatrices = {inverseBind0, inverseBind1};
    skin.matrices = {inverseBind0, joint1 * inverseBind1};
    if (sparse || manyBones) {
        for (std::uint32_t index = 2; index < skin.boneCount; ++index) {
            const float t = static_cast<float>(index) / 7.0f;
            hbg::Mat4 bone = translation(t * 0.35f, t * 1.4f, 0.0f) * rotation;
            skin.jointWorld.push_back(bone);
            skin.inverseBindMatrices.push_back(hbg::Mat4::identity());
            skin.matrices.push_back(translation(0.0f, 0.0f, 0.0f) * bone);
        }
    }
    if (offsetX != 0.0f) {
        const hbg::Mat4 offset = translation(offsetX, 0.0f, 0.0f);
        for (hbg::Mat4& matrix : skin.jointWorld) {
            matrix = offset * matrix;
        }
        for (hbg::Mat4& matrix : skin.matrices) {
            matrix = offset * matrix;
        }
    }
    return skin;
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

hbg::Mat4 skinBenchTransform(const std::uint32_t index, const std::uint32_t count) {
    constexpr std::uint32_t columns = 50;
    const std::uint32_t rows = (std::max(count, 1u) + columns - 1u) / columns;
    const std::uint32_t column = index % columns;
    const std::uint32_t row = index / columns;
    hbg::Mat4 matrix = hbg::Mat4::identity();
    matrix.values[0] = 0.3f;
    matrix.values[5] = 0.3f;
    matrix.values[10] = 0.3f;
    matrix.values[12] = (static_cast<float>(column) - static_cast<float>(columns - 1u) * 0.5f) * 0.1f;
    matrix.values[13] =
        (static_cast<float>(row) - static_cast<float>(rows - 1u) * 0.5f) * 0.1f;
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

hbg::render::Light makePointLight() {
    hbg::render::Light light;
    light.name = "point";
    light.type = hbg::render::LightType::Point;
    light.color = hbg::Vec3(0.85f, 0.9f, 1.0f);
    light.intensity = 20.0f;
    light.range = 8.0f;
    light.castShadows = true;
    light.shadowConfigured = true;
    light.shadow.resolution = 512;
    light.world = translation(1.0f, 2.0f, 1.0f);
    return light;
}

hbg::asset::ImageAsset makeLightmapImage(std::uint32_t size = 8, float tint = 1.0f) {
    hbg::asset::ImageAsset image;
    image.name = tint == 1.0f ? "smoke_lightmap" : "smoke_lightmap_alt";
    image.width = size;
    image.height = size;
    image.format = hbg::gfx::TextureFormat::RGBA32F;
    image.pixels.resize(static_cast<std::size_t>(image.width) * image.height * 16u);
    auto* texels = reinterpret_cast<float*>(image.pixels.data());
    for (std::uint32_t y = 0; y < image.height; ++y) {
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / image.width;
            const float v = (static_cast<float>(y) + 0.5f) / image.height;
            const std::size_t offset =
                (static_cast<std::size_t>(y) * image.width + x) * 4u;
            texels[offset + 0] = (0.25f + 0.75f * u) * tint;
            texels[offset + 1] = (0.15f + 0.70f * v) * tint;
            texels[offset + 2] = (0.10f + 0.35f * (1.0f - u)) * tint;
            texels[offset + 3] = 1.0f;
        }
    }
    return image;
}

hbg::asset::ImageAsset makeLightmapDirectionImage(std::uint32_t size = 8) {
    hbg::asset::ImageAsset image;
    image.name = "smoke_lightmap_direction";
    image.width = size;
    image.height = size;
    image.format = hbg::gfx::TextureFormat::RGBA32F;
    image.pixels.resize(static_cast<std::size_t>(image.width) * image.height * 16u);
    auto* texels = reinterpret_cast<float*>(image.pixels.data());
    for (std::uint32_t y = 0; y < image.height; ++y) {
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / image.width;
            const float v = (static_cast<float>(y) + 0.5f) / image.height;
            const std::size_t offset =
                (static_cast<std::size_t>(y) * image.width + x) * 4u;
            texels[offset + 0] = 0.5f + 0.35f * (u - 0.5f);
            texels[offset + 1] = 0.5f + 0.25f * (v - 0.5f);
            texels[offset + 2] = 0.5f - 0.20f * (u - 0.5f);
            texels[offset + 3] = 0.60f + 0.20f * v;
        }
    }
    return image;
}

hbg::asset::ImageAsset makeLightmapShadowMaskImage(std::uint32_t size = 8) {
    hbg::asset::ImageAsset image;
    image.name = "smoke_lightmap_shadow_mask";
    image.width = size;
    image.height = size;
    image.format = hbg::gfx::TextureFormat::RGBA32F;
    image.pixels.resize(static_cast<std::size_t>(image.width) * image.height * 16u);
    auto* texels = reinterpret_cast<float*>(image.pixels.data());
    for (std::uint32_t y = 0; y < image.height; ++y) {
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / image.width;
            const float v = (static_cast<float>(y) + 0.5f) / image.height;
            const std::size_t offset =
                (static_cast<std::size_t>(y) * image.width + x) * 4u;
            texels[offset + 0] = 1.0f;
            texels[offset + 1] = 0.75f + 0.25f * u;
            texels[offset + 2] = 0.50f + 0.50f * v;
            texels[offset + 3] = 1.0f;
        }
    }
    return image;
}

hbg::ecs_lighting::ProbeSet makeProbeSet() {
    hbg::ecs_lighting::ProbeSet set;
    const std::array<hbg::Vec3, 8> positions{
        hbg::Vec3(-4.0f, -4.0f, -4.0f), hbg::Vec3(4.0f, -4.0f, -4.0f),
        hbg::Vec3(4.0f, 4.0f, -4.0f), hbg::Vec3(-4.0f, 4.0f, -4.0f),
        hbg::Vec3(-4.0f, -4.0f, 4.0f), hbg::Vec3(4.0f, -4.0f, 4.0f),
        hbg::Vec3(4.0f, 4.0f, 4.0f), hbg::Vec3(-4.0f, 4.0f, 4.0f)};
    const std::array<hbg::Vec3, 8> colors{
        hbg::Vec3(0.20f, 0.35f, 0.90f), hbg::Vec3(0.90f, 0.20f, 0.20f),
        hbg::Vec3(0.95f, 0.55f, 0.20f), hbg::Vec3(0.20f, 0.90f, 0.30f),
        hbg::Vec3(0.40f, 0.20f, 0.90f), hbg::Vec3(0.90f, 0.20f, 0.80f),
        hbg::Vec3(0.95f, 0.95f, 0.70f), hbg::Vec3(0.70f, 0.95f, 0.70f)};
    for (std::size_t index = 0; index < positions.size(); ++index) {
        set.probes.push_back(
            hbg::ecs_lighting::ProbeSample{positions[index],
                                           hbg::ecs_lighting::makeConstantSH(colors[index])});
    }
    set.tetrahedra = {{{0, 1, 2, 6}, {0, 2, 3, 6}, {0, 3, 7, 6},
                       {0, 7, 4, 6}, {0, 4, 5, 6}, {0, 5, 1, 6}}};
    return set;
}

hbg::ecs_lighting::LightProbeVolume makeLightProbeVolume() {
    hbg::ecs_lighting::LightProbeVolume volume;
    volume.name = "smoke";
    volume.min = hbg::Vec3(-4.0f, -4.0f, -4.0f);
    volume.max = hbg::Vec3(4.0f, 4.0f, 4.0f);
    volume.resolution = {2, 2, 2};
    for (std::uint32_t z = 0; z < 2; ++z) {
        for (std::uint32_t y = 0; y < 2; ++y) {
            for (std::uint32_t x = 0; x < 2; ++x) {
                volume.sh.push_back(hbg::ecs_lighting::makeConstantSH(
                    hbg::Vec3(x == 0 ? 0.15f : 0.90f, y == 0 ? 0.20f : 0.80f,
                              z == 0 ? 0.55f : 0.25f)));
            }
        }
    }
    return volume;
}

hbg::ecs_lighting::ApvVolume makeApvVolume(const hbg::Vec3 color, const bool gradient,
                                           const bool l2, const bool skyOcclusion,
                                           const bool probeOcclusion = false) {
    hbg::ecs_lighting::ApvVolume volume;
    volume.name = "smoke";
    volume.header.shBands = l2 ? 2 : 1;
    if (l2) {
        volume.header.flags |= hbg::ecs_lighting::ApvFlagHasL2;
    }
    volume.header.simplificationLevels = 2;
    volume.header.minDistanceBetweenProbes = gradient ? 0.5f : 1000.0f;
    volume.header.min = gradient ? hbg::Vec3(-8.0f, -8.0f, -8.0f)
                                 : hbg::Vec3(-13500.0f, -13500.0f, -13500.0f);
    volume.header.cellCounts[0] = 1;
    volume.header.cellCounts[1] = 1;
    volume.header.cellCounts[2] = 1;
    volume.header.cellCount = 1;
    volume.header.brickCount = 1;
    volume.header.probeCount = hbg::ecs_lighting::kApvProbesPerBrick;

    hbg::ecs_lighting::ApvCellDesc cell;
    cell.coord[0] = 0;
    cell.coord[1] = 0;
    cell.coord[2] = 0;
    cell.brickStart = 0;
    cell.brickCount = 1;
    volume.cells.push_back(cell);

    hbg::ecs_lighting::ApvBrick brick;
    brick.position[0] = 0;
    brick.position[1] = 0;
    brick.position[2] = 0;
    brick.subdivisionLevel = 2;
    volume.bricks.push_back(brick);

    const auto makeProbe = [l2](const hbg::Vec3 probeColor, const float fx, const float fy,
                                const float fz) {
        hbg::ecs::SHCoefficients sh = hbg::ecs_lighting::makeConstantSH(probeColor);
        if (l2) {
            sh.sh[3] = hbg::Vec4(0.08f + 0.04f * fx, 0.03f * fy, 0.02f, 0.01f);
            sh.sh[4] = hbg::Vec4(0.02f, 0.05f + 0.03f * fz, 0.04f, -0.01f);
            sh.sh[5] = hbg::Vec4(-0.01f, 0.03f, 0.06f, 0.02f);
            sh.sh[6] = hbg::Vec4(0.03f, -0.02f, 0.04f, 1.0f);
        }
        return sh;
    };
    if (gradient) {
        for (std::uint32_t z = 0; z < 4; ++z) {
            for (std::uint32_t y = 0; y < 4; ++y) {
                for (std::uint32_t x = 0; x < 4; ++x) {
                    const float fx = static_cast<float>(x) / 3.0f;
                    const float fy = static_cast<float>(y) / 3.0f;
                    const float fz = static_cast<float>(z) / 3.0f;
                    volume.probes.push_back(makeProbe(
                        hbg::Vec3(0.10f + 1.50f * fx + 0.20f * fy,
                                  0.10f + 1.50f * fy + 0.20f * fz,
                                  0.10f + 1.50f * fz + 0.20f * fx),
                        fx, fy, fz));
                }
            }
        }
    } else {
        for (std::uint32_t index = 0; index < hbg::ecs_lighting::kApvProbesPerBrick; ++index) {
            volume.probes.push_back(makeProbe(color, 0.0f, 0.0f, 0.0f));
        }
    }
    volume.validity.assign(hbg::ecs_lighting::kApvProbesPerBrick, 255);
    if (probeOcclusion) {
        volume.header.flags |= hbg::ecs_lighting::ApvFlagHasProbeOcclusion;
        volume.probeOcclusion.resize(hbg::ecs_lighting::kApvProbesPerBrick);
        for (std::uint32_t z = 0; z < 4; ++z) {
            for (std::uint32_t y = 0; y < 4; ++y) {
                for (std::uint32_t x = 0; x < 4; ++x) {
                    const float fz = static_cast<float>(z) / 3.0f;
                    const std::uint32_t index = x + 4u * (y + 4u * z);
                    volume.probeOcclusion[index] =
                        hbg::Vec4(1.0f, 1.0f, gradient ? 0.10f + 0.80f * fz : 0.20f,
                                  1.0f);
                }
            }
        }
    }
    if (skyOcclusion) {
        volume.header.flags |= hbg::ecs_lighting::ApvFlagHasSkyOcclusion;
        volume.skyOcclusion.resize(hbg::ecs_lighting::kApvProbesPerBrick);
        for (std::uint32_t z = 0; z < 4; ++z) {
            for (std::uint32_t y = 0; y < 4; ++y) {
                for (std::uint32_t x = 0; x < 4; ++x) {
                    const float fx = static_cast<float>(x) / 3.0f - 0.5f;
                    const float fy = static_cast<float>(y) / 3.0f - 0.5f;
                    const float fz = static_cast<float>(z) / 3.0f - 0.5f;
                    const std::uint32_t index = x + 4u * (y + 4u * z);
                    volume.skyOcclusion[index] =
                        hbg::Vec4(0.6f, 0.35f * fx, 0.25f * fy, 0.2f * fz);
                }
            }
        }
    }
    return volume;
}

void appendApvStreamingCell(hbg::ecs_lighting::ApvVolume& volume,
                            const std::uint32_t cellX, const hbg::Vec3 color) {
    hbg::ecs_lighting::ApvCellDesc cell;
    cell.coord[0] = static_cast<std::int32_t>(cellX);
    cell.coord[1] = 0;
    cell.coord[2] = 0;
    cell.brickStart = static_cast<std::uint32_t>(volume.bricks.size());
    cell.brickCount = 1;
    volume.cells.push_back(cell);

    hbg::ecs_lighting::ApvBrick brick;
    brick.position[0] = 0;
    brick.position[1] = 0;
    brick.position[2] = 0;
    brick.subdivisionLevel = volume.header.simplificationLevels;
    volume.bricks.push_back(brick);

    for (std::uint32_t index = 0; index < hbg::ecs_lighting::kApvProbesPerBrick; ++index) {
        hbg::ecs::SHCoefficients sh = hbg::ecs_lighting::makeConstantSH(color);
        if (volume.header.shBands > 1) {
            sh.sh[3] = hbg::Vec4(0.08f, 0.0f, 0.02f, 0.01f);
            sh.sh[4] = hbg::Vec4(0.02f, 0.05f, 0.04f, -0.01f);
            sh.sh[5] = hbg::Vec4(-0.01f, 0.03f, 0.06f, 0.02f);
            sh.sh[6] = hbg::Vec4(0.03f, -0.02f, 0.04f, 1.0f);
        }
        volume.probes.push_back(sh);
        volume.validity.push_back(255);
    }
    volume.header.cellCounts[0] = std::max(volume.header.cellCounts[0], cellX + 1u);
    volume.header.cellCount = static_cast<std::uint32_t>(volume.cells.size());
    volume.header.brickCount = static_cast<std::uint32_t>(volume.bricks.size());
    volume.header.probeCount = static_cast<std::uint32_t>(volume.probes.size());
}

hbg::ecs_lighting::ApvVolume makeApvBrickBlendVolume() {
    hbg::ecs_lighting::ApvVolume volume;
    volume.name = "smoke";
    volume.header.shBands = 1;
    volume.header.simplificationLevels = 2;
    volume.header.minDistanceBetweenProbes = 0.5f;
    volume.header.min = hbg::Vec3(-8.0f, -8.0f, -8.0f);
    volume.header.cellCounts[0] = 1;
    volume.header.cellCounts[1] = 1;
    volume.header.cellCounts[2] = 1;
    volume.header.cellCount = 1;

    hbg::ecs_lighting::ApvCellDesc cell;
    cell.coord[0] = 0;
    cell.coord[1] = 0;
    cell.coord[2] = 0;
    cell.brickStart = 0;

    const hbg::Vec3 coarseColor(0.90f, 0.15f, 0.10f);
    const hbg::Vec3 fineColor(0.10f, 0.30f, 0.95f);
    const auto appendBrick = [&](const std::int32_t x, const std::int32_t y,
                                 const std::int32_t z, const std::uint32_t level,
                                 const hbg::Vec3 color) {
        hbg::ecs_lighting::ApvBrick brick;
        brick.position[0] = x;
        brick.position[1] = y;
        brick.position[2] = z;
        brick.subdivisionLevel = level;
        volume.bricks.push_back(brick);
        for (std::uint32_t index = 0;
             index < hbg::ecs_lighting::kApvProbesPerBrick; ++index) {
            volume.probes.push_back(hbg::ecs_lighting::makeConstantSH(color));
            volume.validity.push_back(255);
        }
    };

    for (std::int32_t z = 0; z < 3; ++z) {
        for (std::int32_t y = 0; y < 3; ++y) {
            for (std::int32_t x = 0; x < 3; ++x) {
                if (x == 1 && y == 1 && z == 1) {
                    for (std::int32_t fineZ = 0; fineZ < 3; ++fineZ) {
                        for (std::int32_t fineY = 0; fineY < 3; ++fineY) {
                            for (std::int32_t fineX = 0; fineX < 3; ++fineX) {
                                appendBrick(3 + fineX, 3 + fineY, 3 + fineZ, 0,
                                            fineColor);
                            }
                        }
                    }
                } else {
                    appendBrick(x * 3, y * 3, z * 3, 1, coarseColor);
                }
            }
        }
    }
    cell.brickCount = static_cast<std::uint32_t>(volume.bricks.size());
    volume.cells.push_back(cell);
    volume.header.brickCount = cell.brickCount;
    volume.header.probeCount = static_cast<std::uint32_t>(volume.probes.size());
    return volume;
}
hbg::ecs_lighting::ApvVolume makeApvMultiCellVolume() {
    hbg::ecs_lighting::ApvVolume volume;
    volume.name = "smoke";
    volume.header.shBands = 1;
    volume.header.simplificationLevels = 2;
    volume.header.minDistanceBetweenProbes = 0.5f;
    volume.header.min = hbg::Vec3(-16.5f, -8.0f, -8.0f);
    volume.header.cellCounts[0] = 2;
    volume.header.cellCounts[1] = 1;
    volume.header.cellCounts[2] = 1;
    volume.header.cellCount = 2;
    volume.header.brickCount = 2;
    volume.header.probeCount = 2 * hbg::ecs_lighting::kApvProbesPerBrick;

    const hbg::Vec3 colors[2] = {hbg::Vec3(0.90f, 0.10f, 0.10f),
                                 hbg::Vec3(0.10f, 0.20f, 0.90f)};
    for (std::uint32_t cellIndex = 0; cellIndex < 2; ++cellIndex) {
        hbg::ecs_lighting::ApvCellDesc cell;
        cell.coord[0] = static_cast<std::int32_t>(cellIndex);
        cell.coord[1] = 0;
        cell.coord[2] = 0;
        cell.brickStart = cellIndex;
        cell.brickCount = 1;
        volume.cells.push_back(cell);

        hbg::ecs_lighting::ApvBrick brick;
        brick.position[0] = 0;
        brick.position[1] = 0;
        brick.position[2] = 0;
        brick.subdivisionLevel = volume.header.simplificationLevels;
        volume.bricks.push_back(brick);
        for (std::uint32_t index = 0;
             index < hbg::ecs_lighting::kApvProbesPerBrick; ++index) {
            volume.probes.push_back(hbg::ecs_lighting::makeConstantSH(colors[cellIndex]));
            volume.validity.push_back(255);
        }
    }
    return volume;
}
hbg::ecs_lighting::ApvVolume makeApvStressVolume(const std::uint32_t requestedCells) {
    hbg::ecs_lighting::ApvVolume volume;
    const std::uint32_t cellCount = std::max(requestedCells, 1u);
    volume.name = "smoke";
    volume.header.shBands = 1;
    volume.header.simplificationLevels = 2;
    volume.header.minDistanceBetweenProbes = 100.0f;
    const float cellSize =
        volume.header.minDistanceBetweenProbes * 3.0f *
        static_cast<float>(std::pow(3.0f, static_cast<float>(volume.header.simplificationLevels)));
    const float minX =
        -0.5f * static_cast<float>(cellCount + (cellCount > 1u ? 1u : 0u)) *
        cellSize;
    volume.header.min = hbg::Vec3(minX, -0.5f * cellSize, -0.5f * cellSize);
    volume.header.cellCounts[0] = cellCount;
    volume.header.cellCounts[1] = 1;
    volume.header.cellCounts[2] = 1;
    volume.header.cellCount = cellCount;
    volume.header.brickCount = cellCount;
    volume.header.probeCount = cellCount * hbg::ecs_lighting::kApvProbesPerBrick;
    volume.cells.reserve(cellCount);
    volume.bricks.reserve(cellCount);
    volume.probes.reserve(volume.header.probeCount);
    volume.validity.reserve(volume.header.probeCount);
    for (std::uint32_t cellIndex = 0; cellIndex < cellCount; ++cellIndex) {
        hbg::ecs_lighting::ApvCellDesc cell;
        cell.coord[0] = static_cast<std::int32_t>(cellIndex);
        cell.coord[1] = 0;
        cell.coord[2] = 0;
        cell.brickStart = cellIndex;
        cell.brickCount = 1;
        volume.cells.push_back(cell);

        hbg::ecs_lighting::ApvBrick brick;
        brick.position[0] = 0;
        brick.position[1] = 0;
        brick.position[2] = 0;
        brick.subdivisionLevel = volume.header.simplificationLevels;
        volume.bricks.push_back(brick);

        const float fraction = cellCount > 1
                                   ? static_cast<float>(cellIndex) /
                                         static_cast<float>(cellCount - 1u)
                                   : 0.0f;
        const hbg::Vec3 color(0.10f + 0.70f * fraction, 0.20f, 0.80f - 0.50f * fraction);
        for (std::uint32_t probeIndex = 0;
             probeIndex < hbg::ecs_lighting::kApvProbesPerBrick; ++probeIndex) {
            volume.probes.push_back(hbg::ecs_lighting::makeConstantSH(color));
            volume.validity.push_back(255);
        }
    }
    return volume;
}

hbg::ecs_asset::TextureHandle addSolidImage(hbg::ecs_asset::AssetRegistry& assets, std::string name,
                                             const std::array<std::uint8_t, 4>& rgba) {
    hbg::asset::ImageAsset image;
    image.name = std::move(name);
    image.width = 1;
    image.height = 1;
    image.pixels.assign(rgba.begin(), rgba.end());
    return assets.addImage(image.name, std::move(image));
}

std::filesystem::path prepareApvSkyEnvironment() {
    constexpr std::uint32_t width = 64;
    constexpr std::uint32_t height = 32;
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_smoke_apv_sky";
    std::error_code createError;
    std::filesystem::create_directories(directory, createError);

    std::array<std::uint8_t, 18> header{};
    header[2] = 2; // uncompressed true-color
    header[12] = static_cast<std::uint8_t>(width & 0xffu);
    header[13] = static_cast<std::uint8_t>((width >> 8u) & 0xffu);
    header[14] = static_cast<std::uint8_t>(height & 0xffu);
    header[15] = static_cast<std::uint8_t>((height >> 8u) & 0xffu);
    header[16] = 32;
    header[17] = 0x28; // top-left origin, 8 alpha bits

    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4u, 0u);
    constexpr float kPi = 3.14159265358979323846f;
    const hbg::Vec3 lobeDirection = normalize(hbg::Vec3(1.0f, 0.25f, 0.1f));
    for (std::uint32_t y = 0; y < height; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) / height;
        const float phi = (0.5f - v) * kPi;
        for (std::uint32_t x = 0; x < width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / width;
            const float theta = (u - 0.5f) * (2.0f * kPi);
            const hbg::Vec3 direction(std::cos(phi) * std::cos(theta),
                                      std::sin(phi),
                                      std::cos(phi) * std::sin(theta));
            const float lobe = std::pow(std::max(dot(direction, lobeDirection), 0.0f), 8.0f);
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4u;
            pixels[offset + 0] = static_cast<std::uint8_t>(std::clamp(24.0f + 231.0f * lobe, 0.0f, 255.0f));
            pixels[offset + 1] = static_cast<std::uint8_t>(std::clamp(12.0f + 190.0f * lobe, 0.0f, 255.0f));
            pixels[offset + 2] = static_cast<std::uint8_t>(std::clamp(8.0f + 160.0f * lobe, 0.0f, 255.0f));
            pixels[offset + 3] = 255;
        }
    }

    const std::filesystem::path path = directory / "apv_sky.tga";
    std::ofstream image(path, std::ios::binary | std::ios::trunc);
    image.write(reinterpret_cast<const char*>(header.data()),
                static_cast<std::streamsize>(header.size()));
    image.write(reinterpret_cast<const char*>(pixels.data()),
                static_cast<std::streamsize>(pixels.size()));
    return path;
}

std::filesystem::path prepareSmokeAssetPack() {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_smoke_asset_pack";
    std::error_code error;
    std::filesystem::create_directories(directory, error);

    {
        std::array<std::uint8_t, 18> header{};
        header[2] = 2;  // uncompressed true-color
        header[12] = 1; // width
        header[14] = 1; // height
        header[16] = 32;
        header[17] = 0x28; // top-left origin, 8 alpha bits
        const std::array<std::uint8_t, 4> pixel = {255, 255, 255, 255};
        std::ofstream image(directory / "white.tga", std::ios::binary | std::ios::trunc);
        image.write(reinterpret_cast<const char*>(header.data()),
                    static_cast<std::streamsize>(header.size()));
        image.write(reinterpret_cast<const char*>(pixel.data()),
                    static_cast<std::streamsize>(pixel.size()));
    }

    {
        std::ofstream file(directory / "triangle.gltf", std::ios::binary | std::ios::trunc);
        file << R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0 ] } ],
  "nodes": [ { "mesh": 0 } ],
  "meshes": [ {
    "name": "Triangle",
    "primitives": [ { "attributes": { "POSITION": 0 }, "material": 0 } ]
  } ],
  "materials": [ {
    "name": "Default",
    "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } }
  } ],
  "textures": [ { "source": 0 } ],
  "images": [ { "uri": "white.tga" } ],
  "accessors": [ {
    "bufferView": 0,
    "componentType": 5126,
    "count": 3,
    "type": "VEC3",
    "min": [ 0.0, 0.0, 0.0 ],
    "max": [ 1.0, 1.0, 0.0 ]
  } ],
  "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 36 } ],
  "buffers": [ {
    "byteLength": 36,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"
  } ]
})";
    }
    return directory / "triangle.gltf";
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
        const hbg::ecs_asset::TextureHandle handle{index};
        if (assets.isImageRegistered(handle)) {
            scene.images.push_back(assets.image(handle));
        }
    }
    for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(assets.materialCount()); ++index) {
        const hbg::ecs_asset::MaterialHandle handle{index};
        if (assets.isMaterialRegistered(handle)) {
            scene.materials.push_back(assets.material(handle));
        }
    }
    for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(assets.meshCount()); ++index) {
        const hbg::ecs_asset::MeshHandle handle{index};
        if (assets.isMeshRegistered(handle)) {
            scene.meshes.push_back(assets.mesh(handle));
        }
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

hbg::gfx::VertexLayout makeInstanceLayout(const bool materialProperties = false) {
    hbg::gfx::VertexLayout layout;
    layout.add(bgfx::Attrib::TexCoord0, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord1, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord2, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord3, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord4, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord5, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord6, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord7, 4, bgfx::AttribType::Float);
    if (materialProperties) {
        layout.add(bgfx::Attrib::TexCoord8, 4, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord9, 4, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord10, 4, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord11, 4, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord12, 4, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord13, 4, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord14, 4, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord15, 4, bgfx::AttribType::Float);
    }
    layout.end();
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

std::string describeEntity(hbg::ecs::World& world,
                           const hbg::ecs_render::RenderWorld& renderWorld,
                           const std::uint32_t slot) {
    if (slot >= renderWorld.slotCount() || !renderWorld.validSlot(slot)) {
        return "No entity selected";
    }
    const entt::entity entity = renderWorld.entity(slot);
    entt::registry& registry = world.registry();
    if (!registry.valid(entity)) {
        return "No entity selected";
    }

    std::ostringstream text;
    text << std::fixed << std::setprecision(3);
    text << "slot " << slot << "  entity " << static_cast<std::uint32_t>(entity) << '\n';
    text << "batch " << static_cast<std::uint32_t>(renderWorld.batchId(slot))
         << "  slot-in-batch " << renderWorld.slotInBatch(slot) << '\n';
    if (const auto* transform = registry.try_get<hbg::ecs::LocalToWorld>(entity)) {
        const float* matrix = transform->value.data();
        text << "position (" << matrix[12] << ", " << matrix[13] << ", " << matrix[14] << ")\n";
    }
    if (const auto* bounds = registry.try_get<hbg::ecs::WorldRenderBounds>(entity)) {
        text << "world bounds min (" << bounds->value.min.x << ", " << bounds->value.min.y << ", "
             << bounds->value.min.z << ") max (" << bounds->value.max.x << ", "
             << bounds->value.max.y << ", " << bounds->value.max.z << ")\n";
    }
    if (const auto* info = registry.try_get<hbg::ecs::MaterialMeshInfo>(entity)) {
        text << "mesh " << info->meshArrayIndex() << "  material " << info->materialArrayIndex()
             << "  submesh " << static_cast<int>(info->submesh) << '\n';
    }
    if (const auto* filter = registry.try_get<hbg::ecs::RenderFilterSettings>(entity)) {
        text << "layer " << filter->layer << "  shadow "
             << static_cast<int>(filter->shadowCastingMode) << "  motion "
             << static_cast<int>(filter->motionMode) << "  receiveShadows "
             << (filter->receiveShadows ? "true" : "false") << '\n';
    }
    if (const auto* lod = registry.try_get<hbg::ecs::LODRange>(entity)) {
        text << "LOD [" << lod->minDist << ", " << lod->maxDist << "]\n";
    }
    if (const auto* skin = registry.try_get<hbg::ecs::SkinAssetHandle>(entity)) {
        text << "skin " << skin->value << '\n';
    }
    text << "tags:";
        if (registry.all_of<hbg::ecs::StaticTag>(entity)) {
            text << " static";
        }
        if (registry.all_of<hbg::ecs::FrozenRenderSceneTag>(entity)) {
            text << " frozen";
        }
        if (registry.all_of<hbg::ecs::PerInstanceCullingTag>(entity)) {
        text << " per-instance-culling";
    }
    if (registry.all_of<hbg::ecs::DepthSortedTag>(entity)) {
        text << " depth-sorted";
    }
    if (registry.all_of<hbg::ecs::DisableRendering>(entity)) {
        text << " disabled";
    }
    text << '\n';
    return text.str();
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
    bool contactShadows = false;
    bool punctualShadow = false;
    bool gpuShadow = false;
    bool deferred = false;
    bool motion = false;
    bool transparent = false;
    bool unlit = false;
    bool materialProperties = false;
    bool textureProperties = false;
    bool lightmap = false;
    bool lightmapDirection = false;
    bool lightmapShadowMask = false;
    bool lightmapMulti = false;
    bool lightmapAtlas = false;
    bool lightmapAtlasSpecified = false;
    bool lightmapAtlasAsync = false;
    bool lightmapAtlasTest = false;
    bool lightmapAtlasUpdateApplied = false;
    bool lightmapAtlasAllocTest = false;
    bool lightmapAtlasAllocRemoved = false;
    bool lightmapAtlasAllocReadded = false;
    bool lightmapAtlasReorderTest = false;
    bool lightmapAtlasReorderApplied = false;
    bool lightmapAtlasCompactTest = false;
    bool lightmapAtlasCompactRemoved = false;
    bool lightmapAtlasCompactAdded = false;
    bool lightmapAtlasGrowTest = false;
    bool lightmapAtlasGrowApplied = false;
    bool lightmapAtlasReserveTest = false;
    bool lightmapAtlasReserveGrown = false;
    bool lightmapAtlasReserveAdded = false;
    bool lightmapAtlasCacheTest = false;
    bool lightmapAtlasCacheCleared = false;
    bool lightmapAtlasCacheRestored = false;
    bool lightmapAtlasCacheEvictTest = false;
    std::uint32_t lightmapAtlasCacheEvictPhase = 0;
    std::vector<hbg::asset::LightmapSet> lightmapAtlasCacheSets;
    std::uint32_t lightmapSetCount = 2;
    bool lightmapCacheTest = false;
    bool lightmapCacheAppended = false;
    bool lightmapCacheRemoved = false;
    bool lightmapSparse = false;
    bool lightmapUpdateTest = false;
    bool lightmapUpdateApplied = false;
    bool lightmapPackFallbackTest = false;
    bool lightmapPackFallbackApplied = false;
    bool lightmapAliasTest = false;
    bool lightmapAliasBudgetTest = false;
    bool lightmapAliasUpdateTest = false;
    bool lightmapAliasUpdateAllTest = false;
    bool lightmapAliasUpdateApplied = false;
    bool lightmapAliasTrimmed = false;
    bool lightmapResidencyTest = false;
    bool lightmapResidencyRestoreTest = false;
    bool lightmapResidencyFitTest = false;
    bool lightmapResidencySwitchTest = false;
    bool lightmapResidencyRetentionExpiryTest = false;
    bool lightmapResidencyReorderTest = false;
    bool lightmapReorderApplied = false;
    bool lightmapTextureCacheTest = false;
    bool lightmapTextureCacheEvictionTest = false;
    bool lightmapTextureCacheShrinkTest = false;
    bool lightmapTextureCacheShrunk = false;
    bool lightmapTextureCacheBudgetSpecified = false;
    std::uint32_t lightmapTextureCacheBudget = 0;
    std::uint32_t lightmapResidencyBudget = 0;
    std::uint32_t lightmapResidentUploadBudget = 2;
    std::uint64_t lightmapResidentUploadByteBudget = 64ull << 20;
    std::uint64_t lightmapResidentByteBudget = 0;
    std::uint32_t lightmapResidentRetentionFrames = 0;
    bool lightmapNoUv1 = false;
    float lodFade = -1.0f;
    bool distanceShadowMask = false;
    bool probeOcclusion = false;
    bool apvPerPixel = false;
    bool apvProbeOcclusion = false;
    bool apvForward = false;
    bool apvGradient = false;
    bool apvL2 = false;
    bool apvStreaming = false;
    bool apvSky = false;
    bool apvSkyDirection = false;
    bool apvBrickBlendFixture = false;
    bool apvMultiCellFixture = false;
    bool apvNoBrickBlend = false;
    int apvDebugView = -1;
    float apvNormalBias = 0.05f;
    float apvViewBias = 0.1f;
    bool apvBiasScale = false;
    std::uint32_t apvMaxBricks = 8192;
    std::uint64_t apvMaxPoolBytes = 256ull << 20;
    std::uint32_t apvStressCells = 0;
    bool apvStressCycle = false;
    hbg::ecs_lighting::ProbeUsage probeUsage = hbg::ecs_lighting::ProbeUsage::Off;
    std::string materialOverridesPath;
    std::string materialOverridesOutPath;
    bool materialEditor = false;
    bool materialOverridesRuntime = false;
    bool materialOverridesClear = false;
    bool alphaClip = false;
    float alphaClipAlpha = 1.0f;
    bool alphaClipAlphaSpecified = false;
    float alphaRemapMin = 0.0f;
    float alphaRemapMax = 1.0f;
    bool alphaRemapSpecified = false;
    bool alphaClipTransparentTexture = false;
    bool normalMap = false;
    bool maskMap = false;
    bool doubleSided = false;
    bool plane = false;
    hbg::asset::CullMode cullMode = hbg::asset::CullMode::Back;
    bool cullModeSpecified = false;
    bool negativeScale = false;
    bool toggleFilter = false;
    bool toggleShadows = false;
    bool ecsBench = false;
    bool cullBench = false;
    bool commandPath = true;
    bool hiZ = false;
    bool hiZScene = false;
    bool hiZView = false;
    bool multiView = false;
    bool multiViewBench = false;
    bool freezeStatic = false;
    float pickX = 0.5f;
    float pickY = 0.5f;
    float pickBoxX0 = 0.0f;
    float pickBoxY0 = 0.0f;
    float pickBoxX1 = 1.0f;
    float pickBoxY1 = 1.0f;
    bool pickArgPending = false;
    bool pickBoxArgPending = false;
    bool pickInstancing = false;
    std::uint32_t selectSlot = UINT32_MAX;
    std::uint32_t pickIncludeSlot = UINT32_MAX;
    std::uint32_t pickExcludeSlot = UINT32_MAX;
    std::uint32_t pickIncludeEntity = UINT32_MAX;
    std::uint32_t pickExcludeEntity = UINT32_MAX;
    bool pickIncludeEntityEmpty = false;
    bool ecsStats = false;
    std::uint32_t statsInterval = 1;
    bool statsUi = false;
    bool forceInstanceDataUpload = false;
    bool skin = false;
    bool skinCompute = false;
    bool skinVertexOverride = false;
    bool skinCpu = false;
    bool skinOneBone = false;
    bool skinFourBone = false;
    bool skinSparse = false;
    bool skinSparse12 = false;
    bool skinManyBones = false;
    bool skinMorph = false;
    std::uint32_t morphTargets = 1;
    bool skinBounds = false;
    bool skinGpuBounds = false;
    bool skinBoundsTest = false;
    bool morphOnly = false;
    float morphWeight = 1.0f;
    std::uint32_t skinInstances = 0;
    std::uint32_t streamTest = 0;
    bool streamPack = false;
    bool streamLightmap = false;
    bool streamLightmapLayout = false;
    std::uint32_t cullThreads = 0;
    bool staticExplicit = false;
    bgfx::RendererType::Enum backend = bgfx::RendererType::Direct3D11;

    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument.rfind("--apv-normal-bias=", 0) == 0) {
            char* end = nullptr;
            const float value = std::strtof(argument.c_str() + 18, &end);
            if (end == argument.c_str() + 18 || *end != '\0' || !std::isfinite(value) ||
                value < 0.0f || value > 2.0f) {
                std::fprintf(stderr, "--apv-normal-bias requires a value in [0, 2]\n");
                return 2;
            }
            apvNormalBias = value;
            continue;
        }
        if (argument.rfind("--apv-view-bias=", 0) == 0) {
            char* end = nullptr;
            const float value = std::strtof(argument.c_str() + 16, &end);
            if (end == argument.c_str() + 16 || *end != '\0' || !std::isfinite(value) ||
                value < 0.0f || value > 2.0f) {
                std::fprintf(stderr, "--apv-view-bias requires a value in [0, 2]\n");
                return 2;
            }
            apvViewBias = value;
            continue;
        }
        if (argument == "--apv-bias-scale") {
            apvBiasScale = true;
            continue;
        }
        if (argument == "--apv-sky") {
            apvSky = true;
            continue;
        }
        if (argument == "--apv-brick-blend") {
            apvBrickBlendFixture = true;
            continue;
        }
        if (argument == "--apv-multi-cell") {
            apvMultiCellFixture = true;
            continue;
        }
        if (argument == "--apv-no-brick-blend") {
            apvNoBrickBlend = true;
            continue;
        }
        if (argument.rfind("--apv-debug=", 0) == 0) {
            const std::string value = argument.substr(12);
            if (value == "level") {
                apvDebugView = 0;
            } else if (value == "validity") {
                apvDebugView = 1;
            } else if (value == "sky") {
                apvDebugView = 2;
            } else {
                std::fprintf(stderr, "--apv-debug requires level|validity|sky\n");
                return 2;
            }
            continue;
        }
        if (argument == "--apv-sky-direction") {
            apvSkyDirection = true;
            continue;
        }
        if (argument.rfind("--apv-max-bricks=", 0) == 0) {
            const unsigned long parsed =
                std::strtoul(argument.c_str() + 17, nullptr, 10);
            if (parsed == 0) {
                std::fprintf(stderr, "--apv-max-bricks requires a positive value\n");
                return 2;
            }
            apvMaxBricks = static_cast<std::uint32_t>(parsed);
            continue;
        }
        if (argument.rfind("--apv-max-pool-bytes=", 0) == 0) {
            const unsigned long long parsed =
                std::strtoull(argument.c_str() + 21, nullptr, 10);
            if (parsed == 0) {
                std::fprintf(stderr, "--apv-max-pool-bytes requires a positive value\n");
                return 2;
            }
            apvMaxPoolBytes = static_cast<std::uint64_t>(parsed);
            continue;
        }
        if (argument.rfind("--apv-stress=", 0) == 0) {
            const unsigned long parsed =
                std::strtoul(argument.c_str() + 13, nullptr, 10);
            if (parsed == 0) {
                std::fprintf(stderr, "--apv-stress requires a positive cell count\n");
                return 2;
            }
            apvStressCells = static_cast<std::uint32_t>(parsed);
            continue;
        }
        if (argument == "--apv-stress-cycle") {
            apvStressCycle = true;
            continue;
        }
        if (argument == "--lightmap-atlas") {
            lightmapAtlas = true;
            lightmapAtlasSpecified = true;
            continue;
        }
        if (argument == "--no-lightmap-atlas") {
            lightmapAtlas = false;
            lightmapAtlasSpecified = true;
            continue;
        }
        if (argument == "--lightmap-atlas-async") {
            lightmapAtlasAsync = true;
            continue;
        }
        if (argument == "--lightmap-atlas-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapAtlas = true;
            lightmapAtlasTest = true;
            lightmapSetCount = 3;
            continue;
        }
        if (argument == "--lightmap-atlas-alloc-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapAtlas = true;
            lightmapAtlasTest = true;
            lightmapAtlasAllocTest = true;
            lightmapSetCount = 3;
            continue;
        }
        if (argument == "--lightmap-atlas-reorder-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapAtlas = true;
            lightmapAtlasTest = true;
            lightmapAtlasReorderTest = true;
            lightmapSetCount = 3;
            continue;
        }
        if (argument == "--lightmap-atlas-compact-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapAtlas = true;
            lightmapAtlasTest = true;
            lightmapAtlasCompactTest = true;
            lightmapSetCount = 3;
            continue;
        }
        if (argument == "--lightmap-atlas-grow-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapAtlas = true;
            lightmapAtlasTest = true;
            lightmapAtlasGrowTest = true;
            lightmapSetCount = 3;
            continue;
        }
        if (argument == "--lightmap-atlas-reserve-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapAtlas = true;
            lightmapAtlasTest = true;
            lightmapAtlasReserveTest = true;
            lightmapSetCount = 3;
            continue;
        }
        if (argument == "--lightmap-atlas-cache-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapAtlas = true;
            lightmapAtlasTest = true;
            lightmapAtlasCacheTest = true;
            lightmapSetCount = 3;
            continue;
        }
        if (argument == "--lightmap-atlas-cache-evict-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapAtlas = true;
            lightmapAtlasTest = true;
            lightmapAtlasCacheEvictTest = true;
            lightmapSetCount = 3;
            continue;
        }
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
        } else if (argument == "--contact-shadows") {
            shadows = true;
            contactShadows = true;
        } else if (argument == "--punctual-shadow") {
            shadows = true;
            punctualShadow = true;
        } else if (argument == "--gpu-shadow") {
            shadows = true;
            gpuShadow = true;
        } else if (argument == "--deferred") {
            deferred = true;
        } else if (argument == "--motion") {
            motion = true;
        } else if (argument == "--transparent") {
            transparent = true;
        } else if (argument == "--unlit") {
            unlit = true;
        } else if (argument == "--material-properties") {
            materialProperties = true;
        } else if (argument == "--lightmap") {
            lightmap = true;
        } else if (argument == "--lightmap-direction") {
            lightmap = true;
            lightmapDirection = true;
        } else if (argument == "--lightmap-shadow-mask") {
            lightmap = true;
            lightmapShadowMask = true;
        } else if (argument == "--lightmap-multi") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSetCount = 2;
        } else if (argument.rfind("--lightmap-sets=", 0) == 0) {
            char* end = nullptr;
            const unsigned long value = std::strtoul(argument.c_str() + 16, &end, 10);
            if (end == argument.c_str() + 16 || *end != '\0' || value < 2 || value > 64) {
                std::fprintf(stderr, "--lightmap-sets requires an integer in [2, 64]\n");
                return 2;
            }
            lightmap = true;
            lightmapMulti = true;
            lightmapSetCount = static_cast<std::uint32_t>(value);
        } else if (argument == "--lightmap-cache-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapCacheTest = true;
            lightmapSetCount = 3;
        } else if (argument == "--lightmap-sparse") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
        } else if (argument == "--lightmap-update-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapUpdateTest = true;
            lightmapSetCount = 3;
        } else if (argument == "--lightmap-pack-fallback-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapPackFallbackTest = true;
            lightmapSetCount = 3;
        } else if (argument == "--lightmap-alias-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
            lightmapAliasTest = true;
            lightmapSetCount = 3;
        } else if (argument == "--lightmap-alias-budget-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
            lightmapAliasBudgetTest = true;
            lightmapSetCount = 3;
            lightmapResidentByteBudget = 3000;
        } else if (argument == "--lightmap-alias-update-test" ||
                   argument == "--lightmap-alias-update-all-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
            lightmapAliasUpdateTest = argument == "--lightmap-alias-update-test";
            lightmapAliasUpdateAllTest = argument == "--lightmap-alias-update-all-test";
            lightmapSetCount = 3;
        } else if (argument.rfind("--lightmap-restore-budget=", 0) == 0) {
            char* end = nullptr;
            const unsigned long value =
                std::strtoul(argument.c_str() + 26, &end, 10);
            if (end == argument.c_str() + 26 || *end != '\0' || value > 64) {
                std::fprintf(stderr,
                             "--lightmap-restore-budget requires an integer in [0, 64]\n");
                return 2;
            }
            lightmapResidentUploadBudget = static_cast<std::uint32_t>(value);
        } else if (argument.rfind("--lightmap-restore-bytes=", 0) == 0) {
            char* end = nullptr;
            const unsigned long long value =
                std::strtoull(argument.c_str() + 25, &end, 10);
            if (end == argument.c_str() + 25 || *end != '\0') {
                std::fprintf(stderr,
                             "--lightmap-restore-bytes requires a byte count\n");
                return 2;
            }
            lightmapResidentUploadByteBudget = static_cast<std::uint64_t>(value);
        } else if (argument.rfind("--lightmap-resident-bytes=", 0) == 0) {
            char* end = nullptr;
            const unsigned long long value =
                std::strtoull(argument.c_str() + 26, &end, 10);
            if (end == argument.c_str() + 26 || *end != '\0') {
                std::fprintf(stderr,
                             "--lightmap-resident-bytes requires a byte count\n");
                return 2;
            }
            lightmapResidentByteBudget = static_cast<std::uint64_t>(value);
        } else if (argument.rfind("--lightmap-resident-retention=", 0) == 0) {
            char* end = nullptr;
            const unsigned long value =
                std::strtoul(argument.c_str() + 30, &end, 10);
            if (end == argument.c_str() + 30 || *end != '\0' || value > 64) {
                std::fprintf(stderr,
                             "--lightmap-resident-retention requires an integer in [0, 64]\n");
                return 2;
            }
            lightmapResidentRetentionFrames = static_cast<std::uint32_t>(value);
        } else if (argument == "--lightmap-residency-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
            lightmapResidencyTest = true;
            lightmapResidencyBudget = 1;
            deferred = true;
            lightmapSetCount = 9;
        } else if (argument == "--lightmap-residency-lru-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
            lightmapResidencyTest = true;
            lightmapResidencyBudget = 3;
            deferred = true;
            lightmapSetCount = 9;
        } else if (argument == "--lightmap-residency-restore-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
            lightmapResidencyRestoreTest = true;
            lightmapResidencyBudget = 4;
            deferred = true;
            lightmapSetCount = 9;
        } else if (argument == "--lightmap-residency-restore-fit-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
            lightmapResidencyRestoreTest = true;
            lightmapResidencyFitTest = true;
            lightmapResidencyBudget = 4;
            deferred = true;
            lightmapSetCount = 4;
        } else if (argument == "--lightmap-residency-switch-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
            lightmapResidencySwitchTest = true;
            lightmapResidencyBudget = 1;
            lightmapResidentRetentionFrames = 2;
            deferred = true;
            lightmapSetCount = 9;
        } else if (argument == "--lightmap-residency-retention-expiry-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
            lightmapResidencyRetentionExpiryTest = true;
            lightmapResidencyBudget = 1;
            lightmapResidentRetentionFrames = 2;
            deferred = true;
            lightmapSetCount = 9;
        } else if (argument == "--lightmap-residency-reorder-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapResidencyReorderTest = true;
            lightmapResidencyBudget = 1;
            lightmapResidentRetentionFrames = 2;
            deferred = true;
            lightmapSetCount = 4;
        } else if (argument.rfind("--lightmap-texture-cache=", 0) == 0) {
            char* end = nullptr;
            const unsigned long value =
                std::strtoul(argument.c_str() + 25, &end, 10);
            if (end == argument.c_str() + 25 || *end != '\0' || value > 64) {
                std::fprintf(stderr,
                             "--lightmap-texture-cache requires an integer in [0, 64]\n");
                return 2;
            }
            lightmapTextureCacheBudget = static_cast<std::uint32_t>(value);
            lightmapTextureCacheBudgetSpecified = true;
        } else if (argument == "--lightmap-texture-cache-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
            lightmapTextureCacheTest = true;
            lightmapTextureCacheBudget = 2;
            lightmapTextureCacheBudgetSpecified = true;
            lightmapResidencyBudget = 1;
            lightmapResidentRetentionFrames = 0;
            deferred = true;
            lightmapSetCount = 3;
        } else if (argument == "--lightmap-texture-cache-eviction-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
            lightmapTextureCacheEvictionTest = true;
            lightmapTextureCacheBudget = 1;
            lightmapTextureCacheBudgetSpecified = true;
            lightmapResidencyBudget = 1;
            lightmapResidentRetentionFrames = 0;
            deferred = true;
            lightmapSetCount = 4;
        } else if (argument == "--lightmap-texture-cache-shrink-test") {
            lightmap = true;
            lightmapMulti = true;
            lightmapSparse = true;
            lightmapTextureCacheShrinkTest = true;
            lightmapTextureCacheBudget = 4;
            lightmapTextureCacheBudgetSpecified = true;
            lightmapResidencyBudget = 1;
            lightmapResidentRetentionFrames = 0;
            deferred = true;
            lightmapSetCount = 4;
        } else if (argument == "--lightmap-no-uv1") {
            lightmapNoUv1 = true;
        } else if (argument.rfind("--lod-fade=", 0) == 0) {
            char* end = nullptr;
            const float value = std::strtof(argument.c_str() + 11, &end);
            if (end == argument.c_str() + 11 || *end != '\0' || !std::isfinite(value)) {
                std::fprintf(stderr, "--lod-fade requires a finite value\n");
                return 2;
            }
            lodFade = std::clamp(value, 0.0f, 1.0f);
            lightmap = true;
        } else if (argument.rfind("--lod-fade-basecolor=", 0) == 0) {
            char* end = nullptr;
            const float value = std::strtof(argument.c_str() + 21, &end);
            if (end == argument.c_str() + 21 || *end != '\0' || !std::isfinite(value)) {
                std::fprintf(stderr, "--lod-fade-basecolor requires a finite value\n");
                return 2;
            }
            lodFade = std::clamp(value, 0.0f, 1.0f);
        } else if (argument == "--distance-shadow-mask") {
            lightmap = true;
            lightmapShadowMask = true;
            distanceShadowMask = true;
        } else if (argument == "--probe-occlusion") {
            probeOcclusion = true;
        } else if (argument.rfind("--probe=", 0) == 0) {
            const std::string value = argument.substr(8);
            if (value == "off" || value == "none") {
                probeUsage = hbg::ecs_lighting::ProbeUsage::Off;
            } else if (value == "ambient") {
                probeUsage = hbg::ecs_lighting::ProbeUsage::Ambient;
            } else if (value == "custom") {
                probeUsage = hbg::ecs_lighting::ProbeUsage::Custom;
            } else if (value == "blend") {
                probeUsage = hbg::ecs_lighting::ProbeUsage::Blend;
            } else if (value == "volume" || value == "proxyVolume") {
                probeUsage = hbg::ecs_lighting::ProbeUsage::ProxyVolume;
            } else if (value == "apv") {
                probeUsage = hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume;
            } else {
                std::fprintf(stderr, "unknown --probe value: %s\n", value.c_str());
                return 2;
            }
        } else if (argument == "--apv-per-pixel") {
            apvPerPixel = true;
        } else if (argument == "--apv-forward") {
            apvPerPixel = true;
            apvForward = true;
        } else if (argument == "--apv-occlusion") {
            apvProbeOcclusion = true;
        } else if (argument == "--apv-gradient") {
            apvGradient = true;
        } else if (argument == "--apv-l2") {
            apvL2 = true;
        } else if (argument == "--apv-streaming") {
            apvStreaming = true;
        } else if (argument == "--texture-properties") {
            materialProperties = true;
            textureProperties = true;
        } else if (argument.rfind("--material-overrides=", 0) == 0) {
            materialOverridesPath = argument.substr(21);
            if (materialOverridesPath.empty()) {
                std::fprintf(stderr, "--material-overrides requires a JSON path\n");
                return 2;
            }
            materialProperties = true;
        } else if (argument.rfind("--material-overrides-out=", 0) == 0) {
            materialOverridesOutPath = argument.substr(25);
            if (materialOverridesOutPath.empty()) {
                std::fprintf(stderr, "--material-overrides-out requires a JSON path\n");
                return 2;
            }
        } else if (argument == "--material-editor") {
            materialEditor = true;
            materialProperties = true;
        } else if (argument == "--material-overrides-runtime") {
            materialOverridesRuntime = true;
            materialProperties = true;
        } else if (argument == "--material-overrides-clear") {
            materialOverridesClear = true;
            materialProperties = true;
        } else if (argument == "--alpha-clip") {
            alphaClip = true;
        } else if (argument.rfind("--alpha-clip-alpha=", 0) == 0) {
            const char* value = argument.c_str() + std::string("--alpha-clip-alpha=").size();
            char* end = nullptr;
            alphaClipAlpha = std::strtof(value, &end);
            if (end == value || *end != '\0' || !std::isfinite(alphaClipAlpha) ||
                alphaClipAlpha < 0.0f || alphaClipAlpha > 1.0f) {
                std::fprintf(stderr, "--alpha-clip-alpha requires a value in [0,1]\n");
                return 2;
            }
            alphaClipAlphaSpecified = true;
        } else if (argument.rfind("--alpha-remap-min=", 0) == 0) {
            const char* value = argument.c_str() + std::string("--alpha-remap-min=").size();
            char* end = nullptr;
            alphaRemapMin = std::strtof(value, &end);
            if (end == value || *end != '\0' || !std::isfinite(alphaRemapMin)) {
                std::fprintf(stderr, "--alpha-remap-min requires a finite value\n");
                return 2;
            }
            alphaRemapSpecified = true;
        } else if (argument.rfind("--alpha-remap-max=", 0) == 0) {
            const char* value = argument.c_str() + std::string("--alpha-remap-max=").size();
            char* end = nullptr;
            alphaRemapMax = std::strtof(value, &end);
            if (end == value || *end != '\0' || !std::isfinite(alphaRemapMax)) {
                std::fprintf(stderr, "--alpha-remap-max requires a finite value\n");
                return 2;
            }
            alphaRemapSpecified = true;
        } else if (argument == "--alpha-clip-transparent-texture") {
            alphaClipTransparentTexture = true;
        } else if (argument == "--normal-map") {
            normalMap = true;
        } else if (argument == "--mask-map") {
            maskMap = true;
        } else if (argument == "--double-sided") {
            doubleSided = true;
        } else if (argument.rfind("--cull-mode=", 0) == 0) {
            const std::string value = argument.substr(std::string("--cull-mode=").size());
            if (value == "off" || value == "none") {
                cullMode = hbg::asset::CullMode::Off;
            } else if (value == "front") {
                cullMode = hbg::asset::CullMode::Front;
            } else if (value == "back") {
                cullMode = hbg::asset::CullMode::Back;
            } else {
                std::fprintf(stderr, "--cull-mode requires off, front, or back\n");
                return 2;
            }
            cullModeSpecified = true;
        } else if (argument == "--negative-scale") {
            negativeScale = true;
        } else if (argument == "--plane") {
            plane = true;
        } else if (argument == "--dynamic") {
            dynamic = 10000;
        } else if (argument.rfind("--dynamic=", 0) == 0) {
            dynamic = static_cast<std::uint32_t>(std::strtoul(argument.c_str() + 10, nullptr, 10));
        } else if (argument == "--ecs-bench") {
            ecsBench = true;
        } else if (argument == "--cull-bench") {
            cullBench = true;
        } else if (argument == "--ecs-stats") {
            ecsStats = true;
        } else if (argument.rfind("--ecs-stats=", 0) == 0) {
            statsInterval = static_cast<std::uint32_t>(
                std::strtoul(argument.c_str() + 12, nullptr, 10));
            ecsStats = true;
        } else if (argument == "--stats-ui") {
            ecsStats = true;
            statsUi = true;
        } else if (argument == "--force-instance-upload") {
            forceInstanceDataUpload = true;
        } else if (argument == "--skin") {
            skin = true;
        } else if (argument == "--skin-one-bone") {
            skin = true;
            skinOneBone = true;
        } else if (argument == "--skin-four-bone") {
            skin = true;
            skinFourBone = true;
        } else if (argument == "--skin-sparse") {
            skin = true;
            skinCompute = true;
            skinSparse = true;
        } else if (argument == "--skin-sparse-12") {
            skin = true;
            skinCompute = true;
            skinSparse = true;
            skinSparse12 = true;
        } else if (argument == "--skin-many-bones") {
            skin = true;
            skinManyBones = true;
        } else if (argument == "--skin-compute") {
            skin = true;
            skinCompute = true;
        } else if (argument == "--skin-vertex") {
            skin = true;
            skinVertexOverride = true;
        } else if (argument == "--skin-cpu") {
            skin = true;
            skinCompute = true;
            skinCpu = true;
        } else if (argument == "--skin-bounds" || argument == "--skin-gpu-bounds") {
            skin = true;
            skinCompute = true;
            skinBounds = argument == "--skin-bounds";
            skinGpuBounds = argument == "--skin-gpu-bounds";
        } else if (argument == "--skin-bounds-test") {
            skin = true;
            skinCompute = true;
            skinOneBone = true;
            skinBoundsTest = true;
        } else if (argument == "--skin-morph") {
            skin = true;
            skinCompute = true;
            skinMorph = true;
        } else if (argument == "--morph-only") {
            skin = true;
            skinCompute = true;
            skinMorph = true;
            morphOnly = true;
        } else if (argument.rfind("--morph-weight=", 0) == 0) {
            skin = true;
            skinCompute = true;
            skinMorph = true;
            morphWeight = std::strtof(argument.c_str() + 15, nullptr);
        } else if (argument.rfind("--morph-targets=", 0) == 0) {
            skin = true;
            skinCompute = true;
            skinMorph = true;
            morphTargets = static_cast<std::uint32_t>(
                std::strtoul(argument.c_str() + 16, nullptr, 10));
            if (morphTargets == 0 || morphTargets > hbg::asset::kMaxMorphTargets) {
                std::fprintf(stderr, "--morph-targets must be in 1..%u\n",
                             hbg::asset::kMaxMorphTargets);
                return 2;
            }
        } else if (argument.rfind("--skin-instances=", 0) == 0) {
            skin = true;
            skinInstances = static_cast<std::uint32_t>(
                std::strtoul(argument.c_str() + 17, nullptr, 10));
            if (skinInstances == 0) {
                std::fprintf(stderr, "--skin-instances requires a positive count\n");
                return 2;
            }
        } else if (argument.rfind("--stream-test=", 0) == 0) {
            streamTest = static_cast<std::uint32_t>(
                std::strtoul(argument.c_str() + 14, nullptr, 10));
            if (streamTest == 0) {
                std::fprintf(stderr, "--stream-test requires a positive instance count\n");
                return 2;
            }
        } else if (argument.rfind("--stream-pack-test=", 0) == 0) {
            streamTest = static_cast<std::uint32_t>(
                std::strtoul(argument.c_str() + 19, nullptr, 10));
            if (streamTest == 0) {
                std::fprintf(stderr, "--stream-pack-test requires a positive instance count\n");
                return 2;
            }
            streamPack = true;
        } else if (argument == "--stream-lightmap") {
            streamLightmap = true;
        } else if (argument == "--stream-lightmap-layout") {
            streamLightmapLayout = true;
        } else if (argument == "--no-command-path") {
            commandPath = false;
        } else if (argument == "--hi-z") {
            hiZ = true;
        } else if (argument == "--hi-z-scene") {
            hiZ = true;
            hiZScene = true;
        } else if (argument == "--hi-z-view") {
            hiZ = true;
            hiZView = true;
        } else if (argument == "--multi-view") {
            multiView = true;
        } else if (argument == "--multi-view-bench") {
            multiView = true;
            multiViewBench = true;
        } else if (argument == "--freeze-static") {
            freezeStatic = true;
        } else if (argument.rfind("--pick=", 0) == 0) {
            const char* value = argument.c_str() + 7;
            char* endX = nullptr;
            char* endY = nullptr;
            pickX = std::strtof(value, &endX);
            pickY = endX != nullptr && *endX == ',' ? std::strtof(endX + 1, &endY) : 0.0f;
            if (endX == value || endX == nullptr || *endX != ',' || endY == nullptr ||
                endY == endX + 1 || *endY != '\0' || !std::isfinite(pickX) ||
                !std::isfinite(pickY)) {
                std::fprintf(stderr, "--pick requires normalized x,y coordinates\n");
                return 2;
            }
            pickArgPending = true;
        } else if (argument.rfind("--pick-box=", 0) == 0) {
            const char* value = argument.c_str() + 11;
            char* end0 = nullptr;
            char* end1 = nullptr;
            char* end2 = nullptr;
            char* end3 = nullptr;
            pickBoxX0 = std::strtof(value, &end0);
            pickBoxY0 = end0 != nullptr && *end0 == ',' ? std::strtof(end0 + 1, &end1) : 0.0f;
            pickBoxX1 = end1 != nullptr && *end1 == ',' ? std::strtof(end1 + 1, &end2) : 0.0f;
            pickBoxY1 = end2 != nullptr && *end2 == ',' ? std::strtof(end2 + 1, &end3) : 0.0f;
            if (end0 == value || end0 == nullptr || *end0 != ',' || end1 == nullptr ||
                end1 == end0 + 1 || *end1 != ',' || end2 == nullptr ||
                end2 == end1 + 1 || *end2 != ',' || end3 == nullptr ||
                end3 == end2 + 1 || *end3 != '\0' || !std::isfinite(pickBoxX0) ||
                !std::isfinite(pickBoxY0) || !std::isfinite(pickBoxX1) ||
                !std::isfinite(pickBoxY1)) {
                std::fprintf(stderr, "--pick-box requires normalized x0,y0,x1,y1 coordinates\n");
                return 2;
            }
            pickBoxArgPending = true;
        } else if (argument == "--pick-instancing") {
            pickInstancing = true;
        } else if (argument.rfind("--select=", 0) == 0) {
            selectSlot = static_cast<std::uint32_t>(
                std::strtoul(argument.c_str() + 9, nullptr, 10));
        } else if (argument.rfind("--pick-include=", 0) == 0) {
            const char* value = argument.c_str() + 15;
            char* end = nullptr;
            const unsigned long parsed = std::strtoul(value, &end, 10);
            if (end == value || end == nullptr || *end != '\0' || parsed >= UINT32_MAX) {
                std::fprintf(stderr, "--pick-include requires a slot index\n");
                return 2;
            }
            pickIncludeSlot = static_cast<std::uint32_t>(parsed);
        } else if (argument.rfind("--pick-exclude=", 0) == 0) {
            const char* value = argument.c_str() + 15;
            char* end = nullptr;
            const unsigned long parsed = std::strtoul(value, &end, 10);
            if (end == value || end == nullptr || *end != '\0' || parsed >= UINT32_MAX) {
                std::fprintf(stderr, "--pick-exclude requires a slot index\n");
                return 2;
            }
            pickExcludeSlot = static_cast<std::uint32_t>(parsed);
        } else if (argument.rfind("--pick-include-entity=", 0) == 0) {
            const char* value = argument.c_str() + 22;
            if (std::strcmp(value, "empty") == 0) {
                pickIncludeEntity = UINT32_MAX;
                pickIncludeEntityEmpty = true;
            } else {
                char* end = nullptr;
                const unsigned long parsed = std::strtoul(value, &end, 10);
                if (end == value || end == nullptr || *end != '\0' || parsed >= UINT32_MAX) {
                    std::fprintf(stderr,
                                 "--pick-include-entity requires an entity index or empty\n");
                    return 2;
                }
                pickIncludeEntity = static_cast<std::uint32_t>(parsed);
                pickIncludeEntityEmpty = false;
            }
        } else if (argument.rfind("--pick-exclude-entity=", 0) == 0) {
            const char* value = argument.c_str() + 22;
            char* end = nullptr;
            const unsigned long parsed = std::strtoul(value, &end, 10);
            if (end == value || end == nullptr || *end != '\0' || parsed >= UINT32_MAX) {
                std::fprintf(stderr, "--pick-exclude-entity requires an entity index\n");
                return 2;
            }
            pickExcludeEntity = static_cast<std::uint32_t>(parsed);
        } else if (argument.rfind("--cull-threads=", 0) == 0) {
            cullThreads = static_cast<std::uint32_t>(
                std::strtoul(argument.c_str() + 15, nullptr, 10));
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
                                 "[--ecs-bench] [--cull-bench] [--no-command-path] [--hi-z] [--hi-z-scene] [--hi-z-view] [--freeze-static] [--pick=x,y] [--pick-box=x0,y0,x1,y1] [--pick-instancing] [--select=slot] [--pick-include=slot] [--pick-exclude=slot] [--pick-include-entity=ID|empty] [--pick-exclude-entity=ID] [--cull-threads=N] [--static=N] [--visible=N] [--screenshot=path] "
                                 "[--shadows] [--contact-shadows] [--punctual-shadow] [--gpu-shadow] [--toggle-shadows] [--toggle-filter] [--deferred] "
                                 "[--motion] [--transparent] [--unlit] [--material-properties] [--lightmap] [--lightmap-direction] [--lightmap-shadow-mask] [--lightmap-multi] [--lightmap-atlas] [--no-lightmap-atlas] [--lightmap-atlas-async] [--lightmap-atlas-test] [--lightmap-atlas-alloc-test] [--lightmap-atlas-reorder-test] [--lightmap-atlas-compact-test] [--lightmap-atlas-grow-test] [--lightmap-atlas-reserve-test] [--lightmap-atlas-cache-test] [--lightmap-atlas-cache-evict-test] [--lightmap-sets=N] [--lightmap-cache-test] [--lightmap-update-test] [--lightmap-pack-fallback-test] [--lightmap-alias-test] [--lightmap-alias-budget-test] [--lightmap-alias-update-test] [--lightmap-alias-update-all-test] [--lightmap-residency-test] [--lightmap-residency-lru-test] [--lightmap-residency-restore-test] [--lightmap-residency-restore-fit-test] [--lightmap-residency-switch-test] [--lightmap-residency-retention-expiry-test] [--lightmap-residency-reorder-test] [--lightmap-texture-cache=N] [--lightmap-texture-cache-test] [--lightmap-texture-cache-eviction-test] [--lightmap-texture-cache-shrink-test] [--lightmap-resident-bytes=N] [--lightmap-resident-retention=N] [--lightmap-restore-budget=N] [--lightmap-restore-bytes=N] [--lightmap-sparse] [--lightmap-no-uv1] [--lod-fade=N] [--lod-fade-basecolor=N] [--distance-shadow-mask] [--probe-occlusion] [--probe=off|ambient|custom|blend|volume|apv] [--apv-per-pixel] [--apv-forward] [--apv-occlusion] [--apv-gradient] [--apv-l2] [--apv-streaming] [--apv-sky] [--apv-sky-direction] [--apv-brick-blend] [--apv-multi-cell] [--apv-no-brick-blend] [--apv-debug=level|validity|sky] [--apv-normal-bias=N] [--apv-view-bias=N] [--apv-bias-scale] [--apv-max-bricks=N] [--apv-max-pool-bytes=N] [--apv-stress=N] [--apv-stress-cycle] "
                                 "[--ecs-stats[=N]] [--stats-ui] [--force-instance-upload] "
                                 "[--texture-properties] [--material-overrides=path] [--material-overrides-out=path] [--material-overrides-runtime] [--material-editor] [--alpha-clip] [--alpha-clip-alpha=N] [--alpha-remap-min=N] [--alpha-remap-max=N] [--alpha-clip-transparent-texture] "
                                 "[--normal-map] [--mask-map] [--double-sided] [--cull-mode=off|front|back] [--negative-scale] [--plane] [--multi-view] [--multi-view-bench] [--skin] [--skin-compute] "
                                 "[--skin-instances=N] [--skin-one-bone|--skin-four-bone|--skin-sparse|--skin-sparse-12|--skin-many-bones] [--skin-compute|--skin-vertex] [--skin-cpu] [--skin-bounds] [--skin-gpu-bounds] [--skin-bounds-test] [--skin-morph|--morph-only] [--morph-weight=W] [--morph-targets=N] [--stream-test=N] [--stream-pack-test=N] [--stream-lightmap] [--stream-lightmap-layout]\n",
                         argv[0]);
            return 2;
        }
    }

    if (skinVertexOverride) {
        skinCompute = false;
    }
    if (ecsBench && !staticExplicit) {
        staticCount = dynamic < 1000000u ? 1000000u - dynamic : 0u;
    }
    if (staticCount > 0 && mode == "reference") {
        std::fprintf(stderr, "--static/--ecs-bench supports only --mode=ecs\n");
        return 2;
    }
    if (cullBench && mode != "ecs") {
        std::fprintf(stderr, "--cull-bench supports only --mode=ecs\n");
        return 2;
    }
    if ((pickArgPending || pickBoxArgPending || pickInstancing ||
         selectSlot != UINT32_MAX || pickIncludeSlot != UINT32_MAX ||
         pickExcludeSlot != UINT32_MAX || pickIncludeEntity != UINT32_MAX ||
         pickIncludeEntityEmpty || pickExcludeEntity != UINT32_MAX) &&
        mode != "ecs") {
        std::fprintf(stderr, "--pick/--pick-box/--pick-instancing/--select/--pick-include/--pick-exclude support only --mode=ecs\n");
        return 2;
    }
    if (freezeStatic && mode != "ecs") {
        std::fprintf(stderr, "--freeze-static supports only --mode=ecs\n");
        return 2;
    }
    if (multiView && mode != "ecs") {
        std::fprintf(stderr, "--multi-view supports only --mode=ecs\n");
        return 2;
    }
    if (mode == "reference" && !materialOverridesPath.empty()) {
        std::fprintf(stderr, "--material-overrides supports only --mode=ecs\n");
        return 2;
    }
    if (mode == "reference" &&
        (!materialOverridesOutPath.empty() || materialEditor || materialOverridesRuntime ||
         materialOverridesClear)) {
        std::fprintf(stderr,
                     "--material-overrides-out/--material-editor/--material-overrides-runtime/--material-overrides-clear "
                     "support only --mode=ecs\n");
        return 2;
    }
    if (materialEditor && !statsUi) {
        std::fprintf(stderr, "--material-editor requires --stats-ui\n");
        return 2;
    }
    if (!materialOverridesOutPath.empty() && materialOverridesPath.empty() && !materialEditor) {
        std::fprintf(stderr, "--material-overrides-out requires --material-overrides or --material-editor\n");
        return 2;
    }
    if (materialOverridesRuntime && materialOverridesPath.empty() && !materialEditor) {
        std::fprintf(stderr, "--material-overrides-runtime requires --material-overrides or --material-editor\n");
        return 2;
    }
    if (materialOverridesClear && materialOverridesPath.empty() && !materialEditor) {
        std::fprintf(stderr, "--material-overrides-clear requires --material-overrides or --material-editor\n");
        return 2;
    }
    if (alphaRemapSpecified) {
        alphaClip = true;
    }
    if ((alphaClipAlphaSpecified || alphaClipTransparentTexture) && !alphaClip) {
        std::fprintf(stderr,
                     "--alpha-clip-alpha/--alpha-clip-transparent-texture require --alpha-clip\n");
        return 2;
    }
    if (mode == "reference" && textureProperties) {
        std::fprintf(stderr, "--texture-properties supports only --mode=ecs\n");
        return 2;
    }
    if (mode == "reference" && lightmap) {
        std::fprintf(stderr, "--lightmap supports only --mode=ecs\n");
        return 2;
    }
    if (mode == "reference" && probeUsage != hbg::ecs_lighting::ProbeUsage::Off) {
        std::fprintf(stderr, "--probe supports only --mode=ecs\n");
        return 2;
    }
    if (probeOcclusion && probeUsage != hbg::ecs_lighting::ProbeUsage::Custom) {
        std::fprintf(stderr, "--probe-occlusion requires --probe=custom\n");
        return 2;
    }
    if (apvPerPixel && probeUsage != hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume) {
        std::fprintf(stderr, "--apv-per-pixel requires --probe=apv\n");
        return 2;
    }
    if (apvProbeOcclusion &&
        (!apvPerPixel || probeUsage != hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume)) {
        std::fprintf(stderr, "--apv-occlusion requires --probe=apv --apv-per-pixel\n");
        return 2;
    }
    if (apvL2 && probeUsage != hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume) {
        std::fprintf(stderr, "--apv-l2 requires --probe=apv\n");
        return 2;
    }
    if (apvSky && probeUsage != hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume) {
        std::fprintf(stderr, "--apv-sky requires --probe=apv\n");
        return 2;
    }
    if (apvSkyDirection &&
        (!apvSky || !apvPerPixel ||
         probeUsage != hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume)) {
        std::fprintf(stderr,
                     "--apv-sky-direction requires --probe=apv --apv-per-pixel --apv-sky\n");
        return 2;
    }
    if (apvStreaming && (!apvPerPixel || probeUsage != hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume)) {
        std::fprintf(stderr, "--apv-streaming requires --probe=apv --apv-per-pixel\n");
        return 2;
    }
    if (apvBrickBlendFixture &&
        (!apvPerPixel || probeUsage != hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume)) {
        std::fprintf(stderr, "--apv-brick-blend requires --probe=apv --apv-per-pixel\n");
        return 2;
    }
    if (apvBrickBlendFixture && (apvGradient || apvL2 || apvSky || apvStreaming)) {
        std::fprintf(stderr, "--apv-brick-blend cannot be combined with APV gradient/L2/sky/streaming\n");
        return 2;
    }
    if (apvMultiCellFixture &&
        probeUsage != hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume) {
        std::fprintf(stderr, "--apv-multi-cell requires --probe=apv\n");
        return 2;
    }
    if (apvMultiCellFixture &&
        (apvGradient || apvL2 || apvSky || apvStreaming || apvBrickBlendFixture)) {
        std::fprintf(stderr,
                     "--apv-multi-cell cannot be combined with APV gradient/L2/sky/streaming/brick-blend\n");
        return 2;
    }
    if (apvStressCells > 0 &&
        (!apvPerPixel || probeUsage != hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume)) {
        std::fprintf(stderr, "--apv-stress requires --probe=apv --apv-per-pixel\n");
        return 2;
    }
    if (apvStressCells > 0 &&
        (apvGradient || apvL2 || apvSky || apvStreaming || apvBrickBlendFixture ||
         apvMultiCellFixture || apvProbeOcclusion)) {
        std::fprintf(stderr,
                     "--apv-stress cannot be combined with other APV fixtures\n");
        return 2;
    }
    if (apvStressCycle && apvStressCells == 0) {
        std::fprintf(stderr, "--apv-stress-cycle requires --apv-stress=N\n");
        return 2;
    }
    if (apvDebugView >= 0 &&
        (!apvPerPixel || probeUsage != hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume)) {
        std::fprintf(stderr, "--apv-debug requires --probe=apv --apv-per-pixel\n");
        return 2;
    }
    if (apvNoBrickBlend && !apvPerPixel) {
        std::fprintf(stderr, "--apv-no-brick-blend requires --apv-per-pixel\n");
        return 2;
    }    if (apvPerPixel && !apvForward) {
        deferred = true;
    }
    if (skin && (staticCount > 0 || dynamic > 0)) {
        std::fprintf(stderr, "--skin supports only the default scene\n");
        return 2;
    }
    if (streamTest > 0 && (staticCount > 0 || dynamic > 0 || skin || shadows)) {
        std::fprintf(stderr, "--stream-test supports only the streamed scene\n");
        return 2;
    }
    if (streamTest > 0 && mode != "ecs") {
        std::fprintf(stderr, "--stream-test supports only --mode=ecs\n");
        return 2;
    }
    if (streamLightmap && streamTest == 0) {
        std::fprintf(stderr, "--stream-lightmap requires --stream-test or --stream-pack-test\n");
        return 2;
    }
    if (streamLightmapLayout && !streamLightmap) {
        std::fprintf(stderr, "--stream-lightmap-layout requires --stream-lightmap\n");
        return 2;
    }
    if (lightmapMulti && streamTest > 0) {
        std::fprintf(stderr, "--lightmap-multi does not support streamed scenes yet\n");
        return 2;
    }
    if (lightmapCacheTest && lightmapSetCount != 3) {
        std::fprintf(stderr, "--lightmap-cache-test requires the default three-set scene\n");
        return 2;
    }
    if (lightmapSparse && lightmapSetCount <= 8 && !lightmapResidencyFitTest &&
        !lightmapAliasTest && !lightmapAliasBudgetTest && !lightmapAliasUpdateTest &&
        !lightmapAliasUpdateAllTest && !lightmapTextureCacheTest &&
        !lightmapTextureCacheEvictionTest && !lightmapTextureCacheShrinkTest) {
        std::fprintf(stderr, "--lightmap-sparse requires --lightmap-sets with more than 8 sets\n");
        return 2;
    }
    if (lightmapSparse && lightmapCacheTest) {
        std::fprintf(stderr, "--lightmap-sparse cannot be combined with --lightmap-cache-test\n");
        return 2;
    }
    if (lightmapUpdateTest && (lightmapCacheTest || lightmapSparse)) {
        std::fprintf(stderr, "--lightmap-update-test cannot be combined with cache/sparse tests\n");
        return 2;
    }
    if (lightmapUpdateTest && lightmapSetCount != 3) {
        std::fprintf(stderr, "--lightmap-update-test requires the default three-set scene\n");
        return 2;
    }
    if (lightmapPackFallbackTest &&
        (lightmapUpdateTest || lightmapCacheTest || lightmapAliasTest ||
         lightmapAliasBudgetTest || lightmapAliasUpdateTest || lightmapAliasUpdateAllTest)) {
        std::fprintf(stderr, "--lightmap-pack-fallback-test cannot be combined with other lightmap mutation tests\n");
        return 2;
    }
    if ((lightmapAliasUpdateTest || lightmapAliasUpdateAllTest) &&
        (lightmapUpdateTest || lightmapCacheTest || lightmapAliasTest ||
         lightmapAliasBudgetTest)) {
        std::fprintf(stderr, "lightmap alias update tests cannot be combined with other lightmap mutation tests\n");
        return 2;
    }
    if (lightmapMulti && (lightmapDirection || lightmapShadowMask)) {
        std::fprintf(stderr, "--lightmap-multi currently supports color-only lightmaps\n");
        return 2;
    }
    std::vector<hbg::ecs_asset::MaterialOverride> materialOverrides;
    std::unique_ptr<hbg::ecs_render::MaterialPropertyRegistry> ecsProperties;
    if (materialProperties || lightmap || lodFade >= 0.0f ||
        probeUsage != hbg::ecs_lighting::ProbeUsage::Off) {
        ecsProperties = std::make_unique<hbg::ecs_render::MaterialPropertyRegistry>();
        ecsProperties->registerProperty<SmokeCustomMaterialProperty>("_SmokeCustomColor");
        if (textureProperties) {
            ecsProperties->registerProperty<TexturePropertyA>("_TexturePropertyA");
            ecsProperties->registerProperty<TexturePropertyB>("_TexturePropertyB");
            ecsProperties->registerProperty<TexturePropertyC>("_TexturePropertyC");
            ecsProperties->registerProperty<TexturePropertyD>("_TexturePropertyD");
            ecsProperties->registerProperty<TexturePropertyE>("_TexturePropertyE");
            ecsProperties->registerProperty<TexturePropertyF>("_TexturePropertyF");
        }
    }
    if (!materialOverridesPath.empty()) {
        std::string overrideError;
        if (!hbg::ecs_asset::loadMaterialOverrides(materialOverridesPath, materialOverrides,
                                                   &overrideError)) {
            std::fprintf(stderr, "material override load failed: %s\n", overrideError.c_str());
            return 1;
        }
        if (materialOverrides.empty()) {
            std::fprintf(stderr, "material override file contains no overrides\n");
            return 1;
        }
    }
    const std::uint32_t skinInstanceCount = skinInstances > 0 ? skinInstances : 3u;
    const std::uint32_t instanceCount =
        streamTest > 0 ? streamTest
                       : (staticCount > 0 ? staticCount + dynamic
                                         : (dynamic > 0 ? dynamic
                                                       : (skin ? skinInstanceCount : 3u)));
    visibleCount = std::min(visibleCount, instanceCount);
    const std::uint32_t staticVisibleCount =
        staticCount > 0 ? std::min(staticCount, visibleCount > dynamic ? visibleCount - dynamic : 0u)
                        : 0u;

    hbg::ecs::World world;
    hbg::ecs_asset::AssetRegistry assets;
    const hbg::ecs_lighting::ProbeSet probeSet = makeProbeSet();
    const std::vector<hbg::ecs_lighting::LightProbeVolume> probeVolumes{
        makeLightProbeVolume()};
    hbg::ecs::SHCoefficients customProbeSH =
        hbg::ecs_lighting::makeConstantSH(hbg::Vec3(0.55f, 0.80f, 0.65f));
    if (probeOcclusion) {
        customProbeSH.sh[7] = hbg::Vec4(1.0f, 1.0f, 0.5f, 1.0f);
    }
    std::vector<hbg::ecs_lighting::ApvVolume> apvVolumes;
    if (probeUsage == hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume) {
        if (apvStressCells > 0) {
            apvVolumes.push_back(makeApvStressVolume(apvStressCells));
        } else if (apvBrickBlendFixture) {
            apvVolumes.push_back(makeApvBrickBlendVolume());
        } else if (apvMultiCellFixture) {
            apvVolumes.push_back(makeApvMultiCellVolume());
        } else {
            const hbg::Vec3 apvColor = apvSky ? hbg::Vec3(0.04f, 0.05f, 0.04f)
                                              : hbg::Vec3(0.55f, 0.80f, 0.65f);
            apvVolumes.push_back(
                makeApvVolume(apvColor, apvGradient, apvL2, apvSky, apvProbeOcclusion));
        }
        if (apvDebugView >= 0) {
            std::printf("apv_debug view=%d\n", apvDebugView);
        }
    }
    std::string probeError;
    if (!hbg::ecs_lighting::validateProbeSet(probeSet, &probeError)) {
        std::fprintf(stderr, "probe set validation failed: %s\n", probeError.c_str());
        return 1;
    }
    if (!hbg::ecs_lighting::validateLightProbeVolume(probeVolumes.front(), &probeError)) {
        std::fprintf(stderr, "probe volume validation failed: %s\n", probeError.c_str());
        return 1;
    }
    if (probeUsage == hbg::ecs_lighting::ProbeUsage::ProxyVolume) {
        std::printf("probe_volume volumes=%zu probes=%zu\n", probeVolumes.size(),
                    probeVolumes.front().sh.size());
    }
    if (probeUsage == hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume) {
        if (apvVolumes.empty() ||
            !hbg::ecs_lighting::validateApvVolume(apvVolumes.front(), &probeError)) {
            std::fprintf(stderr, "APV validation failed: %s\n", probeError.c_str());
            return 1;
        }
        std::printf("apv volumes=%zu cells=%zu bricks=%zu probes=%zu\n",
                    apvVolumes.size(), apvVolumes.front().cells.size(),
                    apvVolumes.front().bricks.size(),
                    apvVolumes.front().probes.size());
        if (apvMultiCellFixture) {
            std::printf("apv_multi_cell fixture=1\n");
        }
        if (apvStressCells > 0) {
            std::printf("apv_stress cells=%zu bricks=%zu probes=%zu\n",
                        apvVolumes.front().cells.size(),
                        apvVolumes.front().bricks.size(),
                        apvVolumes.front().probes.size());
        }
    }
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
    if (alphaClip) {
        material.name = "alpha_clip";
        material.alphaMode = hbg::asset::AlphaMode::Mask;
        material.alphaCutoff = 0.5f;
        material.baseColorFactor.w = alphaClipAlpha;
        material.alphaRemapMin = alphaRemapMin;
        material.alphaRemapMax = alphaRemapMax;
        materialName = "alpha_clip";
    }
    if (alphaClip && alphaClipTransparentTexture) {
        const hbg::ecs_asset::TextureHandle transparentHandle =
            addSolidImage(assets, "smoke_alpha_clip_transparent", {255, 255, 255, 0});
        if (!transparentHandle.valid()) {
            std::fprintf(stderr, "failed to create transparent alpha clip texture\n");
            return 1;
        }
        material.baseColorTexture.imageIndex = static_cast<int>(transparentHandle.value);
    }
    if (lightmap) {
        material.metallic = 0.0f;
        material.roughness = 0.85f;
    }
    if (probeUsage != hbg::ecs_lighting::ProbeUsage::Off) {
        material.metallic = 0.0f;
        material.roughness = 0.85f;
    }
    if (normalMap) {
        const hbg::ecs_asset::TextureHandle normalHandle =
            addSolidImage(assets, "smoke_normal", {192, 192, 255, 255});
        if (!normalHandle.valid()) {
            std::fprintf(stderr, "failed to create normal map image\n");
            return 1;
        }
        material.normalTexture.imageIndex = static_cast<int>(normalHandle.value);
        materialName += "_normal";
    }
    if (maskMap) {
        const hbg::ecs_asset::TextureHandle maskHandle =
            addSolidImage(assets, "smoke_mask", {255, 96, 32, 255});
        if (!maskHandle.valid()) {
            std::fprintf(stderr, "failed to create mask map image\n");
            return 1;
        }
        material.metallicRoughnessTexture.imageIndex = static_cast<int>(maskHandle.value);
        material.occlusionTexture.imageIndex = static_cast<int>(maskHandle.value);
        materialName += "_mask";
    }
    if (doubleSided) {
        material.doubleSided = true;
        material.cullMode = hbg::asset::CullMode::Off;
        materialName += "_double";
    }
    if (cullModeSpecified) {
        material.cullMode = cullMode;
        materialName += "_cull";
    }
    const hbg::ecs_asset::MeshHandle meshHandle =
        skin ? assets.addMesh("skin_bar", makeSkinBarMesh(skinOneBone, skinFourBone, skinSparse,
                                                           skinMorph, !morphOnly, skinSparse12,
                                                           morphTargets))
             : (plane ? assets.addMesh("plane", makePlaneMesh())
                      : assets.addMesh("cube", makeCubeMesh(!lightmapNoUv1)));
    const hbg::ecs_asset::SkinHandle skinHandle =
        skin ? assets.addSkin("skin_bar.skin",
                              makeSkinBar(0.55f, skinSparse,
                                          skinBoundsTest ? kSkinBoundsTestOffset : 0.0f,
                                          skinSparse12, skinManyBones))
             : hbg::ecs_asset::SkinHandle{};
    const hbg::ecs_asset::MaterialHandle materialHandle =
        assets.addMaterial(materialName, material);
    std::filesystem::path streamPackPath;
    hbg::asset::GltfLoadResult streamPackScene;
    if (streamPack) {
        streamPackPath = prepareSmokeAssetPack();
        streamPackScene = hbg::asset::GltfLoader::load(streamPackPath);
        if (!streamPackScene.ok()) {
            std::fprintf(stderr, "stream pack glTF load failed: %s\n",
                         streamPackScene.error.c_str());
            return 1;
        }
    }
    const auto makeStreamChunk = [&](std::string name) {
        hbg::ecs_asset::SceneChunk chunk;
        chunk.name = std::move(name);
        hbg::ecs_asset::InstanceGroup group;
        group.name = chunk.name;
        if (streamPackScene.ok()) {
            hbg::ecs_asset::SceneAssetPack pack;
            pack.name = "rocks";
            pack.source = streamPackPath;
            pack.sourceVersion = 1;
            pack.scene = *streamPackScene.scene;
            chunk.assetPacks.push_back(std::move(pack));
            group.mesh = "Triangle";
            group.material = "Default";
        } else {
            group.mesh = assets.meshName(meshHandle);
            group.material = assets.materialName(materialHandle);
        }
        group.count = streamTest;
        group.isStatic = true;
        group.filter.motionMode = hbg::ecs::MotionVectorGenerationMode::Camera;
        if (streamLightmap) {
            const std::uint32_t lightmapSize = chunk.name == "alpha" ? 8u : 16u;
            hbg::asset::ImageAsset image = makeLightmapImage(lightmapSize);
            image.name = chunk.name + ".lightmap";
            chunk.lightmaps.colors.push_back(std::move(image));
            if (streamLightmapLayout && chunk.name != "alpha") {
                hbg::asset::ImageAsset direction = makeLightmapImage(lightmapSize, 0.5f);
                direction.name = chunk.name + ".direction";
                chunk.lightmaps.directions.push_back(std::move(direction));
                hbg::asset::ImageAsset shadowMask = makeLightmapImage(lightmapSize, 0.75f);
                shadowMask.name = chunk.name + ".shadowMask";
                chunk.lightmaps.shadowMasks.push_back(std::move(shadowMask));
            }
            group.hasLightmap = true;
            group.lightmapIndex = 0;
            group.lightmapST = hbg::Vec4(1.0f, 1.0f, 0.0f, 0.0f);
        }
        chunk.instanceGroups.push_back(std::move(group));
        hbg::ecs_asset::InstanceBlob blob;
        blob.count = streamTest;
        blob.transforms.resize(streamTest);
        for (std::uint32_t index = 0; index < streamTest; ++index) {
            blob.transforms[index] = staticBenchTransform(index, streamTest);
        }
        chunk.instanceBlobs.push_back(std::move(blob));
        return chunk;
    };
    std::unique_ptr<hbg::ecs_asset::SceneStreamer> streamer;
    if (streamTest > 0) {
        streamer = std::make_unique<hbg::ecs_asset::SceneStreamer>(world, assets);
        std::string streamError;
        if (!streamer->load(makeStreamChunk("alpha"), &streamError)) {
            std::fprintf(stderr, "stream chunk alpha load failed: %s\n",
                         streamError.c_str());
            return 1;
        }
    }
    if (materialEditor && materialOverrides.empty()) {
        hbg::ecs_asset::MaterialOverride custom;
        custom.name = "Custom";
        custom.baseMaterial = materialName;
        custom.properties = {
            {"_BaseColor", material.baseColorFactor, 4},
            {"_EmissiveColor",
             hbg::Vec4(material.emissiveFactor.x * material.emissiveStrength,
                       material.emissiveFactor.y * material.emissiveStrength,
                       material.emissiveFactor.z * material.emissiveStrength, 0.0f),
             3},
            {"_AlphaCutoff", hbg::Vec4(material.alphaCutoff, 0.0f, 0.0f, 0.0f), 1},
            {"_Metallic", hbg::Vec4(material.metallic, 0.0f, 0.0f, 0.0f), 1},
            {"_Smoothness", hbg::Vec4(1.0f - material.roughness, 0.0f, 0.0f, 0.0f), 1},
        };
        materialOverrides.push_back(std::move(custom));
    }
    if (!materialOverrides.empty()) {
        std::string overrideValidationError;
        const bool overridesValid =
            ecsProperties != nullptr
                ? hbg::ecs_asset::validateMaterialOverrides(
                      materialOverrides, assets, *ecsProperties,
                      &overrideValidationError)
                : hbg::ecs_asset::validateMaterialOverrides(
                      materialOverrides, assets, &overrideValidationError);
        if (!overridesValid) {
            std::fprintf(stderr, "material override validation failed: %s\n",
                         overrideValidationError.c_str());
            return 1;
        }
        for (const hbg::ecs_asset::MaterialOverride& materialOverride : materialOverrides) {
            if (materialOverride.baseMaterial != materialName) {
                std::fprintf(stderr,
                             "material override '%s' baseMaterial '%s' does not match '%s'\n",
                             materialOverride.name.c_str(),
                             materialOverride.baseMaterial.c_str(), materialName.c_str());
                return 1;
            }
        }
        if (!materialOverridesOutPath.empty()) {
            std::string overrideSaveError;
            if (!hbg::ecs_asset::saveMaterialOverrides(
                    materialOverridesOutPath, materialOverrides, &overrideSaveError)) {
                std::fprintf(stderr, "material override save failed: %s\n",
                             overrideSaveError.c_str());
                return 1;
            }
            HBG_LOGI("saved material overrides to {}", materialOverridesOutPath);
        }
        HBG_LOGI("loaded {} material overrides", materialOverrides.size());
    }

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
    if (streamTest == 0 && staticCount == 0 && dynamic == 0) {
        const std::uint32_t defaultCount = skin ? skinInstanceCount : 3u;
        defaultGroup.mesh = assets.meshName(meshHandle);
        defaultGroup.material = assets.materialName(materialHandle);
        defaultGroup.count = defaultCount;
        defaultGroup.isStatic = true;
        defaultBlob.count = defaultCount;
        if (skin && defaultCount != 3u) {
            defaultBlob.transforms.reserve(defaultCount);
            for (std::uint32_t index = 0; index < defaultCount; ++index) {
                defaultBlob.transforms.push_back(skinBenchTransform(index, defaultCount));
            }
        } else if (hiZScene) {
            hbg::Mat4 occluder = translation(0.0f, 0.0f, 0.0f);
            occluder.values[0] = 4.0f;
            occluder.values[5] = 4.0f;
            occluder.values[10] = 4.0f;
            defaultBlob.transforms = {occluder, translation(0.0f, 0.0f, -5.0f),
                                      translation(2.0f, 0.0f, 0.0f)};
        } else if (transparent) {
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
    if (negativeScale) {
        hbg::Mat4 flip = hbg::Mat4::identity();
        flip.values[0] = -1.0f;
        for (hbg::Mat4& transform : blob.transforms) {
            transform = transform * flip;
        }
        for (hbg::Mat4& transform : blob.previousTransforms) {
            transform = transform * flip;
        }
    }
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
    if (lightmap) {
        const auto assignLightmap = [&](hbg::ecs_asset::InstanceGroup& group,
                                        std::uint32_t lightmapSet) {
            group.hasLightmap = true;
            group.lightmapIndex = 0;
            group.lightmapSet = lightmapSet;
            group.lightmapST = hbg::Vec4(1.0f, 1.0f, 0.0f, 0.0f);
        };
        assignLightmap(staticGroup, 0);
        assignLightmap(dynamicGroup, 0);
        assignLightmap(defaultGroup,
                       lightmapSparse ? 0 : (lightmapMulti ? lightmapSetCount - 1 : 0));
    }
    if (probeUsage != hbg::ecs_lighting::ProbeUsage::Off) {
        const auto assignProbe = [&](hbg::ecs_asset::InstanceGroup& group) {
            group.probeUsage = probeUsage;
            if (probeUsage == hbg::ecs_lighting::ProbeUsage::Custom) {
                group.hasCustomSH = true;
                group.customSH = customProbeSH;
            } else if (probeUsage == hbg::ecs_lighting::ProbeUsage::ProxyVolume ||
                       probeUsage == hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume) {
                group.probeVolume = "smoke";
            }
        };
        assignProbe(staticGroup);
        assignProbe(dynamicGroup);
        assignProbe(defaultGroup);
    }
    const auto importBegin = std::chrono::steady_clock::now();
    if (staticCount > 0 &&
        !hbg::ecs_asset::importInstanceGroup(world, assets, staticGroup, staticBlob, &error, &probeSet, nullptr, &probeVolumes, nullptr, &apvVolumes)) {
        std::fprintf(stderr, "ecs static import failed: %s\n", error.c_str());
        return 1;
    }
    if (dynamic > 0 &&
        !hbg::ecs_asset::importInstanceGroup(world, assets, dynamicGroup, dynamicBlob, &error, &probeSet, nullptr, &probeVolumes, nullptr, &apvVolumes)) {
        std::fprintf(stderr, "ecs dynamic import failed: %s\n", error.c_str());
        return 1;
    }
    if (streamTest == 0 && staticCount == 0 && dynamic == 0 &&
        !hbg::ecs_asset::importInstanceGroup(world, assets, defaultGroup, defaultBlob, &error, &probeSet, nullptr, &probeVolumes, nullptr, &apvVolumes)) {
        std::fprintf(stderr, "ecs default import failed: %s\n", error.c_str());
        return 1;
    }
    if (lodFade >= 0.0f) {
        auto renderView =
            world.registry().view<hbg::ecs::LocalToWorld, hbg::ecs::MaterialMeshInfo>();
        for (const entt::entity entity : renderView) {
            world.registry().emplace<hbg::ecs::BuiltinMaterialPropertyUnity_LODFade>(
                entity, hbg::ecs::BuiltinMaterialPropertyUnity_LODFade{hbg::Vec4(lodFade, 1.0f, 0.0f, 0.0f)});
        }
    }
    if (skinMorph) {
        auto morphView =
            world.registry().view<hbg::ecs::LocalToWorld, hbg::ecs::MaterialMeshInfo>();
        for (const entt::entity entity : morphView) {
            hbg::ecs::BlendShapeWeights weights;
            weights.count = morphTargets;
            weights.values[weights.count - 1] = morphWeight;
            world.registry().emplace_or_replace<hbg::ecs::BlendShapeWeights>(entity, weights);
        }
    }
    if (skin && !morphOnly && skinHandle.valid()) {
        auto skinView =
            world.registry().view<hbg::ecs::LocalToWorld, hbg::ecs::MaterialMeshInfo>();
        for (const entt::entity entity : skinView) {
            world.registry().emplace_or_replace<hbg::ecs::SkinAssetHandle>(
                entity, hbg::ecs::SkinAssetHandle{skinHandle.value});
        }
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
        const hbg::ecs_asset::MeshHandle groundMeshHandle =
            skin ? assets.addMesh("ground_cube", makeCubeMesh()) : meshHandle;
        hbg::ecs_asset::InstanceGroup groundGroup;
        groundGroup.mesh = assets.meshName(groundMeshHandle);
        groundGroup.material = assets.materialName(materialHandle);
        groundGroup.count = 1;
        groundGroup.isStatic = true;
        if (lightmap) {
            groundGroup.hasLightmap = true;
            groundGroup.lightmapIndex = 0;
            groundGroup.lightmapSet = lightmapSparse ? 0 : (lightmapMulti ? 1 : 0);
            groundGroup.lightmapST = hbg::Vec4(1.0f, 1.0f, 0.0f, 0.0f);
        }
        groundGroup.probeUsage = probeUsage;
        if (probeUsage == hbg::ecs_lighting::ProbeUsage::Custom) {
            groundGroup.hasCustomSH = true;
            groundGroup.customSH = customProbeSH;
        } else if (probeUsage == hbg::ecs_lighting::ProbeUsage::ProxyVolume ||
                   probeUsage == hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume) {
            groundGroup.probeVolume = "smoke";
        }
        hbg::ecs_asset::InstanceBlob groundBlob;
        groundBlob.count = 1;
        groundBlob.transforms = {groundMatrix};
        if (motion) {
            groundBlob.previousTransforms = groundBlob.transforms;
        }
        if (!hbg::ecs_asset::importInstanceGroup(world, assets, groundGroup, groundBlob, &error, &probeSet, nullptr, &probeVolumes, nullptr, &apvVolumes)) {
            std::fprintf(stderr, "ecs ground import failed: %s\n", error.c_str());
            return 1;
        }
    }

    if (!materialOverrides.empty()) {
        if (!materialOverridesRuntime) {
            std::size_t overrideIndex = 0;
            auto view = world.registry().view<hbg::ecs::LocalToWorld>();
            for (const entt::entity entity : view) {
                const hbg::ecs_asset::MaterialOverride& materialOverride =
                    materialOverrides[overrideIndex % materialOverrides.size()];
                bool applied = false;
                if (ecsProperties != nullptr) {
                    hbg::ecs_asset::clearMaterialOverrideProperties(world, entity,
                                                                     *ecsProperties);
                    applied = hbg::ecs_asset::applyMaterialOverride(
                        world, entity, materialOverride, *ecsProperties, &error);
                } else {
                    hbg::ecs_asset::clearMaterialOverrideProperties(world, entity);
                    applied = hbg::ecs_asset::applyMaterialOverride(
                        world, entity, materialOverride, &error);
                }
                if (!applied) {
                    std::fprintf(stderr, "material override apply failed: %s\n",
                                 error.c_str());
                    return 1;
                }
                ++overrideIndex;
            }
        }
    } else if (materialProperties) {
        const std::array<hbg::Vec4, 6> colors = {
            hbg::Vec4(0.95f, 0.18f, 0.12f, 1.0f), hbg::Vec4(0.18f, 0.82f, 0.24f, 1.0f),
            hbg::Vec4(0.16f, 0.36f, 0.95f, 1.0f), hbg::Vec4(0.95f, 0.76f, 0.16f, 1.0f),
            hbg::Vec4(0.82f, 0.18f, 0.86f, 1.0f), hbg::Vec4(0.16f, 0.82f, 0.86f, 1.0f)};
        const std::array<float, 6> alphaValues = {0.2f, 0.95f, 0.4f,
                                                  0.85f, 0.15f, 0.7f};
        std::uint32_t colorIndex = 0;
        auto view = world.registry().view<hbg::ecs::LocalToWorld>();
        for (const entt::entity entity : view) {
            const std::size_t paletteIndex = colorIndex % colors.size();
            hbg::Vec4 color = colors[paletteIndex];
            if (alphaClip) {
                color.w = alphaValues[paletteIndex];
            }
            world.registry().emplace_or_replace<hbg::ecs::HDRPMaterialPropertyBaseColor>(entity).value =
                color;
            world.registry().emplace_or_replace<hbg::ecs::HDRPMaterialPropertyEmissiveColor>(entity).value =
                hbg::Vec3(color.x, color.y, color.z) * 0.04f;
            world.registry().emplace_or_replace<hbg::ecs::HDRPMaterialPropertyAlphaCutoff>(entity).value =
                0.5f;
            world.registry().emplace_or_replace<hbg::ecs::HDRPMaterialPropertyMetallic>(entity).value =
                (colorIndex & 1u) != 0 ? 0.85f : 0.05f;
            world.registry().emplace_or_replace<hbg::ecs::HDRPMaterialPropertySmoothness>(entity).value =
                std::min(0.95f, 0.15f + 0.12f * static_cast<float>(colorIndex % 6));
            if (textureProperties) {
                world.registry().emplace_or_replace<TexturePropertyA>(entity).value = color;
                world.registry().emplace_or_replace<TexturePropertyB>(entity).value = color;
                world.registry().emplace_or_replace<TexturePropertyC>(entity).value = color;
                world.registry().emplace_or_replace<TexturePropertyD>(entity).value = color;
                world.registry().emplace_or_replace<TexturePropertyE>(entity).value = color;
                world.registry().emplace_or_replace<TexturePropertyF>(entity).value = color;
            }
            ++colorIndex;
        }
    }

    if (freezeStatic) {
        const std::size_t frozen =
            hbg::ecs::freezeStaticRenderScene(world.registry());
        const std::size_t lodFrozen =
            hbg::ecs::freezeStaticLODObjects(world.registry());
        HBG_LOGI("frozen static entities: {} (LOD objects: {})", frozen, lodFrozen);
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
    if (skinBoundsTest) {
        templateScene.cameras.front().world = hbg::inverse(hbg::lookAtRH(
            hbg::Vec3(kSkinBoundsTestOffset, 1.5f, 6.0f),
            hbg::Vec3(kSkinBoundsTestOffset, 0.5f, 0.0f), hbg::Vec3(0.0f, 1.0f, 0.0f)));
    }
    if (lightmap) {
        if (lightmapAtlasTest) {
            for (std::uint32_t index = 0; index < lightmapSetCount; ++index) {
                hbg::asset::LightmapSet set;
                set.colors.push_back(
                    makeLightmapImage(8, 0.85f - 0.10f * static_cast<float>(index)));
                if (index == 1) {
                    set.directions.push_back(makeLightmapDirectionImage(8));
                    set.shadowMasks.push_back(makeLightmapShadowMaskImage(8));
                }
                templateScene.lightmapSets.push_back(std::move(set));
            }
        } else if (lightmapMulti) {
            hbg::asset::LightmapSet first;
            first.colors.push_back(makeLightmapImage());
            templateScene.lightmapSets.push_back(std::move(first));
            hbg::asset::LightmapSet second;
            second.colors.push_back(makeLightmapImage(16, 0.5f));
            second.directions.assign(lightmapUpdateTest ? 1u : 0u, makeLightmapDirectionImage(16));
            second.shadowMasks.assign(lightmapUpdateTest ? 1u : 0u, makeLightmapShadowMaskImage(16));
            templateScene.lightmapSets.push_back(std::move(second));
            for (std::uint32_t index = 2; index < lightmapSetCount; ++index) {
                hbg::asset::LightmapSet set;
                set.colors.push_back(makeLightmapImage(
                    8 + index, 0.9f - 0.04f * static_cast<float>(index)));
                templateScene.lightmapSets.push_back(std::move(set));
            }
        } else {
            templateScene.lightmaps.colors.push_back(makeLightmapImage());
            if (lightmapDirection) {
                templateScene.lightmaps.directions.push_back(makeLightmapDirectionImage());
            }
            if (lightmapShadowMask) {
                templateScene.lightmaps.shadowMasks.push_back(makeLightmapShadowMaskImage());
            }
        }
        if ((lightmapAliasTest || lightmapAliasBudgetTest ||
             lightmapAliasUpdateTest || lightmapAliasUpdateAllTest) &&
            templateScene.lightmapSets.size() >= 2) {
            templateScene.lightmapSets[1] = templateScene.lightmapSets[0];
        }
        if (templateScene.lightmaps.valid()) {
            templateScene.lightmaps.refreshContentHash();
            templateScene.lightmaps.refreshPackedData();
        }
        for (hbg::asset::LightmapSet& set : templateScene.lightmapSets) {
            if (set.valid()) {
                set.refreshContentHash();
                set.refreshPackedData();
            }
        }
    }
    hbg::render::Light sun = makeLight();
    sun.useShadowMask = !distanceShadowMask;
    if (lightmapShadowMask || probeOcclusion || apvProbeOcclusion) {
        sun.occlusionMaskChannel = 2;
    }
    templateScene.lights.push_back(sun);
    if (punctualShadow) {
        hbg::render::Light point = makePointLight();
        point.useShadowMask = !distanceShadowMask;
        if (lightmapShadowMask || probeOcclusion || apvProbeOcclusion) {
            point.occlusionMaskChannel = 2;
        }
        templateScene.lights.push_back(point);
    }

    hbg::ecs_asset::EcsRenderSceneBridge bridge;
    if (!bridge.init(assets, &templateScene, &error) ||
        !bridge.sync(assets, renderWorld, &error, mode == "reference")) {
        std::fprintf(stderr, "ecs bridge failed: %s\n", error.c_str());
        return 1;
    }
    std::unique_ptr<hbg::ecs_lighting::ApvCellStreamer> apvStreamer;
    std::uint32_t apvStreamingVolume = 0;
    std::uint64_t apvStreamingRevision = 0;
    std::uint32_t apvStreamingStage = 0;
    std::uint64_t apvStressRevision = 1;
    if (apvStreaming) {
        const std::filesystem::path path =
            std::filesystem::temp_directory_path() / "ecs_graphics_smoke_apv_stream.apv";
        if (apvVolumes.empty()) {
            std::fprintf(stderr, "apv streaming fixture is empty\n");
            return 1;
        }
        hbg::ecs_lighting::ApvVolume streamingVolume = apvVolumes.front();
        appendApvStreamingCell(streamingVolume, 1,
                               hbg::Vec3(0.05f, 0.35f, 0.90f));
        appendApvStreamingCell(streamingVolume, 2,
                               hbg::Vec3(0.90f, 0.25f, 0.05f));
        if (!hbg::ecs_lighting::writeApvVolume(path, streamingVolume, &error)) {
            std::fprintf(stderr, "apv streaming fixture failed: %s\n", error.c_str());
            return 1;
        }
        apvStreamer = std::make_unique<hbg::ecs_lighting::ApvCellStreamer>(1);
        if (!apvStreamer->openVolume(
                hbg::ecs_lighting::ApvStreamingVolumeDesc{"smoke", path},
                apvStreamingVolume, &error) ||
            !bridge.setApvStreamingVolumes(*apvStreamer, 1, &error) ||
            !apvStreamer->requestCell(apvStreamingVolume, 0, 1, &error)) {
            std::fprintf(stderr, "apv streaming setup failed: %s\n", error.c_str());
            return 1;
        }
        apvStreamingRevision = 1;
        apvStreamingStage = 1;
    } else if (apvPerPixel &&
               !bridge.setApvVolumes(apvVolumes, 1, &error)) {
        std::fprintf(stderr, "apv gpu bridge failed: %s\n", error.c_str());
        return 1;
    }
    if (streamLightmap && !bridge.syncLightmaps(*streamer, &error)) {
        std::fprintf(stderr, "stream lightmap bridge sync failed: %s\n", error.c_str());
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
    if (apvStressCycle && !scene.apvVolumes.empty()) {
        scene.apvVolumes.front().cellResident.assign(apvStressCells, 1);
    }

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
    if (apvSky) {
        const std::filesystem::path skyPath = prepareApvSkyEnvironment();
        if (!renderer.setSky(skyPath.string(), 4.0f, 0.0f)) {
            std::fprintf(stderr, "APV sky environment initialization failed\n");
            renderer.shutdown(device.resources());
            device.shutdown();
            window.shutdown();
            return 1;
        }
    }
    if (lightmapResidencyTest || lightmapResidencyRestoreTest ||
        lightmapResidencySwitchTest || lightmapResidencyRetentionExpiryTest ||
        lightmapResidencyReorderTest || lightmapTextureCacheTest ||
        lightmapTextureCacheEvictionTest || lightmapTextureCacheShrinkTest) {
        renderer.setLightmapResidentSetBudget(lightmapResidencyBudget);
    }
    const bool legacyLightmapCacheDisabled =
        lightmapCacheTest || lightmapUpdateTest || lightmapPackFallbackTest ||
        lightmapAliasTest || lightmapAliasBudgetTest || lightmapAliasUpdateTest ||
        lightmapAliasUpdateAllTest || lightmapResidencySwitchTest ||
        lightmapResidencyRetentionExpiryTest || lightmapResidencyReorderTest ||
        lightmapAtlasTest;
    if (lightmapTextureCacheBudgetSpecified) {
        renderer.setLightmapTextureCacheBudget(lightmapTextureCacheBudget);
    } else if (legacyLightmapCacheDisabled) {
        renderer.setLightmapTextureCacheBudget(0);
    }
    const bool legacyLightmapPathTest =
        lightmapCacheTest || lightmapUpdateTest || lightmapPackFallbackTest ||
        lightmapAliasTest || lightmapAliasBudgetTest || lightmapAliasUpdateTest ||
        lightmapAliasUpdateAllTest || lightmapResidencyTest ||
        lightmapResidencyRestoreTest || lightmapResidencyFitTest ||
        lightmapResidencySwitchTest || lightmapResidencyRetentionExpiryTest ||
        lightmapResidencyReorderTest || lightmapTextureCacheTest ||
        lightmapTextureCacheEvictionTest || lightmapTextureCacheShrinkTest ||
        lightmapSetCount > 3u || streamLightmap;
    if (legacyLightmapPathTest && !lightmapAtlasSpecified && !lightmapAtlasTest) {
        renderer.setLightmapAtlasEnabled(false);
    }
    if (lightmapAtlasSpecified) {
        renderer.setLightmapAtlasEnabled(lightmapAtlas);
    }
    if (lightmapAtlasCacheEvictTest) {
        renderer.setLightmapAtlasCacheBudget(1);
    }
    renderer.setLightmapAtlasAsyncUploadEnabled(lightmapAtlasAsync);
    renderer.setLightmapResidentUploadBudget(lightmapResidentUploadBudget);
    renderer.setLightmapResidentUploadByteBudget(lightmapResidentUploadByteBudget);
    renderer.setLightmapResidentByteBudget(lightmapResidentByteBudget);
    renderer.setLightmapResidentRetentionFrames(lightmapResidentRetentionFrames);
    hbg::render::FrameSettings frameSettings =
        hbg::render::FrameSettings::defaults(hbg::render::FrameSettingsRenderType::Camera);
    frameSettings.setLitShaderMode(deferred ? hbg::render::LitShaderMode::Deferred
                                            : hbg::render::LitShaderMode::Forward);
    hbg::render::PipelineSettings pipelineSettings = hbg::render::PipelineSettings::defaults();
    if (deferred) {
        pipelineSettings.supportedLitShaderMode = hbg::render::SupportedLitShaderMode::Both;
    }
    if (apvPerPixel) {
        pipelineSettings.supportProbeVolume = true;
        pipelineSettings.probeVolumeMaxBricks = apvMaxBricks;
        pipelineSettings.probeVolumeMaxPoolBytes = apvMaxPoolBytes;
        frameSettings.setEnabled(hbg::render::FrameSettingsField::AdaptiveProbeVolume, true);
    }
    pipelineSettings.probeVolumeNormalBias = apvNormalBias;
    pipelineSettings.probeVolumeViewBias = apvViewBias;
    pipelineSettings.probeVolumeScaleBiasWithMinProbeDistance = apvBiasScale;
    pipelineSettings.probeVolumeSkyShadingDirection = apvSkyDirection;
    pipelineSettings.probeVolumeBrickBlend = !apvNoBrickBlend;
    if (gpuShadow) {
        pipelineSettings.supportGpuShadowCulling = true;
        pipelineSettings.supportGpuShadowIndirect = true;
    }
    if (contactShadows) {
        pipelineSettings.supportContactShadows = true;
        frameSettings.setEnabled(hbg::render::FrameSettingsField::ContactShadows, true);
    }
    if (motion) {
        frameSettings.setEnabled(hbg::render::FrameSettingsField::MotionVectors, true);
        frameSettings.setEnabled(hbg::render::FrameSettingsField::ObjectMotionVectors, true);
    }
    renderer.setSettings(pipelineSettings, frameSettings);
    renderer.setSkinComputeEnabled(skinCompute);
    renderer.setPickInstancingEnabled(pickInstancing);
    renderer.setShadowsEnabled(shadows);
    if (contactShadows) {
        hbg::render::ShadowSettings shadowSettings;
        shadowSettings.contactShadows.enabled = true;
        renderer.setShadowSettings(shadowSettings);
    }
    hbg::render::DebugDisplayMode debugMode =
        hiZView ? hbg::render::DebugDisplayMode::HiZ
                : (motion ? hbg::render::DebugDisplayMode::MotionVectors
                          : hbg::render::DebugDisplayMode::None);
    if (apvDebugView == 0) {
        debugMode = hbg::render::DebugDisplayMode::ApvBrickLevel;
    } else if (apvDebugView == 1) {
        debugMode = hbg::render::DebugDisplayMode::ApvProbeValidity;
    } else if (apvDebugView == 2) {
        debugMode = hbg::render::DebugDisplayMode::ApvSkyOcclusion;
    }
    renderer.setDebugDisplayMode(debugMode);

    std::unique_ptr<hbg::DebugUI> debugUi;
    if (statsUi) {
        debugUi = std::make_unique<hbg::DebugUI>();
        if (!debugUi->init(device.resources(), renderer.shaderLibrary())) {
            std::fprintf(stderr, "debug ui initialization failed\n");
            debugUi.reset();
        } else {
            debugUi->settings().hiZOcclusion = hiZ;
        }
    }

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

    hbg::ecs_render::CullingStats lastCullingStats;
    const auto buildStats = [&](const hbg::render::ForwardRenderer::FrameDiagnostics& diagnostics) {
        hbg::ecs_debug::StatsInput input;
        input.culling = lastCullingStats;
        if (ecsBatches) {
            input.batches = ecsBatches->stats();
        }
        if (ecsStore) {
            input.store = ecsStore->stats();
        }
        if (ecsBuilder) {
            input.upload = ecsBuilder->uploads().stats();
        }
        input.renderedInstanceCount = diagnostics.opaqueInstances + diagnostics.ecsTransparentItems;
        input.visibleInstances = input.renderedInstanceCount;
        input.culledInstances =
            input.batches.liveInstances > input.renderedInstanceCount
                ? input.batches.liveInstances - input.renderedInstanceCount
                : 0;
        input.occludedInstances = diagnostics.ecsOcclusionOccluded;
        input.drawCommandCount = diagnostics.ecsDrawCommands;
        input.drawRangeCount = diagnostics.ecsDrawRanges;
        input.viewCount = diagnostics.ecsDrawSource ? 1u : 0u;
        input.cullingMs = lastCullingStats.cullMs;
        return hbg::ecs_debug::computeRenderStats(input);
    };

    if (mode == "ecs") {
        ecsStore = std::make_unique<hbg::ecs_render::InstanceStore>();
        hbg::ecs_render::InstanceStoreConfig storeConfig;
        const hbg::gfx::VertexLayout instanceLayout = makeInstanceLayout(materialProperties);
        const std::uint64_t instanceBytes =
            static_cast<std::uint64_t>(instanceCount) * instanceLayout.stride();
        storeConfig.allocatorBytes = std::max(16ull << 20, instanceBytes * 4ull);
        storeConfig.initialBufferBytes = std::max(64ull << 10, instanceBytes);
        storeConfig.maxBufferBytes = std::max(8ull << 20, instanceBytes * 4ull);
        storeConfig.copyChunkBytes = 16ull << 10;
        storeConfig.name = "ecs.smoke.instanceStore";
        if (!ecsStore->initialize(&device.resources(), instanceLayout, storeConfig)) {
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
            *ecsBatches, *ecsStore, archetype,
            staticCount > 0 || streamTest > 0 ? 1000u : 1024u);
        if (backend == bgfx::RendererType::Vulkan && materialProperties) {
            ecsBuilder->setPreferPropertyTexture(true);
        }
        if (ecsProperties != nullptr) {
            ecsBuilder->setMaterialPropertySource(world.registry(), *ecsProperties,
                                                  *ecsArchetypes);
        }
        ecsSource = std::make_unique<hbg::ecs_render::EcsBatchDrawSource>(
            *ecsBatches, *ecsStore, renderWorld, bridge, scene, ecsBuilder.get(), &assets);
        const auto batchBegin = std::chrono::steady_clock::now();
        const bool built = ecsBuilder->rebuild(renderWorld, &error);
        batchMs = milliseconds(batchBegin, std::chrono::steady_clock::now());
        if (!built) {
            std::fprintf(stderr, "ecs batch build failed: %s\n", error.c_str());
            renderer.setDrawSource(nullptr);
            ecsSource.reset();
            ecsBuilder.reset();
            ecsBatches.reset();
            ecsAllocator.reset();
            ecsStore->shutdown();
            renderer.shutdown(device.resources());
            device.shutdown();
            window.shutdown();
            return 1;
        }

        const auto sourceBegin = std::chrono::steady_clock::now();
        ecsSource->rebuild();
        ecsSource->setCommandPathEnabled(commandPath);
        ecsSource->setCpuSkinningEnabled(skinCpu);
        ecsSource->setDeformedBoundsEnabled(skinBounds || (skinGpuBounds && skinCpu));
        renderer.setGpuDeformedBoundsEnabled(skinGpuBounds && !skinCpu);
        sourceMs = milliseconds(sourceBegin, std::chrono::steady_clock::now());
        renderer.setDrawSource(ecsSource.get());
        if (pickIncludeSlot != UINT32_MAX) {
            const std::array<std::uint32_t, 1> slots{pickIncludeSlot};
            ecsSource->setPickIncludeSlots(slots);
        }
        if (pickExcludeSlot != UINT32_MAX) {
            const std::array<std::uint32_t, 1> slots{pickExcludeSlot};
            ecsSource->setPickExcludeSlots(slots);
        }
        if (pickIncludeEntityEmpty) {
            const std::array<std::uint32_t, 0> entities{};
            ecsSource->setPickIncludeEntities(entities);
        } else if (pickIncludeEntity != UINT32_MAX) {
            const std::array<std::uint32_t, 1> entities{pickIncludeEntity};
            ecsSource->setPickIncludeEntities(entities);
        }
        if (pickExcludeEntity != UINT32_MAX) {
            const std::array<std::uint32_t, 1> entities{pickExcludeEntity};
            ecsSource->setPickExcludeEntities(entities);
        }
        renderer.setEcsOcclusionEnabled(hiZ);



        if (cullBench) {
            hbg::render::ViewState cullViewState;
            cullViewState.update(templateScene.cameras.front(), width, height, 1.0f, false,
                                 false);
            const hbg::render::Camera& camera = templateScene.cameras.front();
            const hbg::Vec3 cameraPosition(camera.world.values[12], camera.world.values[13],
                                           camera.world.values[14]);
            const hbg::Vec3 viewDirection = hbg::normalize(
                hbg::transformDirection(camera.world, hbg::Vec3(0.0f, 0.0f, -1.0f)));
            const std::array<hbg::Vec4, 6> basePlanes =
                cullViewState.constants().frustumPlanes;
            const float shadowDistance = camera.farClip;

            hbg::ecs_render::CullingView cullingView;
            cullingView.type = hbg::ecs_render::CullingViewType::Light;
            cullingView.cameraPosition = cameraPosition;
            float previousFar = camera.nearClip;
            for (std::uint32_t splitIndex = 0; splitIndex < 4; ++splitIndex) {
                const float fraction = static_cast<float>(splitIndex + 1) * 0.25f;
                const float farPlane =
                    camera.nearClip + (shadowDistance - camera.nearClip) * fraction;
                hbg::ecs_render::CullingSplit split;
                split.mask = static_cast<std::uint8_t>(1u << splitIndex);
                split.cullingPlanes.reserve(6);
                split.cullingPlanes.push_back(basePlanes[0]);
                split.cullingPlanes.push_back(basePlanes[1]);
                split.cullingPlanes.push_back(basePlanes[2]);
                split.cullingPlanes.push_back(basePlanes[3]);
                split.cullingPlanes.push_back(hbg::Vec4(
                    viewDirection.x, viewDirection.y, viewDirection.z,
                    -hbg::dot(viewDirection, cameraPosition) - previousFar));
                split.cullingPlanes.push_back(hbg::Vec4(
                    -viewDirection.x, -viewDirection.y, -viewDirection.z,
                    hbg::dot(viewDirection, cameraPosition) + farPlane));
                cullingView.splits.push_back(std::move(split));
                previousFar = farPlane;
            }

            const hbg::ecs_render::CullingSplits cullingSplits(cullingView);
            const hbg::ecs_render::LODParams lodParams = hbg::ecs_render::calculateLODParams(
                camera.yfov * (180.0f / 3.14159265358979323846f), 1.0f,
                camera.projection == hbg::render::Camera::Projection::Orthographic,
                camera.ymag, cameraPosition);
            hbg::ecs_render::CullingPipeline cullingPipeline;
            hbg::ecs_render::CullingOptions cullingOptions;
            cullingOptions.workerCount = cullThreads;
            hbg::ecs_render::ViewVisibility visibility;
            hbg::ecs_render::CullingStats cullingStats;
            hbg::ecs_render::DrawCommandOutput drawCommands;
            double cullTotalMs = 0.0;
            double commandTotalMs = 0.0;
            constexpr std::uint32_t kCullIterations = 4;
            for (std::uint32_t iteration = 0; iteration < kCullIterations; ++iteration) {
                cullingPipeline.cull(renderWorld, *ecsBatches, cullingSplits, cullingView,
                                     lodParams, visibility, &cullingStats, cullingOptions);
                const auto commandBegin = std::chrono::steady_clock::now();
                drawCommands = hbg::ecs_render::generateDrawCommands(visibility, *ecsBatches,
                                                                     renderWorld);
                commandTotalMs +=
                    milliseconds(commandBegin, std::chrono::steady_clock::now());
                cullTotalMs += cullingStats.cullMs;
            }
            lastCullingStats = cullingStats;
            std::printf("cull-bench instances=%u splits=%llu visible=%llu batches=%llu "
                        "batch_in=%llu partial=%llu out=%llu instance_tests=%llu "
                        "workers=%u cull_ms=%.3f command_ms=%.3f draw_commands=%zu "
                        "ranges=%zu visible_instances=%u\n",
                        instanceCount,
                        static_cast<unsigned long long>(cullingSplits.splitCount()),
                        static_cast<unsigned long long>(visibility.visibleCount()),
                        static_cast<unsigned long long>(cullingStats.batches),
                        static_cast<unsigned long long>(cullingStats.batchesBatchIn),
                        static_cast<unsigned long long>(cullingStats.batchesPartial),
                        static_cast<unsigned long long>(cullingStats.batchesOut),
                        static_cast<unsigned long long>(cullingStats.instancesTested),
                        cullingStats.workers, cullTotalMs / kCullIterations, commandTotalMs / kCullIterations,
                        drawCommands.drawCommands.size(), drawCommands.drawRanges.size(),
                        drawCommands.visibleInstanceCount());
        }

        if (dynamic > 0 || staticCount > 0 || streamTest > 0 || materialEditor ||
            materialOverridesRuntime || materialOverridesClear || debugUi ||
            lightmapResidencySwitchTest || lightmapResidencyRetentionExpiryTest ||
lightmapResidencyReorderTest || lightmapTextureCacheTest ||
            lightmapTextureCacheEvictionTest || lightmapTextureCacheShrinkTest) {
            ecsDirty = std::make_unique<hbg::ecs_render::DirtyTracker>();
            ecsDirty->reserve(renderWorld.slotCount());
            if (dynamic > 0 || streamTest > 0 || materialEditor || debugUi) {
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
    std::string statsText;
    hbg::WindowInput windowInput;
    bool pickMouseDown = false;
    bool pickArgSent = false;
    bool multiViewReported = false;
    std::uint64_t lastPickSequence = 0;
    std::uint32_t selectedSlot = UINT32_MAX;

    const auto applySelection = [&](const std::uint32_t slot) {
        selectedSlot = slot;
        renderer.setSelectedPickSlot(slot);
        if (debugUi) {
            debugUi->setEntityInspectorText(describeEntity(world, renderWorld, slot));
        }
        if (slot == UINT32_MAX) {
            std::printf("selection: none\n");
        } else {
            const entt::entity entity =
                slot < renderWorld.slotCount() ? renderWorld.entity(slot) : entt::null;
            std::printf("selection: slot=%u entity=%u\n", slot,
                        static_cast<std::uint32_t>(entity));
        }
    };
    if (selectSlot != UINT32_MAX) {
        applySelection(selectSlot);
    }

    std::string materialEditorStatus = "ready";
    std::string inspectorStatus = "ready";
    hbg::ecs_asset::MaterialOverrideHistory materialHistory;
    char customPropertyName[96]{};
    std::string materialEditorPath = materialOverridesOutPath.empty()
                                         ? materialOverridesPath
                                         : materialOverridesOutPath;
    if (materialEditorPath.empty()) {
        materialEditorPath = "material_overrides.json";
    }
    char materialEditorPathBuffer[260]{};
    std::snprintf(materialEditorPathBuffer, sizeof(materialEditorPathBuffer), "%s",
                  materialEditorPath.c_str());
    int materialEditorSelection = 0;
    const auto makeOverrideName = [&]() {
        for (std::size_t suffix = materialOverrides.size();; ++suffix) {
            std::string name = "Custom" + std::to_string(suffix);
            const bool used =
                std::any_of(materialOverrides.begin(), materialOverrides.end(),
                            [&name](const hbg::ecs_asset::MaterialOverride& overrideEntry) {
                                return overrideEntry.name == name;
                            });
            if (!used) {
                return name;
            }
        }
    };
    const auto markMaterialEntity = [&](const entt::entity entity) {
        if (ecsDirty == nullptr) {
            return;
        }
        const std::uint32_t slot = renderWorld.find(entity);
        if (slot != hbg::ecs_render::RenderWorld::kInvalidSlot) {
            ecsDirty->mark(slot, hbg::ecs_render::DirtyFlags::Property |
                                      hbg::ecs_render::DirtyFlags::Structural);
        }
    };
    const auto updateMaterialBatches = [&]() -> bool {
        if (ecsBuilder == nullptr || ecsSource == nullptr || ecsDirty == nullptr) {
            materialEditorStatus = "material update requires ECS dirty tracking";
            return false;
        }
        error.clear();
        hbg::ecs_render::extractDirty(world.registry(), renderWorld, *ecsDirty);
        if (!ecsBuilder->update(renderWorld, *ecsDirty, &error)) {
            materialEditorStatus = "material batch update failed: " + error;
            return false;
        }
        ecsSource->rebuild();
        ecsDirty->endFrame();
        return true;
    };
    const auto selectedEntity = [&]() -> entt::entity {
        if (selectedSlot >= renderWorld.slotCount() || !renderWorld.validSlot(selectedSlot)) {
            return entt::null;
        }
        return renderWorld.entity(selectedSlot);
    };
    if (materialOverridesRuntime && !materialOverrides.empty()) {
        std::size_t overrideIndex = 0;
        for (const entt::entity entity : world.registry().view<hbg::ecs::LocalToWorld>()) {
            const hbg::ecs_asset::MaterialOverride& materialOverride =
                materialOverrides[overrideIndex % materialOverrides.size()];
            bool applied = false;
            if (ecsProperties != nullptr) {
                hbg::ecs_asset::clearMaterialOverrideProperties(world, entity,
                                                                 *ecsProperties);
                applied = hbg::ecs_asset::applyMaterialOverride(
                    world, entity, materialOverride, *ecsProperties, &error);
            } else {
                hbg::ecs_asset::clearMaterialOverrideProperties(world, entity);
                applied = hbg::ecs_asset::applyMaterialOverride(
                    world, entity, materialOverride, &error);
            }
            if (!applied) {
                std::fprintf(stderr, "runtime material override apply failed: %s\n",
                             error.c_str());
                return 1;
            }
            markMaterialEntity(entity);
            ++overrideIndex;
        }
        if (!updateMaterialBatches()) {
            std::fprintf(stderr, "runtime material override update failed: %s\n",
                         materialEditorStatus.c_str());
            return 1;
        }
        HBG_LOGI("reapplied {} material overrides after initial extraction",
                 materialOverrides.size());
    }
    if (materialOverridesClear) {
        std::size_t clearedEntities = 0;
        for (const entt::entity entity :
             world.registry().view<hbg::ecs::LocalToWorld, hbg::ecs::MaterialMeshInfo>()) {
            if (ecsProperties != nullptr) {
                hbg::ecs_asset::clearMaterialOverrideProperties(
                    world, entity, *ecsProperties);
            } else {
                hbg::ecs_asset::clearMaterialOverrideProperties(world, entity);
            }
            markMaterialEntity(entity);
            ++clearedEntities;
        }
        if (!updateMaterialBatches()) {
            std::fprintf(stderr, "material override clear update failed: %s\n",
                         materialEditorStatus.c_str());
            return 1;
        }
        HBG_LOGI("cleared material overrides from {} entities", clearedEntities);
    }

    if (debugUi && materialEditor) {
        debugUi->setEditorPanel([&]() {
            if (!ImGui::Begin("Material Overrides", nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::End();
                return;
            }
            ImGui::TextDisabled("EG MaterialOverrideAssetEditor equivalent");
            if (ecsProperties == nullptr) {
                ImGui::TextUnformatted("Material property registry is disabled.");
                ImGui::TextWrapped("%s", materialEditorStatus.c_str());
                ImGui::End();
                return;
            }

            const auto findProperty =
                [](hbg::ecs_asset::MaterialOverride& overrideEntry,
                   const std::string_view name) -> hbg::ecs_asset::MaterialPropertyOverride* {
                for (hbg::ecs_asset::MaterialPropertyOverride& property :
                     overrideEntry.properties) {
                    if (std::string_view(property.name) == name) {
                        return &property;
                    }
                }
                return nullptr;
            };
            const auto removeProperty =
                [&](hbg::ecs_asset::MaterialOverride& overrideEntry,
                    const std::string_view name) {
                std::erase_if(overrideEntry.properties,
                              [name](const hbg::ecs_asset::MaterialPropertyOverride& property) {
                                  return std::string_view(property.name) == name;
                              });
            };
            const auto addProperty =
                [&](hbg::ecs_asset::MaterialOverride& overrideEntry,
                    const std::string_view name, const hbg::Vec4 value,
                    const std::uint8_t components) {
                hbg::ecs_asset::MaterialPropertyOverride property;
                property.name = std::string(name);
                property.value = value;
                property.componentCount = components;
                overrideEntry.properties.push_back(std::move(property));
            };
            const auto defaultValueFor = [&](const std::string_view name,
                                             const std::uint32_t components) {
                hbg::Vec4 value{};
                const entt::entity entity = selectedEntity();
                const hbg::ecs_render::MaterialPropertyType* type =
                    ecsProperties->findByName(name);
                if (entity != entt::null && type != nullptr && type->gpuSize <= 16 &&
                    type->cpuSize <= 16 && type->cpuSize % sizeof(float) == 0) {
                    std::array<std::byte, 16> bytes{};
                    if (ecsProperties->copyProperty(*type, world.registry(), entity,
                                                    bytes.data(), bytes.size())) {
                        std::memcpy(&value, bytes.data(),
                                    std::min<std::size_t>(type->cpuSize, sizeof(value)));
                        return value;
                    }
                }
                if (name == "_BaseColor") {
                    value = hbg::Vec4(1.0f, 1.0f, 1.0f, 1.0f);
                } else if (name == "_EmissiveColor") {
                    value = hbg::Vec4(0.0f, 0.0f, 0.0f, 0.0f);
                } else if (name == "_AlphaCutoff" || name == "_Smoothness") {
                    value = hbg::Vec4(0.5f, 0.0f, 0.0f, 0.0f);
                } else if (name == "_Metallic") {
                    value = hbg::Vec4(0.0f, 0.0f, 0.0f, 0.0f);
                }
                if (components == 0) {
                    value = hbg::Vec4{};
                }
                return value;
            };
            const auto drawValueWidget =
                [&](const std::string_view name, const std::uint32_t components,
                    hbg::ecs_asset::MaterialPropertyOverride& property) -> bool {
                if (components == 4) {
                    if (name == "_BaseColor") {
                        return ImGui::ColorEdit4("##value", &property.value.x);
                    }
                    return ImGui::DragFloat4("##value", &property.value.x, 0.01f);
                }
                if (components == 3) {
                    if (name == "_EmissiveColor") {
                        return ImGui::ColorEdit3("##value", &property.value.x);
                    }
                    return ImGui::DragFloat3("##value", &property.value.x, 0.01f);
                }
                if (components == 2) {
                    return ImGui::DragFloat2("##value", &property.value.x, 0.01f);
                }
                if (name == "_AlphaCutoff" || name == "_Metallic" ||
                    name == "_Smoothness") {
                    return ImGui::SliderFloat("##value", &property.value.x, 0.0f, 1.0f,
                                              "%.3f");
                }
                return ImGui::DragFloat("##value", &property.value.x, 0.01f);
            };

            if (materialOverrides.empty()) {
                ImGui::TextUnformatted("No material overrides loaded.");
                if (ImGui::Button("Add Override")) {
                    const auto snapshot = materialOverrides;
                    hbg::ecs_asset::MaterialOverride custom;
                    custom.name = "Custom";
                    custom.baseMaterial = materialName;
                    custom.properties = {
                        {"_BaseColor", hbg::Vec4(1.0f, 1.0f, 1.0f, 1.0f), 4},
                        {"_Metallic", hbg::Vec4(0.0f, 0.0f, 0.0f, 0.0f), 1},
                        {"_Smoothness", hbg::Vec4(0.5f, 0.0f, 0.0f, 0.0f), 1},
                    };
                    materialOverrides.push_back(std::move(custom));
                    materialEditorSelection = 0;
                    materialHistory.commit(snapshot, 0);
                    materialEditorStatus = "added override";
                }
            } else {
                if (materialEditorSelection < 0 ||
                    static_cast<std::size_t>(materialEditorSelection) >=
                        materialOverrides.size()) {
                    materialEditorSelection = 0;
                }
                if (ImGui::Button("Add Override")) {
                    const auto snapshot = materialOverrides;
                    hbg::ecs_asset::MaterialOverride custom;
                    custom.name = makeOverrideName();
                    custom.baseMaterial = materialName;
                    materialOverrides.push_back(std::move(custom));
                    materialEditorSelection =
                        static_cast<int>(materialOverrides.size()) - 1;
                    materialHistory.commit(snapshot, 0);
                    materialEditorStatus = "added override";
                }
                ImGui::SameLine();
                if (ImGui::Button("Remove Override")) {
                    const auto snapshot = materialOverrides;
                    materialOverrides.erase(materialOverrides.begin() +
                                            materialEditorSelection);
                    materialEditorSelection =
                        std::max(0, std::min(materialEditorSelection,
                                             static_cast<int>(materialOverrides.size()) - 1));
                    materialHistory.commit(snapshot, 0);
                    materialEditorStatus = "removed override";
                }
                if (materialOverrides.empty()) {
                    ImGui::TextUnformatted("No material overrides loaded.");
                } else {
                    const char* selectedName = materialOverrides[static_cast<std::size_t>(
                                                                   materialEditorSelection)]
                                                   .name.c_str();
                    if (ImGui::BeginCombo("Override", selectedName)) {
                        for (std::size_t index = 0; index < materialOverrides.size(); ++index) {
                            const bool selected =
                                static_cast<int>(index) == materialEditorSelection;
                            if (ImGui::Selectable(materialOverrides[index].name.c_str(),
                                                  selected)) {
                                materialEditorSelection = static_cast<int>(index);
                            }
                        }
                        ImGui::EndCombo();
                    }
                    hbg::ecs_asset::MaterialOverride& materialOverride =
                        materialOverrides[static_cast<std::size_t>(materialEditorSelection)];
                    ImGui::Text("name: %s", materialOverride.name.c_str());
                    ImGui::Text("baseMaterial: %s", materialOverride.baseMaterial.c_str());
                    ImGui::Separator();

                    for (const hbg::ecs_render::MaterialPropertyType& type :
                         ecsProperties->properties()) {
                        if (!type.overrideable || type.cpuSize == 0 ||
                            type.cpuSize % sizeof(float) != 0 || type.gpuSize > 16) {
                            continue;
                        }
                        const std::uint32_t components =
                            static_cast<std::uint32_t>(type.cpuSize / sizeof(float));
                        const std::string propertyName(ecsProperties->name(type));
                        if (components == 0 || components > 4 || propertyName.empty()) {
                            continue;
                        }
                        ImGui::PushID(propertyName.c_str());
                        bool enabled = findProperty(materialOverride, propertyName) != nullptr;
                        if (ImGui::Checkbox(propertyName.c_str(), &enabled)) {
                            const auto snapshot = materialOverrides;
                            if (enabled) {
                                addProperty(materialOverride, propertyName,
                                            defaultValueFor(propertyName, components),
                                            static_cast<std::uint8_t>(components));
                            } else {
                                removeProperty(materialOverride, propertyName);
                            }
                            materialHistory.commit(snapshot,
                                                   static_cast<std::size_t>(
                                                       materialEditorSelection));
                            materialEditorStatus = "property edited; press Apply";
                        }
                        hbg::ecs_asset::MaterialPropertyOverride* property =
                            findProperty(materialOverride, propertyName);
                        if (property != nullptr) {
                            const auto snapshot = materialOverrides;
                            if (drawValueWidget(propertyName, components, *property)) {
                                property->componentCount =
                                    static_cast<std::uint8_t>(components);
                                materialHistory.commit(
                                    snapshot,
                                    static_cast<std::size_t>(materialEditorSelection));
                                materialEditorStatus = "edited; press Apply";
                            }
                        }
                        ImGui::PopID();
                    }

                    ImGui::Separator();
                    ImGui::InputText("Named property", customPropertyName,
                                     sizeof(customPropertyName));
                    ImGui::SameLine();
                    if (ImGui::Button("Add Named Property")) {
                        const std::string nameText(customPropertyName);
                        const hbg::ecs_render::MaterialPropertyType* type =
                            ecsProperties->findByName(nameText);
                        if (type == nullptr) {
                            materialEditorStatus =
                                "unregistered property '" + nameText + "'";
                        } else if (!type->overrideable) {
                            materialEditorStatus =
                                "property '" + nameText + "' is not editable";
                        } else if (findProperty(materialOverride, nameText) != nullptr) {
                            materialEditorStatus =
                                "property '" + nameText + "' already exists";
                        } else if (type->cpuSize == 0 ||
                                   type->cpuSize % sizeof(float) != 0 ||
                                   type->cpuSize / sizeof(float) > 4 ||
                                   type->gpuSize > 16) {
                            materialEditorStatus =
                                "property '" + nameText + "' has unsupported size";
                        } else {
                            const auto snapshot = materialOverrides;
                            const auto components = static_cast<std::uint32_t>(
                                type->cpuSize / sizeof(float));
                            addProperty(materialOverride, nameText,
                                        defaultValueFor(nameText, components),
                                        static_cast<std::uint8_t>(components));
                            materialHistory.commit(
                                snapshot,
                                static_cast<std::size_t>(materialEditorSelection));
                            materialEditorStatus = "added property '" + nameText + "'";
                        }
                        customPropertyName[0] = '\0';
                    }

                    ImGui::Separator();
                    const entt::entity entity = selectedEntity();
                    const auto validateEntry = [&](std::string& validationError) {
                        return hbg::ecs_asset::validateMaterialOverrides(
                            std::span<const hbg::ecs_asset::MaterialOverride>(
                                &materialOverride, 1),
                            assets, *ecsProperties, &validationError);
                    };
                    ImGui::BeginDisabled(entity == entt::null);
                    if (ImGui::Button("Apply to Selected") && entity != entt::null) {
                        std::string validationError;
                        if (!validateEntry(validationError)) {
                            materialEditorStatus = "invalid: " + validationError;
                        } else if (!hbg::ecs_asset::applyMaterialOverride(
                                       world, entity, materialOverride, *ecsProperties,
                                       &error)) {
                            materialEditorStatus = "apply failed: " + error;
                        } else {
                            markMaterialEntity(entity);
                            materialEditorStatus = updateMaterialBatches()
                                                       ? "applied to selected slot"
                                                       : materialEditorStatus;
                        }
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Clear Selected") && entity != entt::null) {
                        hbg::ecs_asset::clearMaterialOverrideProperties(
                            world, entity, *ecsProperties);
                        markMaterialEntity(entity);
                        materialEditorStatus = updateMaterialBatches()
                                                   ? "cleared selected slot"
                                                   : materialEditorStatus;
                    }
                    ImGui::EndDisabled();
                    if (selectedSlot == UINT32_MAX) {
                        ImGui::SameLine();
                        ImGui::TextDisabled("select an entity");
                    }
                    if (ImGui::Button("Apply to All")) {
                        std::string validationError;
                        if (!validateEntry(validationError)) {
                            materialEditorStatus = "invalid: " + validationError;
                        } else {
                            bool applied = true;
                            for (const entt::entity target :
                                 world.registry()
                                     .view<hbg::ecs::LocalToWorld,
                                           hbg::ecs::MaterialMeshInfo>()) {
                                if (!hbg::ecs_asset::applyMaterialOverride(
                                        world, target, materialOverride, *ecsProperties,
                                        &error)) {
                                    materialEditorStatus = "apply failed: " + error;
                                    applied = false;
                                    break;
                                }
                                markMaterialEntity(target);
                            }
                            if (applied) {
                                materialEditorStatus = updateMaterialBatches()
                                                           ? "applied to all entities"
                                                           : materialEditorStatus;
                            }
                        }
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Clear All")) {
                        for (const entt::entity target :
                             world.registry()
                                 .view<hbg::ecs::LocalToWorld,
                                       hbg::ecs::MaterialMeshInfo>()) {
                            hbg::ecs_asset::clearMaterialOverrideProperties(
                                world, target, *ecsProperties);
                            markMaterialEntity(target);
                        }
                        materialEditorStatus = updateMaterialBatches()
                                                   ? "cleared all entities"
                                                   : materialEditorStatus;
                    }
                }
            }

            ImGui::Separator();
            ImGui::BeginDisabled(!materialHistory.canUndo());
            if (ImGui::Button("Undo")) {
                std::size_t selection = static_cast<std::size_t>(materialEditorSelection);
                if (materialHistory.undo(materialOverrides, selection)) {
                    materialEditorSelection = static_cast<int>(selection);
                    materialEditorStatus = "undo";
                }
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!materialHistory.canRedo());
            if (ImGui::Button("Redo")) {
                std::size_t selection = static_cast<std::size_t>(materialEditorSelection);
                if (materialHistory.redo(materialOverrides, selection)) {
                    materialEditorSelection = static_cast<int>(selection);
                    materialEditorStatus = "redo";
                }
            }
            ImGui::EndDisabled();
            if (materialOverrides.empty()) {
                materialEditorSelection = 0;
            } else if (materialEditorSelection < 0 ||
                       static_cast<std::size_t>(materialEditorSelection) >=
                           materialOverrides.size()) {
                materialEditorSelection = 0;
            }

            ImGui::Separator();
            ImGui::InputText("JSON path", materialEditorPathBuffer,
                             sizeof(materialEditorPathBuffer));
            if (ImGui::Button("Save JSON")) {
                materialEditorPath = materialEditorPathBuffer;
                std::string saveError;
                std::string validationError;
                if (!hbg::ecs_asset::validateMaterialOverrides(
                        materialOverrides, assets, *ecsProperties, &validationError)) {
                    materialEditorStatus = "save blocked: " + validationError;
                } else {
                    materialEditorStatus =
                        hbg::ecs_asset::saveMaterialOverrides(
                            materialEditorPath, materialOverrides, &saveError)
                            ? "saved " + materialEditorPath
                            : "save failed: " + saveError;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Reload JSON")) {
                materialEditorPath = materialEditorPathBuffer;
                std::vector<hbg::ecs_asset::MaterialOverride> loaded;
                std::string loadError;
                if (hbg::ecs_asset::loadMaterialOverrides(materialEditorPath, loaded,
                                                          &loadError) &&
                    hbg::ecs_asset::validateMaterialOverrides(
                        loaded, assets, *ecsProperties, &loadError)) {
                    materialOverrides = std::move(loaded);
                    materialEditorSelection = 0;
                    materialHistory.clear();
                    materialEditorStatus = "reloaded " + materialEditorPath;
                } else {
                    materialEditorStatus = "reload failed: " + loadError;
                }
            }
            if (ImGui::Button("Update Batches")) {
                materialEditorStatus = updateMaterialBatches()
                                           ? "batches updated"
                                           : materialEditorStatus;
            }
            ImGui::Separator();
            ImGui::TextWrapped("%s", materialEditorStatus.c_str());
            ImGui::End();
        });
    }

    if (debugUi) {
        debugUi->setInspectorPanel([&]() {
            const entt::entity entity = selectedEntity();
            if (entity == entt::null) {
                ImGui::TextDisabled("Select a renderable entity.");
                return;
            }
            entt::registry& registry = world.registry();
            ImGui::TextUnformatted("Editable components");

            if (hbg::ecs::LocalToWorld* transform =
                    registry.try_get<hbg::ecs::LocalToWorld>(entity)) {
                float position[3] = {transform->value.values[12],
                                     transform->value.values[13],
                                     transform->value.values[14]};
                if (ImGui::DragFloat3("Position", position, 0.05f)) {
                    std::string actionError;
                    if (!hbg::ecs::setEntityTranslation(
                            world, entity,
                            hbg::Vec3(position[0], position[1], position[2]),
                            &actionError)) {
                        inspectorStatus = "transform failed: " + actionError;
                    } else {
                        inspectorStatus = updateMaterialBatches()
                                              ? "transform updated"
                                              : "transform update failed";
                    }
                }
            }

            if (hbg::ecs::RenderFilterSettings* filter =
                    registry.try_get<hbg::ecs::RenderFilterSettings>(entity)) {
                hbg::ecs::RenderFilterSettings edited = *filter;
                bool filterEdited = false;
                int layer = edited.layer;
                if (ImGui::InputInt("Layer", &layer)) {
                    edited.layer = layer;
                    filterEdited = true;
                }
                const char* motionModes[] = {"Camera", "Object", "ForceNoMotion"};
                int motion = static_cast<int>(edited.motionMode);
                if (ImGui::Combo("Motion", &motion, motionModes,
                                 static_cast<int>(std::size(motionModes)))) {
                    edited.motionMode =
                        static_cast<hbg::ecs::MotionVectorGenerationMode>(motion);
                    filterEdited = true;
                }
                const char* shadowModes[] = {"Off", "On", "TwoSided", "ShadowsOnly"};
                int shadow = static_cast<int>(edited.shadowCastingMode);
                if (ImGui::Combo("Shadow", &shadow, shadowModes,
                                 static_cast<int>(std::size(shadowModes)))) {
                    edited.shadowCastingMode =
                        static_cast<hbg::ecs::ShadowCastingMode>(shadow);
                    filterEdited = true;
                }
                filterEdited |= ImGui::Checkbox("Receive shadows",
                                                &edited.receiveShadows);
                filterEdited |= ImGui::Checkbox("Static shadow caster",
                                                &edited.staticShadowCaster);
                if (filterEdited) {
                    std::string actionError;
                    if (!hbg::ecs::setEntityFilter(world, entity, edited,
                                                   &actionError)) {
                        inspectorStatus = "filter failed: " + actionError;
                    } else {
                        inspectorStatus = updateMaterialBatches()
                                              ? "filter updated"
                                              : "filter update failed";
                    }
                }
            }

            bool renderingEnabled =
                !registry.all_of<hbg::ecs::DisableRendering>(entity);
            if (ImGui::Checkbox("Rendering enabled", &renderingEnabled)) {
                std::string actionError;
                if (!hbg::ecs::setEntityRenderingEnabled(world, entity,
                                                         renderingEnabled,
                                                         &actionError)) {
                    inspectorStatus = "rendering failed: " + actionError;
                } else {
                    inspectorStatus = updateMaterialBatches()
                                          ? "rendering toggled"
                                          : "rendering update failed";
                }
            }

            if (ecsProperties != nullptr) {
                ImGui::Separator();
                ImGui::TextUnformatted("Material properties");
                const auto readValue =
                    [&](const hbg::ecs_render::MaterialPropertyType& type,
                        hbg::Vec4& value) {
                    std::array<std::byte, 16> bytes{};
                    if (!ecsProperties->copyProperty(type, registry, entity,
                                                     bytes.data(), bytes.size())) {
                        return false;
                    }
                    std::memcpy(&value, bytes.data(),
                                std::min<std::size_t>(type.cpuSize, sizeof(value)));
                    return true;
                };
                const auto writeValue =
                    [&](const hbg::ecs_render::MaterialPropertyType& type,
                        const hbg::Vec4& value) {
                    std::array<std::byte, 16> bytes{};
                    std::memcpy(bytes.data(), &value,
                                std::min<std::size_t>(type.cpuSize, sizeof(value)));
                    if (!ecsProperties->writeProperty(type, registry, entity,
                                                      bytes.data(), bytes.size())) {
                        inspectorStatus = "property write failed";
                        return false;
                    }
                    hbg::ecs_asset::trackMaterialOverrideProperty(world, entity,
                                                                  type.typeId);
                    markMaterialEntity(entity);
                    inspectorStatus = updateMaterialBatches()
                                          ? "property updated"
                                          : "property update failed";
                    return true;
                };
                bool anyPresent = false;
                for (const hbg::ecs_render::MaterialPropertyType& type :
                     ecsProperties->properties()) {
                    if (!type.overrideable || type.cpuSize == 0 ||
                        type.cpuSize % sizeof(float) != 0 || type.gpuSize > 16) {
                        continue;
                    }
                    const std::uint32_t components =
                        static_cast<std::uint32_t>(type.cpuSize / sizeof(float));
                    const std::string propertyName(ecsProperties->name(type));
                    if (components == 0 || components > 4 || propertyName.empty() ||
                        !ecsProperties->hasComponent(type, registry, entity)) {
                        continue;
                    }
                    anyPresent = true;
                    hbg::Vec4 value{};
                    if (!readValue(type, value)) {
                        continue;
                    }
                    ImGui::PushID(propertyName.c_str());
                    bool edited = false;
                    if (components == 4) {
                        edited = ImGui::DragFloat4(propertyName.c_str(), &value.x, 0.01f);
                    } else if (components == 3) {
                        edited = ImGui::DragFloat3(propertyName.c_str(), &value.x, 0.01f);
                    } else if (components == 2) {
                        edited = ImGui::DragFloat2(propertyName.c_str(), &value.x, 0.01f);
                    } else {
                        edited = ImGui::DragFloat(propertyName.c_str(), &value.x, 0.01f);
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("X")) {
                        ecsProperties->removeProperty(type, registry, entity);
                        markMaterialEntity(entity);
                        inspectorStatus = updateMaterialBatches()
                                              ? "property removed"
                                              : "property removal failed";
                    } else if (edited) {
                        writeValue(type, value);
                    }
                    ImGui::PopID();
                }
                if (!anyPresent) {
                    ImGui::TextDisabled("none");
                }
                if (ImGui::BeginCombo("Add property", "select...")) {
                    for (const hbg::ecs_render::MaterialPropertyType& type :
                         ecsProperties->properties()) {
                        if (!type.overrideable || type.cpuSize == 0 ||
                            type.cpuSize % sizeof(float) != 0 || type.gpuSize > 16) {
                            continue;
                        }
                        const std::uint32_t components = static_cast<std::uint32_t>(
                            type.cpuSize / sizeof(float));
                        const std::string propertyName(ecsProperties->name(type));
                        if (components == 0 || components > 4 || propertyName.empty() ||
                            ecsProperties->hasComponent(type, registry, entity)) {
                            continue;
                        }
                        if (ImGui::Selectable(propertyName.c_str())) {
                            hbg::Vec4 value{};
                            if (propertyName == "_BaseColor") {
                                value = hbg::Vec4(1.0f, 1.0f, 1.0f, 1.0f);
                            }
                            writeValue(type, value);
                        }
                    }
                    ImGui::EndCombo();
                }
                if (ImGui::Button("Clear override properties")) {
                    hbg::ecs_asset::clearMaterialOverrideProperties(
                        world, entity, *ecsProperties);
                    markMaterialEntity(entity);
                    inspectorStatus = updateMaterialBatches()
                                          ? "cleared override properties"
                                          : "clear failed";
                }
            } else {
                ImGui::TextDisabled("material property registry disabled");
            }
            ImGui::Separator();
            ImGui::TextWrapped("%s", inspectorStatus.c_str());
            debugUi->setEntityInspectorText(
                describeEntity(world, renderWorld, selectedSlot));
        });
    }

    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        const auto currentFrameBegin = std::chrono::steady_clock::now();
        window.sampleInput(windowInput);
        if (debugUi) {
            const hbg::render::ForwardRenderer::FrameDiagnostics diagnostics =
                renderer.frameDiagnostics();
            debugUi->setHiZStatus(
                renderer.ecsOcclusionEnabled(), diagnostics.ecsOcclusionActive,
                diagnostics.ecsOcclusionReadbackPending, diagnostics.ecsOcclusionWidth,
                diagnostics.ecsOcclusionHeight, diagnostics.ecsOcclusionTested,
                diagnostics.ecsOcclusionOccluded);
            debugUi->setProbeDebugInfo(diagnostics.probes);
            debugUi->setEcsStatsText(statsText);
            debugUi->setPickStatus(renderer.pickRequested(), renderer.pickReadbackPending(),
                                   renderer.pickResult().ready, renderer.pickResult().slot);
            debugUi->beginFrame(windowInput, width, height, 1.0 / 60.0);
        }
        if (apvStreamer) {
            std::string streamError;
            apvStreamer->poll(&streamError);
            for (std::uint32_t cell = 0; cell < 3; ++cell) {
                if (apvStreamer->cellState(apvStreamingVolume, cell) ==
                    hbg::ecs_lighting::ApvCellState::Failed) {
                    std::fprintf(stderr, "apv streaming cell %u failed\n", cell);
                    exitCode = 1;
                    break;
                }
            }
            if (exitCode != 0) {
                break;
            }
            const auto bridgeStream = [&]() {
                return bridge.setApvStreamingVolumes(
                    *apvStreamer, ++apvStreamingRevision, &error);
            };
            if (apvStreamingStage == 1 &&
                apvStreamer->cellState(apvStreamingVolume, 0) ==
                    hbg::ecs_lighting::ApvCellState::Loaded) {
                if (!bridgeStream() ||
                    !apvStreamer->requestCell(apvStreamingVolume, 1, 1, &error)) {
                    std::fprintf(stderr, "apv streaming cell 0 setup failed: %s\n",
                                 error.c_str());
                    exitCode = 1;
                    break;
                }
                apvStreamingStage = 2;
            } else if (apvStreamingStage == 2 &&
                       apvStreamer->cellState(apvStreamingVolume, 1) ==
                           hbg::ecs_lighting::ApvCellState::Loaded) {
                if (!bridgeStream() ||
                    !apvStreamer->requestCell(apvStreamingVolume, 2, 1, &error)) {
                    std::fprintf(stderr, "apv streaming cell 1 setup failed: %s\n",
                                 error.c_str());
                    exitCode = 1;
                    break;
                }
                apvStreamingStage = 3;
            } else if (apvStreamingStage == 3 &&
                       apvStreamer->cellState(apvStreamingVolume, 2) ==
                           hbg::ecs_lighting::ApvCellState::Loaded) {
                if (!bridgeStream() ||
                    !apvStreamer->releaseCell(apvStreamingVolume, 0, &error) ||
                    !bridgeStream()) {
                    std::fprintf(stderr, "apv streaming cell 2 setup failed: %s\n",
                                 error.c_str());
                    exitCode = 1;
                    break;
                }
                apvStreamingStage = 4;
            } else if (apvStreamingStage == 4 &&
                       apvStreamer->cellState(apvStreamingVolume, 0) ==
                           hbg::ecs_lighting::ApvCellState::NotLoaded) {
                if (!apvStreamer->requestCell(apvStreamingVolume, 0, 1, &error)) {
                    std::fprintf(stderr, "apv streaming cell 0 reload failed: %s\n",
                                 error.c_str());
                    exitCode = 1;
                    break;
                }
                apvStreamingStage = 5;
            } else if (apvStreamingStage == 5 &&
                       apvStreamer->cellState(apvStreamingVolume, 0) ==
                           hbg::ecs_lighting::ApvCellState::Loaded) {
                if (!bridgeStream() ||
                    !apvStreamer->releaseCell(apvStreamingVolume, 1, &error) ||
                    !bridgeStream()) {
                    std::fprintf(stderr, "apv streaming cell 0 reload failed: %s\n",
                                 error.c_str());
                    exitCode = 1;
                    break;
                }
                apvStreamingStage = 6;
            } else if (apvStreamingStage == 6 &&
                       apvStreamer->cellState(apvStreamingVolume, 1) ==
                           hbg::ecs_lighting::ApvCellState::NotLoaded) {
                if (!apvStreamer->releaseCell(apvStreamingVolume, 2, &error) ||
                    !bridgeStream()) {
                    std::fprintf(stderr, "apv streaming cell 2 release failed: %s\n",
                                 error.c_str());
                    exitCode = 1;
                    break;
                }
                apvStreamingStage = 7;
            } else if (apvStreamingStage == 7) {
                if (!apvStreamer->releaseCell(apvStreamingVolume, 0, &error) ||
                    !bridgeStream()) {
                    std::fprintf(stderr, "apv streaming empty release failed: %s\n",
                                 error.c_str());
                    exitCode = 1;
                    break;
                }
                apvStreamingStage = 8;
            } else if (apvStreamingStage == 8 &&
                       apvStreamer->cellState(apvStreamingVolume, 0) ==
                           hbg::ecs_lighting::ApvCellState::NotLoaded) {
                if (!apvStreamer->requestCell(apvStreamingVolume, 0, 1, &error)) {
                    std::fprintf(stderr, "apv streaming empty reload failed: %s\n",
                                 error.c_str());
                    exitCode = 1;
                    break;
                }
                apvStreamingStage = 9;
            } else if (apvStreamingStage == 9 &&
                       apvStreamer->cellState(apvStreamingVolume, 0) ==
                           hbg::ecs_lighting::ApvCellState::Loaded) {
                if (!bridgeStream()) {
                    std::fprintf(stderr, "apv streaming empty bridge failed: %s\n",
                                 error.c_str());
                    exitCode = 1;
                    break;
                }
                apvStreamingStage = 10;
            }
        }
        if (apvStressCycle && frame > 0) {
            if (scene.apvVolumes.empty()) {
                std::fprintf(stderr, "apv stress volume is empty\n");
                exitCode = 1;
                break;
            }
            std::vector<std::uint8_t>& resident =
                scene.apvVolumes.front().cellResident;
            resident.assign(apvStressCells, 1);
            const std::uint32_t stage = frame % 4u;
            for (std::uint32_t cell = 0; cell < apvStressCells; ++cell) {
                if (stage == 1u) {
                    resident[cell] = (cell % 2u == 0u) ? 1u : 0u;
                } else if (stage == 3u) {
                    resident[cell] = (cell % 4u == 0u) ? 1u : 0u;
                }
            }
            scene.apvRevision = ++apvStressRevision;
        }
        if (pickArgPending && !pickArgSent && frame >= 1) {
            renderer.requestPick(pickX, pickY);
            pickArgSent = true;
            pickArgPending = false;
        }
        if (pickBoxArgPending && !pickArgSent && frame >= 1) {
            renderer.requestBoxPick(pickBoxX0, pickBoxY0, pickBoxX1, pickBoxY1);
            pickArgSent = true;
            pickBoxArgPending = false;
        }
        const bool uiCapturesMouse = debugUi && debugUi->wantsMouseCapture();
        if (!uiCapturesMouse && windowInput.mouseDown[0] && !pickMouseDown &&
            !renderer.pickPending()) {
            renderer.requestPick(windowInput.mouseX / static_cast<float>(width),
                                 windowInput.mouseY / static_cast<float>(height));
        }
        pickMouseDown = windowInput.mouseDown[0];
        if (forceInstanceDataUpload) {
            hbg::ecs_debug::requestForceInstanceDataUpload();
        }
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

            if (probeUsage == hbg::ecs_lighting::ProbeUsage::Blend) {
                std::string probeUpdateError;
                hbg::ecs_lighting::updateBlendProbeEntities(world.registry(), probeSet,
                                                            &probeUpdateError);
                if (!probeUpdateError.empty()) {
                    std::fprintf(stderr, "probe update failed: %s\n",
                                 probeUpdateError.c_str());
                    exitCode = 1;
                    break;
                }
            } else if (probeUsage == hbg::ecs_lighting::ProbeUsage::ProxyVolume) {
                std::string probeUpdateError;
                hbg::ecs_lighting::updateProxyVolumeProbeEntities(
                    world.registry(), probeVolumes, &probeUpdateError);
                if (!probeUpdateError.empty()) {
                    std::fprintf(stderr, "probe volume update failed: %s\n",
                                 probeUpdateError.c_str());
                    exitCode = 1;
                    break;
                }
            } else if (probeUsage ==
                       hbg::ecs_lighting::ProbeUsage::AdaptiveProbeVolume) {
                std::string probeUpdateError;
                if (apvStreamer != nullptr) {
                    hbg::ecs_lighting::updateApvProbeEntities(
                        world.registry(), *apvStreamer, {}, nullptr,
                        &probeUpdateError);
                } else {
                    hbg::ecs_lighting::updateApvProbeEntities(
                        world.registry(), apvVolumes, &probeUpdateError);
                }
                if (!probeUpdateError.empty()) {
                    std::fprintf(stderr, "APV update failed: %s\n",
                                 probeUpdateError.c_str());
                    exitCode = 1;
                    break;
                }
            }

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

        if (streamTest > 0 && frame == 1u && streamer != nullptr) {
            if (ecsBuilder == nullptr || ecsSource == nullptr || ecsDirty == nullptr) {
                std::fprintf(stderr, "stream switch requires ECS dirty tracking\n");
                exitCode = 1;
                break;
            }
            std::string streamError;
            if (streamLightmap) {
                if (!streamer->load(makeStreamChunk("beta"), &streamError) ||
                    !streamer->release("alpha", &streamError)) {
                    std::fprintf(stderr, "stream lightmap switch failed: %s\n",
                                 streamError.c_str());
                    exitCode = 1;
                    break;
                }
                if (!bridge.syncLightmaps(*streamer, &streamError)) {
                    std::fprintf(stderr, "stream lightmap bridge sync failed: %s\n",
                                 streamError.c_str());
                    exitCode = 1;
                    break;
                }
            } else {
                if (!streamer->release("alpha", &streamError)) {
                    std::fprintf(stderr, "stream chunk alpha release failed: %s\n",
                                 streamError.c_str());
                    exitCode = 1;
                    break;
                }
                if (!streamer->load(makeStreamChunk("beta"), &streamError)) {
                    std::fprintf(stderr, "stream chunk beta load failed: %s\n",
                                 streamError.c_str());
                    exitCode = 1;
                    break;
                }
            }
            const auto streamExtractBegin = std::chrono::steady_clock::now();
            extractDirty(world.registry(), renderWorld, *ecsDirty);
            extractDirtyMs = milliseconds(streamExtractBegin, std::chrono::steady_clock::now());
            const auto streamBuilderBegin = std::chrono::steady_clock::now();
            if (!ecsBuilder->update(renderWorld, *ecsDirty, &error)) {
                std::fprintf(stderr, "stream batch update failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            builderUpdateMs = milliseconds(streamBuilderBegin, std::chrono::steady_clock::now());
            ecsSource->rebuild();
            ecsDirty->endFrame();
            if (streamPack && !bridge.sync(assets, renderWorld, &error)) {
                std::fprintf(stderr, "stream pack bridge sync failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lastSlotsWritten = ecsBuilder->slotsWritten();
            lastBytesWritten = ecsBuilder->bytesWritten();
            std::printf("stream_switch chunks=2 instances=%u live_slots=%zu "
                        "batch_live=%llu\n",
                        streamTest, renderWorld.liveCount(),
                        static_cast<unsigned long long>(ecsBatches->stats().liveInstances));
            const hbg::ecs_asset::SceneStreamerStats streamStats = streamer->stats();
            const hbg::ecs_asset::AssetRegistryStats assetStats = assets.stats();
            std::printf("stream_assets leases=%zu mesh_refs=%llu material_refs=%llu\n",
                        streamStats.assetLeases,
                        static_cast<unsigned long long>(assetStats.meshReferences),
                        static_cast<unsigned long long>(assetStats.materialReferences));
            if (streamLightmap) {
                std::size_t wrongIndices = 0;
                std::size_t wrongSets = 0;
                for (const entt::entity entity : world.registry().view<
                         hbg::ecs::BuiltinMaterialPropertyUnity_LightmapIndex>()) {
                    const auto& index =
                        world.registry()
                            .get<hbg::ecs::BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
                    if (index.value.x != 0.0f || index.value.y != 0.0f) {
                        ++wrongIndices;
                    }
                    const std::uint32_t slot = renderWorld.find(entity);
                    if (slot == hbg::ecs_render::RenderWorld::kInvalidSlot ||
                        renderWorld.lightmapSets()[slot] != 0) {
                        ++wrongSets;
                    }
                }
                std::printf("stream_lightmap chunks=%zu sets=%zu color_layers=%zu "
                            "revision=%llu bridge_sets=%zu\n",
                            streamStats.lightmapChunks, streamStats.lightmapSets,
                            streamStats.lightmapLayers,
                            static_cast<unsigned long long>(streamer->lightmapRevision()),
                            bridge.scene().lightmapSets.size());
                if (streamStats.lightmapChunks != 1 || streamStats.lightmapSets != 1 ||
                    streamStats.lightmapLayers != 1 ||
                    streamer->lightmapSets().size() != 1 ||
                    streamer->lightmapSets()[0].colors[0].name != "beta.lightmap" ||
                    bridge.scene().lightmapSets.size() != 1 ||
                    !bridge.scene().lightmaps.colors.empty() || wrongIndices != 0 ||
                    wrongSets != 0 ||
                    (streamLightmapLayout &&
                     (streamStats.lightmapDirectionLayers != 1 ||
                      streamStats.lightmapShadowMaskLayers != 1 ||
                      !streamer->lightmapSets()[0].hasDirections() ||
                      !streamer->lightmapSets()[0].hasShadowMask() ||
                      !bridge.scene().lightmapSets[0].hasDirections() ||
                      !bridge.scene().lightmapSets[0].hasShadowMask()))) {
                    std::fprintf(stderr, "stream lightmap remap mismatch\n");
                    exitCode = 1;
                    break;
                }
            }
            if (renderWorld.liveCount() != streamTest ||
                ecsBatches->stats().liveInstances != streamTest) {
                std::fprintf(stderr, "stream switch live count mismatch\n");
                exitCode = 1;
                break;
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
            if (!forceInstanceDataUpload && (staticSlots != 0 || staticBytes != 0)) {
                std::fprintf(stderr, "static scene uploaded data: slots=%u bytes=%llu\n",
                             staticSlots, static_cast<unsigned long long>(staticBytes));
                exitCode = 1;
                break;
            }
            if (forceInstanceDataUpload && (staticSlots == 0 || staticBytes == 0)) {
                std::fprintf(stderr, "forced instance upload produced no data\n");
                exitCode = 1;
                break;
            }
            if (dynamic == 0) {
                lastSlotsWritten = staticSlots;
                lastBytesWritten = staticBytes;
            }
            ecsDirty->endFrame();
        }

        if (debugUi && selectedSlot != UINT32_MAX) {
            debugUi->setEntityInspectorText(describeEntity(world, renderWorld, selectedSlot));
        }
        if (toggleShadows) {
            renderer.setShadowsEnabled(shadows && (frame % 2u) == 0u);
        }
        if (skin && skinHandle.valid()) {
            const float time = static_cast<float>(frame) / 60.0f;
            hbg::asset::Skin next = makeSkinBar(
                0.55f + 0.22f * std::sin(time * 2.0f), skinSparse,
                skinBoundsTest ? kSkinBoundsTestOffset : 0.0f, skinSparse12,
                skinManyBones);
            next.previousMatrices = assets.skin(skinHandle).matrices;
            assets.skin(skinHandle) = std::move(next);
        }
        if (lightmapCacheTest && frame == 1u && !lightmapCacheAppended) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            hbg::asset::LightmapSet extra;
            extra.colors.push_back(makeLightmapImage(12, 0.7f));
            extra.refreshContentHash();
            sets.push_back(std::move(extra));
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap cache revision failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapCacheAppended = true;
        }
        if (lightmapCacheTest && frame == 2u && !lightmapCacheRemoved) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (!sets.empty()) {
                sets.erase(sets.begin());
            }
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap cache removal failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapCacheRemoved = true;
        }
        if (lightmapUpdateTest && frame == 1u && !lightmapUpdateApplied) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (sets.size() < 2 || sets[1].colors.empty() ||
                sets[1].colors[0].pixels.empty()) {
                std::fprintf(stderr, "lightmap update test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            sets[1].colors[0].pixels[0] ^= 0x5au;
            sets[1].refreshContentHash();
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap update revision failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapUpdateApplied = true;
        }
        if (lightmapAtlasTest && !lightmapAtlasAllocTest && !lightmapAtlasReorderTest &&
            !lightmapAtlasCompactTest && !lightmapAtlasGrowTest &&
            !lightmapAtlasReserveTest && !lightmapAtlasCacheTest &&
            !lightmapAtlasCacheEvictTest && frame == 1u && !lightmapAtlasUpdateApplied) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (sets.size() != 3) {
                std::fprintf(stderr, "lightmap atlas update test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            for (std::size_t setIndex = 0; setIndex < 3; ++setIndex) {
                hbg::asset::LightmapSet& set = sets[setIndex];
                if (set.colors.empty() || set.colors[0].pixels.empty()) {
                    std::fprintf(stderr,
                                 "lightmap atlas update test scene is incomplete\n");
                    exitCode = 1;
                    break;
                }
                set.colors[0] = makeLightmapImage(
                    8, 0.20f + 0.15f * static_cast<float>(setIndex));
                set.refreshContentHash();
            }
            if (exitCode != 0) {
                break;
            }
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap atlas update revision failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAtlasUpdateApplied = true;
        }
        if (lightmapAtlasAllocTest && frame == 1u && !lightmapAtlasAllocRemoved) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (sets.size() != 3) {
                std::fprintf(stderr, "lightmap atlas alloc test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            sets.erase(sets.begin() + 1);
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap atlas alloc removal failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAtlasAllocRemoved = true;
        }
        if (lightmapAtlasAllocTest && frame == 2u && !lightmapAtlasAllocReadded) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (sets.size() != 2) {
                std::fprintf(stderr, "lightmap atlas alloc test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            hbg::asset::LightmapSet added;
            added.colors.push_back(makeLightmapImage(8, 0.55f));
            added.directions.push_back(makeLightmapDirectionImage(8));
            added.shadowMasks.push_back(makeLightmapShadowMaskImage(8));
            added.refreshContentHash();
            sets.insert(sets.begin() + 1, std::move(added));
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap atlas alloc insertion failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAtlasAllocReadded = true;
        }
        if (lightmapAtlasReorderTest && frame == 1u && !lightmapAtlasReorderApplied) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (sets.size() != 3) {
                std::fprintf(stderr, "lightmap atlas reorder test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            std::swap(sets[0], sets[2]);
            std::swap(sets[1], sets[2]);
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap atlas reorder failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAtlasReorderApplied = true;
        }
        if (lightmapAtlasCompactTest && frame == 1u && !lightmapAtlasCompactRemoved) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (sets.size() != 3) {
                std::fprintf(stderr, "lightmap atlas compact test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            sets.erase(sets.begin() + 2);
            sets.erase(sets.begin());
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap atlas compact removal failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAtlasCompactRemoved = true;
        }
        if (lightmapAtlasCompactTest && frame == 2u && !lightmapAtlasCompactAdded) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (sets.size() != 1) {
                std::fprintf(stderr, "lightmap atlas compact test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            hbg::asset::LightmapSet added;
            added.colors.push_back(makeLightmapImage(8, 0.45f));
            added.directions.push_back(makeLightmapDirectionImage(8));
            added.refreshContentHash();
            sets.push_back(std::move(added));
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap atlas compact insertion failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAtlasCompactAdded = true;
        }
        if (lightmapAtlasGrowTest && frame == 1u && !lightmapAtlasGrowApplied) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (sets.size() != 3) {
                std::fprintf(stderr, "lightmap atlas grow test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            hbg::asset::LightmapSet added;
            added.colors.push_back(makeLightmapImage(8, 0.30f));
            added.directions.push_back(makeLightmapDirectionImage(8));
            added.shadowMasks.push_back(makeLightmapShadowMaskImage(8));
            added.refreshContentHash();
            sets.push_back(std::move(added));
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap atlas grow insertion failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAtlasGrowApplied = true;
        }
        if (lightmapAtlasReserveTest && frame == 1u && !lightmapAtlasReserveGrown) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (sets.size() != 3) {
                std::fprintf(stderr, "lightmap atlas reserve test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            hbg::asset::LightmapSet added;
            added.colors.push_back(makeLightmapImage(8, 0.30f));
            added.directions.push_back(makeLightmapDirectionImage(8));
            added.shadowMasks.push_back(makeLightmapShadowMaskImage(8));
            added.refreshContentHash();
            sets.push_back(std::move(added));
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap atlas reserve growth failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAtlasReserveGrown = true;
        }
        if (lightmapAtlasReserveTest && frame == 2u && !lightmapAtlasReserveAdded) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (sets.size() != 4) {
                std::fprintf(stderr, "lightmap atlas reserve test growth is incomplete\n");
                exitCode = 1;
                break;
            }
            hbg::asset::LightmapSet added;
            for (std::uint32_t layer = 0; layer < 4; ++layer) {
                added.colors.push_back(
                    makeLightmapImage(8, 0.20f + 0.08f * static_cast<float>(layer)));
            }
            added.refreshContentHash();
            sets.push_back(std::move(added));
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap atlas reserve insertion failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAtlasReserveAdded = true;
        }
        if (lightmapAtlasCacheTest && frame == 1u && !lightmapAtlasCacheCleared) {
            lightmapAtlasCacheSets = bridge.scene().lightmapSets;
            if (lightmapAtlasCacheSets.size() != 3) {
                std::fprintf(stderr, "lightmap atlas cache test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            std::vector<hbg::asset::LightmapSet> empty;
            if (!bridge.setLightmapSets(empty, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap atlas cache clear failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAtlasCacheCleared = true;
        }
        if (lightmapAtlasCacheTest && frame == 2u && !lightmapAtlasCacheRestored) {
            if (lightmapAtlasCacheSets.size() != 3) {
                std::fprintf(stderr, "lightmap atlas cache test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            if (!bridge.setLightmapSets(lightmapAtlasCacheSets,
                                        bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap atlas cache restore failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAtlasCacheRestored = true;
        }
        if (lightmapAtlasCacheEvictTest && frame >= 1u && frame <= 2u &&
            lightmapAtlasCacheEvictPhase + 1u == frame) {
            const std::uint32_t lightmapSize = frame == 1u ? 4u : 2u;
            std::vector<hbg::asset::LightmapSet> sets;
            sets.reserve(3);
            for (std::uint32_t index = 0; index < 3; ++index) {
                hbg::asset::LightmapSet set;
                set.colors.push_back(makeLightmapImage(
                    lightmapSize, 0.8f - 0.1f * static_cast<float>(index)));
                set.refreshContentHash();
                set.refreshPackedData();
                sets.push_back(std::move(set));
            }
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap atlas cache eviction revision failed: %s\n",
                             error.c_str());
                exitCode = 1;
                break;
            }
            ++lightmapAtlasCacheEvictPhase;
        }
        if (lightmapPackFallbackTest && frame == 1u && !lightmapPackFallbackApplied) {
            hbg::render::RenderScene& fallbackScene = bridge.scene();
            if (fallbackScene.lightmapSets.size() < 2 || fallbackScene.lightmapSets[1].colors.empty() ||
                fallbackScene.lightmapSets[1].colors[0].pixels.empty()) {
                std::fprintf(stderr, "lightmap fallback test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            hbg::asset::LightmapSet& set = fallbackScene.lightmapSets[1];
            set.colors[0].pixels[0] ^= 0x5au;
            set.refreshContentHash();
            set.packed.reset();
            ++fallbackScene.lightmapRevision;
            lightmapPackFallbackApplied = true;
        }
        if ((lightmapAliasUpdateTest || lightmapAliasUpdateAllTest) && frame == 1u &&
            !lightmapAliasUpdateApplied) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (sets.size() < 2 || sets[0].colors.empty() || sets[1].colors.empty() ||
                sets[0].colors[0].pixels.empty() || sets[1].colors[0].pixels.empty()) {
                std::fprintf(stderr, "lightmap alias update test scene is incomplete\n");
                exitCode = 1;
                break;
            }
            if (lightmapAliasUpdateAllTest) {
                sets[0].colors[0].pixels[0] ^= 0x33u;
                sets[0].refreshContentHash();
            }
            sets[1].colors[0].pixels[0] ^= 0x5au;
            sets[1].refreshContentHash();
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap alias update revision failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAliasUpdateApplied = true;
        }
        if (lightmapAliasTest && frame == 1u && !lightmapAliasTrimmed) {
            std::vector<hbg::asset::LightmapSet> sets = bridge.scene().lightmapSets;
            if (sets.size() != 3) {
                std::fprintf(stderr, "lightmap alias test needs 3 sets\n");
                exitCode = 1;
                break;
            }
            sets.resize(1);
            if (!bridge.setLightmapSets(sets, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr, "lightmap alias trim revision failed: %s\n", error.c_str());
                exitCode = 1;
                break;
            }
            lightmapAliasTrimmed = true;
        }
        if ((lightmapResidencySwitchTest || lightmapResidencyRetentionExpiryTest ||
             lightmapResidencyReorderTest || lightmapTextureCacheTest ||
             lightmapTextureCacheEvictionTest ||
             lightmapTextureCacheShrinkTest) &&
            (frame > 0 || lightmapResidencyReorderTest)) {
            if (ecsBuilder == nullptr || ecsSource == nullptr || ecsDirty == nullptr) {
                std::fprintf(stderr,
                             "lightmap residency switch requires ECS dirty tracking\n");
                exitCode = 1;
                break;
            }
            const std::uint32_t nextSet =
                lightmapResidencyReorderTest
                    ? (frame == 0u ? 2u : 1u)
                    : (lightmapResidencyRetentionExpiryTest
                           ? (frame < 4u ? frame % 2u : 1u)
                           : ((lightmapTextureCacheEvictionTest ||
                                   lightmapTextureCacheShrinkTest)
                                  ? (frame == 1u ? 1u : (frame == 2u ? 0u : 2u))
                                  : frame % 2u));
            const float nextSetValue = static_cast<float>(nextSet);
            std::size_t switched = 0;
            const auto lightmapEntities =
                world.registry()
                    .view<hbg::ecs::BuiltinMaterialPropertyUnity_LightmapIndex>();
            for (const entt::entity entity : lightmapEntities) {
                auto& lightmapIndex =
                    world.registry()
                        .get<hbg::ecs::BuiltinMaterialPropertyUnity_LightmapIndex>(
                            entity);
                lightmapIndex.value.y = nextSetValue;
                const std::uint32_t slot = renderWorld.find(entity);
                if (slot == hbg::ecs_render::RenderWorld::kInvalidSlot) {
                    continue;
                }
                ecsDirty->mark(slot, hbg::ecs_render::DirtyFlags::Property);
                ++switched;
            }
            if (switched == 0) {
                std::fprintf(stderr,
                             "lightmap residency switch found no lightmap entities\n");
                exitCode = 1;
                break;
            }
            hbg::ecs_render::extractDirty(world.registry(), renderWorld, *ecsDirty);
            if (!ecsBuilder->update(renderWorld, *ecsDirty, &error)) {
                std::fprintf(stderr,
                             "lightmap residency switch batch update failed: %s\n",
                             error.c_str());
                exitCode = 1;
                break;
            }
            ecsSource->rebuild();
            ecsDirty->endFrame();
        }
        if (lightmapResidencyReorderTest && frame == 2u &&
            !lightmapReorderApplied) {
            std::vector<hbg::asset::LightmapSet> sets =
                bridge.scene().lightmapSets;
            if (sets.size() != 4) {
                std::fprintf(stderr,
                             "lightmap residency reorder test needs 4 sets\n");
                exitCode = 1;
                break;
            }
            std::vector<hbg::asset::LightmapSet> reordered;
            reordered.reserve(sets.size());
            reordered.push_back(sets[2]);
            reordered.push_back(sets[1]);
            reordered.push_back(sets[3]);
            reordered.push_back(sets[0]);
            if (!bridge.setLightmapSets(
                    reordered, bridge.scene().lightmapRevision + 1, &error)) {
                std::fprintf(stderr,
                             "lightmap residency reorder revision failed: %s\n",
                             error.c_str());
                exitCode = 1;
                break;
            }
            lightmapReorderApplied = true;
        }
        const auto renderBegin = std::chrono::steady_clock::now();
        if (lightmapTextureCacheShrinkTest && frame == 4u &&
            !lightmapTextureCacheShrunk) {
            renderer.setLightmapTextureCacheBudget(1);
            lightmapTextureCacheShrunk = true;
        }
        renderer.render(scene, width, height, static_cast<float>(frame) / 60.0f);
        renderMs = milliseconds(renderBegin, std::chrono::steady_clock::now());
        if (multiView && !multiViewReported && ecsSource != nullptr && ecsBatches != nullptr &&
            frame == 0) {
            multiViewReported = true;
            const hbg::render::Camera& camera = templateScene.cameras.front();
            const bool homogeneousDepth =
                bgfx::getCaps() != nullptr && bgfx::getCaps()->homogeneousDepth;
            const hbg::render::ViewState& cullViewState = renderer.viewState();
            const hbg::Vec3 cameraPosition = cullViewState.cameraPosition();
            std::vector<hbg::ecs_render::CullingView> cullingViews;
            cullingViews.push_back(hbg::ecs_render::makeCullingView(
                hbg::ecs_render::CullingViewType::Camera, cullViewState.constants().viewProj,
                camera.projection == hbg::render::Camera::Projection::Orthographic,
                homogeneousDepth, cameraPosition));

            std::uint32_t cascadeViews = 0;
            std::uint32_t punctualViews = 0;
            const std::vector<hbg::render::ShadowRequest>& shadowRequests =
                renderer.shadowRequests();
            for (std::size_t index = 0; index < shadowRequests.size(); ++index) {
                const hbg::render::ShadowRequest& request = shadowRequests[index];
                if (!request.enabled) {
                    continue;
                }
                if (request.type == hbg::render::ShadowRequestType::Directional) {
                    ++cascadeViews;
                } else {
                    ++punctualViews;
                }
                hbg::ecs_render::CullingView shadowView =
                    hbg::ecs_render::makeCullingViewFromPlanes(
                        hbg::ecs_render::CullingViewType::Light,
                        std::span<const hbg::Vec4>(request.frustumPlanes),
                        request.lightPosition,
                        request.type == hbg::render::ShadowRequestType::Directional,
                        0xffffffffu, static_cast<std::uint8_t>(1u << (index & 7u)));
                shadowView.lightRight =
                    hbg::Vec3(request.view.values[0], request.view.values[4],
                              request.view.values[8]);
                shadowView.lightUp =
                    hbg::Vec3(request.view.values[1], request.view.values[5],
                              request.view.values[9]);
                shadowView.lightForward = request.lightDirection;
                if (!shadowView.splits.empty()) {
                    hbg::ecs_render::CullingSplit& split = shadowView.splits.front();
                    split.sphereCenter = request.cullingSphereCenter;
                    split.sphereRadius = request.cullingSphereRadius;
                    split.shadowCascadeBlendCullingFactor =
                        request.cascadeBlendCullingFactor;
                    split.receiverPlanes =
                        hbg::ecs_render::filterBackfacingReceiverPlanes(
                            request.frustumPlanes,
                            request.type ==
                                hbg::render::ShadowRequestType::Directional,
                            request.lightDirection, request.lightPosition);
                }
                cullingViews.push_back(std::move(shadowView));
            }

            const hbg::Vec3 probePosition = probeSet.probes.empty()
                                                ? cameraPosition
                                                : probeSet.probes.front().position;
            const std::array<hbg::Vec3, 6> probeDirections = {
                hbg::Vec3(1.0f, 0.0f, 0.0f), hbg::Vec3(-1.0f, 0.0f, 0.0f),
                hbg::Vec3(0.0f, 1.0f, 0.0f), hbg::Vec3(0.0f, -1.0f, 0.0f),
                hbg::Vec3(0.0f, 0.0f, 1.0f), hbg::Vec3(0.0f, 0.0f, -1.0f)};
            const std::array<hbg::Vec3, 6> probeUps = {
                hbg::Vec3(0.0f, 1.0f, 0.0f), hbg::Vec3(0.0f, 1.0f, 0.0f),
                hbg::Vec3(0.0f, 0.0f, 1.0f), hbg::Vec3(0.0f, 0.0f, 1.0f),
                hbg::Vec3(0.0f, 1.0f, 0.0f), hbg::Vec3(0.0f, 1.0f, 0.0f)};
            const float probeFov = 90.0f * (3.14159265358979323846f / 180.0f);
            for (std::size_t face = 0; face < probeDirections.size(); ++face) {
                const hbg::Mat4 viewMatrix = hbg::lookAtRH(
                    probePosition, probePosition + probeDirections[face], probeUps[face]);
                const hbg::Mat4 projection =
                    hbg::perspectiveRH(probeFov, 1.0f, 0.01f, camera.farClip, homogeneousDepth);
                cullingViews.push_back(hbg::ecs_render::makeCullingView(
                    hbg::ecs_render::CullingViewType::Probe, projection * viewMatrix, false,
                    homogeneousDepth, probePosition, 0xffffffffu,
                    static_cast<std::uint8_t>(1u << (face & 7u))));
            }

            const hbg::ecs_render::LODParams lodParams = hbg::ecs_render::calculateLODParams(
                camera.yfov * (180.0f / 3.14159265358979323846f), 1.0f,
                camera.projection == hbg::render::Camera::Projection::Orthographic,
                camera.ymag, cameraPosition);
            hbg::ecs_render::MultiViewCullingResult multiViewResult;
            hbg::ecs_render::CullingOptions cullingOptions;
            cullingOptions.workerCount = cullThreads;
            hbg::ecs_render::cullViews(renderWorld, *ecsBatches,
                                       std::span<const hbg::ecs_render::CullingView>(cullingViews),
                                       lodParams, multiViewResult, cullingOptions);
            std::printf("multi-view views=%zu camera=1 cascade=%u punctual=%u probe=6 "
                        "visible=%llu instance_tests=%llu batches=%llu split_tests=%llu "
                        "lod_recompute=%llu lod_reuse=%llu uniform_split_views=%u "
                        "per_instance_split_views=%u cull_ms=%.3f\n",
                        cullingViews.size(), cascadeViews, punctualViews,
                        static_cast<unsigned long long>(
                            multiViewResult.summary.visibleInstances),
                        static_cast<unsigned long long>(
                            multiViewResult.summary.instancesTested),
                        static_cast<unsigned long long>(multiViewResult.summary.batches),
                        static_cast<unsigned long long>(multiViewResult.summary.splitTests),
                        static_cast<unsigned long long>(
                            multiViewResult.summary.lodRecomputedBatches),
                        static_cast<unsigned long long>(multiViewResult.summary.lodReusedBatches),
                        multiViewResult.summary.uniformSplitViews,
                        multiViewResult.summary.perInstanceSplitViews,
                        multiViewResult.summary.cullMs);
            if (multiViewBench) {
                std::uint64_t drawCommands = 0;
                std::uint64_t drawRanges = 0;
                std::uint64_t visibleCommands = 0;
                const auto commandBegin = std::chrono::steady_clock::now();
                for (const hbg::ecs_render::ViewVisibility& visibility :
                     multiViewResult.visibility) {
                    const hbg::ecs_render::DrawCommandOutput commands =
                        hbg::ecs_render::generateDrawCommands(visibility, *ecsBatches,
                                                              renderWorld);
                    drawCommands += commands.drawCommands.size();
                    drawRanges += commands.drawRanges.size();
                    visibleCommands += commands.visibleInstanceCount();
                }
                const double commandMs =
                    milliseconds(commandBegin, std::chrono::steady_clock::now());
                std::printf("multi-view-bench views=%zu cull_ms=%.3f command_ms=%.3f "
                            "draw_commands=%llu ranges=%llu visible_commands=%llu\n",
                            cullingViews.size(), multiViewResult.summary.cullMs, commandMs,
                            static_cast<unsigned long long>(drawCommands),
                            static_cast<unsigned long long>(drawRanges),
                            static_cast<unsigned long long>(visibleCommands));
            }
        }
        const hbg::render::ForwardRenderer::PickResult pickResult = renderer.pickResult();
        if (pickResult.ready && pickResult.sequence != lastPickSequence) {
            lastPickSequence = pickResult.sequence;
            if (pickResult.box) {
                std::printf("box_selection: count=%zu slots=", pickResult.slots.size());
                for (std::size_t index = 0; index < pickResult.slots.size(); ++index) {
                    std::printf("%s%u", index == 0 ? "" : ",",
                                pickResult.slots[index]);
                }
                std::printf("\n");
            }
            if (pickInstancing) {
                const hbg::render::ForwardRenderer::FrameDiagnostics diagnostics =
                    renderer.frameDiagnostics();
                std::printf("pick_draws: instanced=%u instances=%u fallback=%u\n",
                            diagnostics.ecsPickInstancedDraws,
                            diagnostics.ecsPickInstancedInstances,
                            diagnostics.ecsPickFallbackDraws);
            }
            applySelection(pickResult.slot);
            renderer.clearPickResult();
        }
        if (debugUi) {
            statsText = hbg::ecs_debug::formatRenderStats(
                buildStats(renderer.frameDiagnostics()));
            debugUi->endFrame(width, height);
        }
        if (ecsStats && !statsUi && statsInterval > 0 && frame % statsInterval == 0) {
            std::printf("ecs_stats %s\n",
                        hbg::ecs_debug::formatRenderStatsCsv(
                            buildStats(renderer.frameDiagnostics())).c_str());
        }
        if (frame + 1 == frames && !screenshot.empty()) {
            bgfx::requestScreenShot(BGFX_INVALID_HANDLE, screenshot.c_str());
        }
        bgfx::frame();
        device.resources().endFrame();
        if (ecsBuilder) {
            ecsBuilder->endFrame();
        }
        if (ecsBatches != nullptr) {
            ecsBatches->endFrame();
            if (ecsBatches->collectGarbage() > 0 && ecsSource != nullptr) {
                ecsSource->rebuild();
            }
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
    if (hiZScene && mode == "ecs" && staticCount == 0 && dynamic == 0 && frames >= 8 &&
        diagnostics.ecsOcclusionOccluded == 0) {
        std::fprintf(stderr, "Hi-Z scene validation failed: no instances were occluded\n");
        exitCode = 1;
    }
    const std::uint32_t visibleTarget =
        (staticCount > 0 || skinInstances > 0) ? visibleCount : 0;
    std::printf("mode=%s objects=%zu instances=%u meshes=%zu materials=%zu draws=%u passes=%u "
                "ecs_source=%d ecs_batches=%u visible_instances=%llu ecs_transparent=%u static=%u "
                "visible=%u dynamic=%u dynamic_updates=%u ecs_initial_slots=%u "
                "ecs_initial_bytes=%llu ecs_last_slots=%u ecs_last_bytes=%llu shadows=%d deferred=%d "
                "deferred_active=%d motion=%d transparent=%d unlit=%d command_path=%d ecs_commands=%u "
                "ecs_compacted=%u ecs_gpu_compaction=%d ecs_gpu_compaction_instances=%u "
                "ecs_indirect=%d ecs_indirect_draws=%u gpu_shadow=%d gpu_shadow_draws=%u "
                "ecs_hiz=%d ecs_hiz_pending=%d ecs_hiz_size=%ux%u ecs_hiz_tested=%llu "
                "ecs_hiz_occluded=%llu skin_compute=%d skin_dispatches=%u skin_bounds=%u skin_bounds_ms=%.3f "
                "gpu_bounds=%d gpu_bounds_pending=%d gpu_bounds_items=%u gpu_bounds_readbacks=%llu\n",
                mode.c_str(), scene.objects.size(), instanceCount, scene.meshes.size(),
                scene.materials.size(), drawCalls, diagnostics.passCount,
                diagnostics.ecsDrawSource ? 1 : 0, diagnostics.ecsDrawBatches,
                static_cast<unsigned long long>(diagnostics.opaqueInstances),
                diagnostics.ecsTransparentItems, staticCount, visibleTarget, dynamic, dynamicUpdates,
                initialSlotsWritten,
                static_cast<unsigned long long>(initialBytesWritten), lastSlotsWritten,
                static_cast<unsigned long long>(lastBytesWritten), shadows ? 1 : 0,
                deferred ? 1 : 0, diagnostics.deferred ? 1 : 0, motion ? 1 : 0,
                transparent ? 1 : 0, unlit ? 1 : 0, diagnostics.ecsCommandPath ? 1 : 0,
                diagnostics.ecsDrawCommands, diagnostics.ecsCompactedInstances,
                diagnostics.ecsGpuCompaction ? 1 : 0, diagnostics.ecsGpuCompactionInstances,
                diagnostics.ecsIndirect ? 1 : 0, diagnostics.ecsIndirectDraws,
                diagnostics.gpuShadowIndirect ? 1 : 0, diagnostics.gpuShadowIndirectDraws,
                diagnostics.ecsOcclusionActive ? 1 : 0,
                diagnostics.ecsOcclusionReadbackPending ? 1 : 0,
                diagnostics.ecsOcclusionWidth, diagnostics.ecsOcclusionHeight,
                static_cast<unsigned long long>(diagnostics.ecsOcclusionTested),
                static_cast<unsigned long long>(diagnostics.ecsOcclusionOccluded),
                diagnostics.skinComputeActive ? 1 : 0, diagnostics.skinComputeDispatches,
                ecsSource ? ecsSource->deformedBoundsCount() : 0u,
                ecsSource ? ecsSource->deformedBoundsMs() : 0.0,
                diagnostics.gpuDeformedBoundsActive ? 1 : 0,
                diagnostics.gpuDeformedBoundsPending ? 1 : 0,
                diagnostics.gpuDeformedBoundsItems,
                static_cast<unsigned long long>(diagnostics.gpuDeformedBoundsReadbacks));
    if (apvPerPixel) {
        std::printf("apv_gpu active=%d volumes=%u resident=%u residentBricks=%u bricks=%u "
                    "probes=%u pool=%ux%ux%u slots=%u bytes=%llu budgetBytes=%llu "
                    "brickBudget=%u occlusion=%d updateMs=%.3f forwardDraws=%u\n",
                    diagnostics.apvActive ? 1 : 0, diagnostics.apvVolumes,
                    diagnostics.apvResidentCells, diagnostics.apvResidentBricks,
                    diagnostics.apvBricks, diagnostics.apvProbes, diagnostics.apvPoolWidth,
                    diagnostics.apvPoolHeight, diagnostics.apvPoolDepth,
                    diagnostics.apvSlotCapacity,
                    static_cast<unsigned long long>(diagnostics.apvPoolBytes),
                    static_cast<unsigned long long>(diagnostics.apvPoolBudgetBytes),
                    diagnostics.apvBrickBudget, diagnostics.apvProbeOcclusion ? 1 : 0,
                    diagnostics.apvUpdateMs, diagnostics.apvForwardDraws);
        std::printf("apv_bias normal=%.3f view=%.3f scale=%d\n", apvNormalBias,
                    apvViewBias, apvBiasScale ? 1 : 0);
        if (apvSky) {
            std::printf("apv_sky occlusion=1 direction=%d\n", apvSkyDirection ? 1 : 0);
        }
        if (apvBrickBlendFixture) {
            std::printf("apv_brick_blend fixture=1 blend=%d\n",
                        apvNoBrickBlend ? 0 : 1);
        }
        if (apvForward && (diagnostics.deferred || diagnostics.apvForwardDraws == 0)) {
            std::fprintf(stderr, "apv forward path was not used\n");
            exitCode = 1;
        }
        if (apvStressCells > 0) {
            std::printf("apv_stress_result cells=%u residentBricks=%u slots=%u "
                        "reuses=%llu defrags=%llu updateMs=%.3f\n",
                        apvStressCells, diagnostics.apvResidentBricks,
                        diagnostics.apvSlotCapacity,
                        static_cast<unsigned long long>(diagnostics.apvSlotReuses),
                        static_cast<unsigned long long>(diagnostics.apvSlotDefrags),
                        diagnostics.apvUpdateMs);
            if (apvStressCycle && frames >= 6u &&
                (diagnostics.apvSlotReuses == 0 || diagnostics.apvSlotDefrags == 0)) {
                std::fprintf(stderr, "apv stress cycle did not exercise reuse/defrag\n");
                exitCode = 1;
            }
        }
    }
    if (apvStreaming && apvStreamer != nullptr) {
        const hbg::ecs_lighting::ApvCellStreamerStats streamStats =
            apvStreamer->stats();
        std::printf("apv_streaming revision=%llu loads=%zu unloads=%zu loadedCells=%zu "
                    "stage=%u residentBricks=%u slots=%u reuses=%llu defrags=%llu\n",
                    static_cast<unsigned long long>(apvStreamingRevision),
                    streamStats.cellLoads, streamStats.cellUnloads,
                    streamStats.loadedCells, apvStreamingStage,
                    diagnostics.apvResidentBricks, diagnostics.apvSlotCapacity,
                    static_cast<unsigned long long>(diagnostics.apvSlotReuses),
                    static_cast<unsigned long long>(diagnostics.apvSlotDefrags));
        if (apvStreamingStage != 10 || !diagnostics.apvActive ||
            diagnostics.apvResidentCells != 1 ||
            diagnostics.apvResidentBricks != 1 ||
            diagnostics.apvSlotCapacity != 1 ||
            diagnostics.apvSlotReuses == 0 ||
            diagnostics.apvSlotDefrags == 0) {
            std::fprintf(stderr, "apv streaming slot reuse/defrag mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapCacheTest) {
        std::printf("lightmap_gpu_cache sets=%u creates=%llu reuses=%llu releases=%llu\n",
                    diagnostics.lightmapSets,
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReuses),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReleases));
        std::printf("lightmap_hash computes=%llu reuses=%llu\n",
                    static_cast<unsigned long long>(diagnostics.lightmapHashComputes),
                    static_cast<unsigned long long>(diagnostics.lightmapHashReuses));
        std::printf("lightmap_pack computes=%llu reuses=%llu\n",
                    static_cast<unsigned long long>(diagnostics.lightmapPackComputes),
                    static_cast<unsigned long long>(diagnostics.lightmapPackReuses));
        if (diagnostics.lightmapHashComputes != 0 || diagnostics.lightmapHashReuses != 10) {
            std::fprintf(stderr, "lightmap hash cache mismatch\n");
            exitCode = 1;
        }
        if (diagnostics.lightmapPackComputes != 0 || diagnostics.lightmapPackReuses != 4) {
            std::fprintf(stderr, "lightmap prepack cache mismatch\n");
            exitCode = 1;
        }
        if (!lightmapCacheAppended || !lightmapCacheRemoved ||
            diagnostics.lightmapSets != 3 ||
            diagnostics.lightmapTextureCreates != 4 ||
            diagnostics.lightmapTextureReuses != 6 ||
            diagnostics.lightmapTextureReleases != 1) {
            std::fprintf(stderr, "lightmap gpu cache mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapUpdateTest) {
        std::printf("lightmap_gpu_update sets=%u creates=%llu updates=%llu reuses=%llu releases=%llu\n",
                    diagnostics.lightmapSets,
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureUpdates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReuses),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReleases));
        std::printf("lightmap_pack computes=%llu reuses=%llu\n",
                    static_cast<unsigned long long>(diagnostics.lightmapPackComputes),
                    static_cast<unsigned long long>(diagnostics.lightmapPackReuses));
        std::printf("lightmap_upload zero_copy=%llu copies=%llu layers=%llu skipped=%llu\n",
                    static_cast<unsigned long long>(diagnostics.lightmapUploadZeroCopy),
                    static_cast<unsigned long long>(diagnostics.lightmapUploadCopied),
                    static_cast<unsigned long long>(diagnostics.lightmapUploadLayers),
                    static_cast<unsigned long long>(diagnostics.lightmapUploadSkippedLayers));
        if (!lightmapUpdateApplied || diagnostics.lightmapSets != 3 ||
            diagnostics.lightmapTextureCreates != 3 ||
            diagnostics.lightmapTextureUpdates != 1 ||
            diagnostics.lightmapTextureReuses != 2 ||
            diagnostics.lightmapTextureReleases != 0) {
            std::fprintf(stderr, "lightmap GPU update mismatch\n");
            exitCode = 1;
        }
        if (diagnostics.lightmapPackComputes != 0 || diagnostics.lightmapPackReuses != 4) {
            std::fprintf(stderr, "lightmap prepack update mismatch\n");
            exitCode = 1;
        }
        if (diagnostics.lightmapUploadZeroCopy != 4 || diagnostics.lightmapUploadCopied != 0 ||
            diagnostics.lightmapUploadLayers != 6 || diagnostics.lightmapUploadSkippedLayers != 2) {
            std::fprintf(stderr, "lightmap zero-copy upload mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapPackFallbackTest) {
        std::printf("lightmap_gpu_fallback sets=%u creates=%llu updates=%llu reuses=%llu releases=%llu\n",
                    diagnostics.lightmapSets,
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureUpdates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReuses),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReleases));
        std::printf("lightmap_pack computes=%llu reuses=%llu\n",
                    static_cast<unsigned long long>(diagnostics.lightmapPackComputes),
                    static_cast<unsigned long long>(diagnostics.lightmapPackReuses));
        std::printf("lightmap_upload zero_copy=%llu copies=%llu layers=%llu skipped=%llu\n",
                    static_cast<unsigned long long>(diagnostics.lightmapUploadZeroCopy),
                    static_cast<unsigned long long>(diagnostics.lightmapUploadCopied),
                    static_cast<unsigned long long>(diagnostics.lightmapUploadLayers),
                    static_cast<unsigned long long>(diagnostics.lightmapUploadSkippedLayers));
        if (!lightmapPackFallbackApplied || diagnostics.lightmapSets != 3 ||
            diagnostics.lightmapTextureCreates != 3 ||
            diagnostics.lightmapTextureUpdates != 1 ||
            diagnostics.lightmapTextureReuses != 2 ||
            diagnostics.lightmapTextureReleases != 0 ||
            diagnostics.lightmapPackComputes != 1 ||
            diagnostics.lightmapPackReuses != 3 ||
            diagnostics.lightmapUploadZeroCopy != 4 ||
            diagnostics.lightmapUploadCopied != 0 ||
            diagnostics.lightmapUploadLayers != 4 ||
            diagnostics.lightmapUploadSkippedLayers != 0) {
            std::fprintf(stderr, "lightmap fallback upload mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapAtlasTest) {
        std::printf("lightmap_atlas enabled=%d sets=%u atlases=%u layers=%u updates=%llu "
                    "updated_layers=%llu skipped_layers=%llu creates=%llu texture_updates=%llu "
                    "upload_zero_copy=%llu upload_copies=%llu capacity=%u cache_sets=%u "
                    "cache_hits=%llu cache_evictions=%llu pending_uploads=%u "
                    "deferred_uploads=%llu releases=%llu\n",
                    diagnostics.lightmapAtlasEnabled ? 1 : 0, diagnostics.lightmapSets,
                    diagnostics.lightmapAtlasCount, diagnostics.lightmapAtlasLayers,
                    static_cast<unsigned long long>(diagnostics.lightmapAtlasUpdates),
                    static_cast<unsigned long long>(diagnostics.lightmapAtlasUpdatedLayers),
                    static_cast<unsigned long long>(diagnostics.lightmapAtlasSkippedLayers),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureUpdates),
                    static_cast<unsigned long long>(diagnostics.lightmapUploadZeroCopy),
                    static_cast<unsigned long long>(diagnostics.lightmapUploadCopied),
                    diagnostics.lightmapAtlasCapacity, diagnostics.lightmapAtlasCacheSets,
                    static_cast<unsigned long long>(diagnostics.lightmapAtlasCacheHits),
                    static_cast<unsigned long long>(diagnostics.lightmapAtlasCacheEvictions),
                    diagnostics.lightmapAtlasPendingUploads,
                    static_cast<unsigned long long>(diagnostics.lightmapAtlasDeferredUploads),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReleases));
        if (lightmapAtlas) {
            if (lightmapAtlasCacheTest) {
                if (frames < 4 || !diagnostics.lightmapAtlasEnabled ||
                    diagnostics.lightmapSets != 3 || diagnostics.lightmapAtlasCount != 1 ||
                    diagnostics.lightmapAtlasLayers != 5 ||
                    diagnostics.lightmapAtlasCacheHits < 1 ||
                    diagnostics.lightmapTextureCreates != 1 ||
                    diagnostics.lightmapAtlasCacheSets != 0) {
                    std::fprintf(stderr, "lightmap GPU atlas cache mismatch\n");
                    exitCode = 1;
                }
            } else if (lightmapAtlasCacheEvictTest) {
                if (frames < 4 || !diagnostics.lightmapAtlasEnabled ||
                    diagnostics.lightmapSets != 3 || diagnostics.lightmapAtlasCount != 1 ||
                    diagnostics.lightmapTextureCreates < 3 ||
                    diagnostics.lightmapTextureReleases != 1 ||
                    diagnostics.lightmapAtlasCacheSets > 1 ||
                    diagnostics.lightmapAtlasCacheEvictions < 1) {
                    std::fprintf(stderr, "lightmap GPU atlas cache eviction mismatch\n");
                    exitCode = 1;
                }
            } else if (lightmapAtlasReserveTest) {
                if (frames < 3 || !diagnostics.lightmapAtlasEnabled ||
                    diagnostics.lightmapSets != 5 ||
                    diagnostics.lightmapAtlasCount != 1 ||
                    diagnostics.lightmapAtlasLayers != 12 ||
                    diagnostics.lightmapAtlasCapacity != 16 ||
                    diagnostics.lightmapAtlasUpdates != 1 ||
                    diagnostics.lightmapAtlasUpdatedLayers != 4 ||
                    diagnostics.lightmapAtlasSkippedLayers != 8 ||
                    diagnostics.lightmapTextureCreates != 2 ||
                    diagnostics.lightmapTextureUpdates != 1 ||
                    diagnostics.lightmapTextureReleases != 0 ||
                    diagnostics.lightmapUploadZeroCopy != 6 ||
                    diagnostics.lightmapUploadCopied != 0 ||
                    diagnostics.lightmapUploadLayers != 17 ||
                    diagnostics.lightmapUploadSkippedLayers != 8 ||
                    diagnostics.lightmapAtlasCacheSets != 1) {
                    std::fprintf(stderr, "lightmap GPU atlas reserve mismatch\n");
                    exitCode = 1;
                }
            } else if (lightmapAtlasGrowTest) {
                if (frames < 2 || !diagnostics.lightmapAtlasEnabled ||
                    diagnostics.lightmapSets != 4 ||
                    diagnostics.lightmapAtlasCount != 1 ||
                    diagnostics.lightmapAtlasLayers != 8 ||
                    diagnostics.lightmapAtlasCapacity != 16 ||
                    diagnostics.lightmapAtlasUpdates != 0 ||
                    diagnostics.lightmapAtlasUpdatedLayers != 0 ||
                    diagnostics.lightmapAtlasSkippedLayers != 0 ||
                    diagnostics.lightmapTextureCreates != 2 ||
                    diagnostics.lightmapTextureUpdates != 0 ||
                    diagnostics.lightmapTextureReleases != 0 ||
                    diagnostics.lightmapUploadZeroCopy != 2 ||
                    diagnostics.lightmapUploadCopied != 0 ||
                    diagnostics.lightmapUploadLayers != 13 ||
                    diagnostics.lightmapUploadSkippedLayers != 0 ||
                    diagnostics.lightmapAtlasCacheSets != 1) {
                    std::fprintf(stderr, "lightmap GPU atlas grow mismatch\n");
                    exitCode = 1;
                }
            } else if (lightmapAtlasCompactTest) {
                if (frames < 3 || !diagnostics.lightmapAtlasEnabled ||
                    diagnostics.lightmapSets != 2 ||
                    diagnostics.lightmapAtlasCount != 1 ||
                    diagnostics.lightmapAtlasLayers != 5 ||
                    diagnostics.lightmapAtlasUpdates != 1 ||
                    diagnostics.lightmapAtlasUpdatedLayers != 5 ||
                    diagnostics.lightmapAtlasSkippedLayers != 0 ||
                    diagnostics.lightmapTextureCreates != 1 ||
                    diagnostics.lightmapTextureUpdates != 1 ||
                    diagnostics.lightmapTextureReleases != 0 ||
                    diagnostics.lightmapUploadZeroCopy != 6 ||
                    diagnostics.lightmapUploadCopied != 0 ||
                    diagnostics.lightmapUploadLayers != 10 ||
                    diagnostics.lightmapUploadSkippedLayers != 0) {
                    std::fprintf(stderr, "lightmap GPU atlas compact mismatch\n");
                    exitCode = 1;
                }
            } else if (lightmapAtlasAllocTest) {
                if (frames < 3 || !diagnostics.lightmapAtlasEnabled ||
                    diagnostics.lightmapSets != 3 ||
                    diagnostics.lightmapAtlasCount != 1 ||
                    diagnostics.lightmapAtlasLayers != 5 ||
                    diagnostics.lightmapAtlasUpdates != 1 ||
                    diagnostics.lightmapAtlasUpdatedLayers != 3 ||
                    diagnostics.lightmapAtlasSkippedLayers != 2 ||
                    diagnostics.lightmapTextureCreates != 1 ||
                    diagnostics.lightmapTextureUpdates != 1 ||
                    diagnostics.lightmapTextureReleases != 0 ||
                    diagnostics.lightmapUploadZeroCopy != 4 ||
                    diagnostics.lightmapUploadCopied != 0 ||
                    diagnostics.lightmapUploadLayers != 8 ||
                    diagnostics.lightmapUploadSkippedLayers != 2) {
                    std::fprintf(stderr, "lightmap GPU atlas alloc mismatch\n");
                    exitCode = 1;
                }
            } else if (lightmapAtlasReorderTest) {
                if (frames < 2 || !diagnostics.lightmapAtlasEnabled ||
                    diagnostics.lightmapSets != 3 ||
                    diagnostics.lightmapAtlasCount != 1 ||
                    diagnostics.lightmapAtlasLayers != 5 ||
                    diagnostics.lightmapAtlasUpdates != 0 ||
                    diagnostics.lightmapAtlasUpdatedLayers != 0 ||
                    diagnostics.lightmapAtlasSkippedLayers != 0 ||
                    diagnostics.lightmapTextureCreates != 1 ||
                    diagnostics.lightmapTextureUpdates != 0 ||
                    diagnostics.lightmapTextureReleases != 0 ||
                    diagnostics.lightmapUploadZeroCopy != 1 ||
                    diagnostics.lightmapUploadCopied != 0 ||
                    diagnostics.lightmapUploadLayers != 5 ||
                    diagnostics.lightmapUploadSkippedLayers != 0) {
                    std::fprintf(stderr, "lightmap GPU atlas reorder mismatch\n");
                    exitCode = 1;
                }
            } else {
                const std::uint64_t expectedUpdates = frames > 1 ? 1ull : 0ull;
                const std::uint64_t expectedUpdatedLayers = frames > 1 ? 3ull : 0ull;
                const std::uint64_t expectedSkippedLayers = frames > 1 ? 2ull : 0ull;
                if (!diagnostics.lightmapAtlasEnabled || diagnostics.lightmapSets != 3 ||
                    diagnostics.lightmapAtlasCount != 1 ||
                    diagnostics.lightmapAtlasLayers != 5 ||
                    diagnostics.lightmapAtlasUpdates != expectedUpdates ||
                    diagnostics.lightmapAtlasUpdatedLayers != expectedUpdatedLayers ||
                    diagnostics.lightmapAtlasSkippedLayers != expectedSkippedLayers ||
                    diagnostics.lightmapTextureCreates != 1 ||
                    diagnostics.lightmapTextureUpdates != expectedUpdates ||
                    diagnostics.lightmapTextureReleases != 0 ||
                    diagnostics.lightmapUploadZeroCopy != 1 + expectedUpdatedLayers ||
                    diagnostics.lightmapUploadCopied != 0 ||
                    diagnostics.lightmapUploadLayers != 5 + expectedUpdatedLayers ||
                    diagnostics.lightmapUploadSkippedLayers != expectedSkippedLayers) {
                    std::fprintf(stderr, "lightmap GPU atlas mismatch\n");
                    exitCode = 1;
                }
            }
        } else if (diagnostics.lightmapAtlasEnabled ||
                   diagnostics.lightmapAtlasCount != 0 ||
                   diagnostics.lightmapAtlasLayers != 0 ||
                   diagnostics.lightmapAtlasUpdates != 0 ||
                   diagnostics.lightmapAtlasUpdatedLayers != 0 ||
                   diagnostics.lightmapAtlasSkippedLayers != 0) {
            std::fprintf(stderr, "lightmap GPU atlas baseline mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapAliasTest) {
        std::printf("lightmap_gpu_alias sets=%u creates=%llu aliases=%llu releases=%llu\n",
                    diagnostics.lightmapSets,
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureAliases),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReleases));
        if (diagnostics.lightmapSets != 1 ||
            diagnostics.lightmapTextureCreates != 2 ||
            diagnostics.lightmapTextureAliases != 1 ||
            diagnostics.lightmapTextureReleases != 1) {
            std::fprintf(stderr, "lightmap GPU alias mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapAliasUpdateTest || lightmapAliasUpdateAllTest) {
        std::printf("lightmap_gpu_alias_update sets=%u creates=%llu updates=%llu reuses=%llu aliases=%llu "
                    "releases=%llu\n",
                    diagnostics.lightmapSets,
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureUpdates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReuses),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureAliases),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReleases));
        const bool duplicateUpdate = lightmapAliasUpdateAllTest;
        if (!lightmapAliasUpdateApplied || diagnostics.lightmapSets != 3 ||
            diagnostics.lightmapTextureCreates != 3 ||
            diagnostics.lightmapTextureUpdates != (duplicateUpdate ? 1u : 0u) ||
            diagnostics.lightmapTextureReuses != (duplicateUpdate ? 1u : 2u) ||
            diagnostics.lightmapTextureAliases != 1 ||
            diagnostics.lightmapTextureReleases != 0) {
            std::fprintf(stderr, "lightmap GPU alias update mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapAliasBudgetTest) {
        std::printf("lightmap_gpu_alias_budget sets=%u resident=%u resident_bytes=%llu "
                    "creates=%llu aliases=%llu pending_bytes=%llu\n",
                    diagnostics.lightmapSets, diagnostics.lightmapResidentSets,
                    static_cast<unsigned long long>(diagnostics.lightmapResidentBytes),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureAliases),
                    static_cast<unsigned long long>(diagnostics.lightmapResidentPendingBytes));
        if (diagnostics.lightmapSets != 3 ||
            diagnostics.lightmapResidentSets != 3 ||
            diagnostics.lightmapResidentBytes != 2624 ||
            diagnostics.lightmapTextureCreates != 2 ||
            diagnostics.lightmapTextureAliases != 1 ||
            diagnostics.lightmapResidentPendingBytes != 0) {
            std::fprintf(stderr, "lightmap GPU alias budget mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapTextureCacheTest) {
        std::printf("lightmap_gpu_texture_cache sets=%u creates=%llu hits=%llu "
                    "evictions=%llu releases=%llu cached=%u cached_bytes=%llu\n",
                    diagnostics.lightmapSets,
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCacheHits),
                    static_cast<unsigned long long>(
                        diagnostics.lightmapTextureCacheEvictions),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReleases),
                    diagnostics.lightmapTextureCacheSets,
                    static_cast<unsigned long long>(
                        diagnostics.lightmapTextureCacheBytes));
        if (diagnostics.lightmapSets != 3 ||
            diagnostics.lightmapTextureCreates != 2 ||
            diagnostics.lightmapTextureCacheHits != 1 ||
            diagnostics.lightmapTextureCacheEvictions != 0 ||
            diagnostics.lightmapTextureReleases != 0 ||
            diagnostics.lightmapTextureCacheSets != 1) {
            std::fprintf(stderr, "lightmap GPU texture cache mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapTextureCacheEvictionTest) {
        std::printf("lightmap_gpu_texture_cache_eviction sets=%u creates=%llu "
                    "hits=%llu evictions=%llu releases=%llu cached=%u cached_bytes=%llu\n",
                    diagnostics.lightmapSets,
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCacheHits),
                    static_cast<unsigned long long>(
                        diagnostics.lightmapTextureCacheEvictions),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReleases),
                    diagnostics.lightmapTextureCacheSets,
                    static_cast<unsigned long long>(
                        diagnostics.lightmapTextureCacheBytes));
        if (diagnostics.lightmapSets != 4 ||
            diagnostics.lightmapTextureCreates != 3 ||
            diagnostics.lightmapTextureCacheHits != 1 ||
            diagnostics.lightmapTextureCacheEvictions != 1 ||
            diagnostics.lightmapTextureReleases != 1 ||
            diagnostics.lightmapTextureCacheSets != 1 ||
            diagnostics.lightmapTextureCacheBytes != 1024) {
            std::fprintf(stderr, "lightmap GPU texture cache eviction mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapTextureCacheShrinkTest) {
        std::printf("lightmap_gpu_texture_cache_shrink sets=%u creates=%llu "
                    "hits=%llu evictions=%llu releases=%llu cached=%u cached_bytes=%llu\n",
                    diagnostics.lightmapSets,
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCacheHits),
                    static_cast<unsigned long long>(
                        diagnostics.lightmapTextureCacheEvictions),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReleases),
                    diagnostics.lightmapTextureCacheSets,
                    static_cast<unsigned long long>(
                        diagnostics.lightmapTextureCacheBytes));
        if (!lightmapTextureCacheShrunk || diagnostics.lightmapSets != 4 ||
            diagnostics.lightmapTextureCreates != 3 ||
            diagnostics.lightmapTextureCacheHits != 1 ||
            diagnostics.lightmapTextureCacheEvictions != 1 ||
            diagnostics.lightmapTextureReleases != 1 ||
            diagnostics.lightmapTextureCacheSets != 1 ||
            diagnostics.lightmapTextureCacheBytes != 1024) {
            std::fprintf(stderr, "lightmap GPU texture cache shrink mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapResidencyTest || lightmapResidencyRestoreTest) {
        std::uint32_t expectedResident = lightmapResidencyBudget;
        std::uint32_t expectedPending = 0;
        bool expectedStalled = false;
        bool checkByteStats = lightmapResidencyRestoreTest;
        std::uint64_t expectedResidentBytes = 0;
        std::uint64_t expectedPendingBytes = 0;
        if (lightmapResidencyRestoreTest) {
            const std::vector<hbg::asset::LightmapSet>& sets =
                bridge.scene().lightmapSets;
            std::vector<std::size_t> residentSets;
            residentSets.push_back(0);
            std::uint64_t selectedBytes =
                sets.empty() ? 0 : hbg::asset::lightmapSetUploadByteSize(sets[0]);
            const std::size_t maxResident =
                std::min<std::size_t>(lightmapResidencyBudget, sets.size());
            for (std::size_t index = 1;
                 index < sets.size() && residentSets.size() < maxResident; ++index) {
                const std::uint64_t setBytes =
                    hbg::asset::lightmapSetUploadByteSize(sets[index]);
                if (lightmapResidentByteBudget != 0) {
                    if (selectedBytes >= lightmapResidentByteBudget) {
                        break;
                    }
                    if (setBytes > lightmapResidentByteBudget - selectedBytes) {
                        continue;
                    }
                    selectedBytes += setBytes;
                }
                residentSets.push_back(index);
            }
            std::vector<bool> uploaded(residentSets.size(), false);
            expectedResident = 1;
            bool lastFrameSelected = false;
            for (std::uint32_t frameIndex = 0; frameIndex < frames; ++frameIndex) {
                std::uint64_t restoredBytes = 0;
                std::size_t restores = 0;
                bool selected = false;
                for (std::size_t position = 1; position < residentSets.size();
                     ++position) {
                    if (uploaded[position]) {
                        continue;
                    }
                    if (lightmapResidentUploadBudget != 0 &&
                        restores >= lightmapResidentUploadBudget) {
                        break;
                    }
                    const std::uint64_t setBytes =
                        hbg::asset::lightmapSetUploadByteSize(
                            sets[residentSets[position]]);
                    if (lightmapResidentUploadByteBudget != 0 &&
                        setBytes > lightmapResidentUploadByteBudget - restoredBytes) {
                        continue;
                    }
                    uploaded[position] = true;
                    ++expectedResident;
                    restoredBytes += setBytes;
                    ++restores;
                    selected = true;
                }
                lastFrameSelected = selected || frameIndex == 0;
            }
            const std::uint32_t inactiveResident =
                static_cast<std::uint32_t>(residentSets.size() - 1);
            expectedPending = inactiveResident - (expectedResident - 1);
            expectedStalled = frames > 1 && !lastFrameSelected && expectedPending > 0;
            if (checkByteStats && frames > 0) {
                for (std::size_t position = 0; position < residentSets.size();
                     ++position) {
                    const std::uint64_t bytes =
                        hbg::asset::lightmapSetUploadByteSize(
                            sets[residentSets[position]]);
                    if (position == 0 || uploaded[position]) {
                        expectedResidentBytes += bytes;
                    } else {
                        expectedPendingBytes += bytes;
                    }
                }
            }
        }
        std::printf("lightmap_resident sets=%u resident=%u budget=%u "
                    "resident_bytes_budget=%llu retention=%u\n",
                    diagnostics.lightmapSets, diagnostics.lightmapResidentSets,
                    diagnostics.lightmapResidentSetBudget,
                    static_cast<unsigned long long>(
                        diagnostics.lightmapResidentByteBudget),
                    diagnostics.lightmapResidentRetentionFrames);
        std::printf("lightmap_resident_uploads creates=%llu releases=%llu\n",
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(diagnostics.lightmapTextureReleases));
        std::printf("lightmap_resident_incremental uploads=%llu\n",
                    static_cast<unsigned long long>(
                        diagnostics.lightmapResidentIncrementalUploads));
        std::printf("lightmap_resident_bytes resident=%llu pending=%llu\n",
                    static_cast<unsigned long long>(diagnostics.lightmapResidentBytes),
                    static_cast<unsigned long long>(
                        diagnostics.lightmapResidentPendingBytes));
        std::printf("lightmap_resident_pending pending=%u restore_budget=%u "
                    "restore_bytes_budget=%llu restore_stalled=%d\n",
                    diagnostics.lightmapResidentPendingSets,
                    diagnostics.lightmapResidentUploadBudget,
                    static_cast<unsigned long long>(
                        diagnostics.lightmapResidentUploadByteBudget),
                    diagnostics.lightmapResidentRestoreStalled ? 1 : 0);
        const std::uint32_t expectedSetCount = lightmapResidencyFitTest ? 4u : 9u;
        if (diagnostics.lightmapSets != expectedSetCount ||
            diagnostics.lightmapResidentSets != expectedResident ||
            diagnostics.lightmapResidentSetBudget != lightmapResidencyBudget ||
            diagnostics.lightmapResidentPendingSets != expectedPending ||
            diagnostics.lightmapResidentUploadBudget != lightmapResidentUploadBudget ||
            diagnostics.lightmapResidentUploadByteBudget !=
                lightmapResidentUploadByteBudget ||
            diagnostics.lightmapResidentByteBudget != lightmapResidentByteBudget ||
            diagnostics.lightmapResidentRestoreStalled != expectedStalled ||
            (checkByteStats &&
             (diagnostics.lightmapResidentBytes != expectedResidentBytes ||
              diagnostics.lightmapResidentPendingBytes != expectedPendingBytes))) {
            std::fprintf(stderr, "lightmap residency mismatch\n");
            exitCode = 1;
        }
        if (diagnostics.lightmapTextureCreates != expectedResident ||
            diagnostics.lightmapTextureReleases != 0) {
            std::fprintf(stderr, "lightmap residency upload mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapResidencySwitchTest || lightmapResidencyRetentionExpiryTest) {
        const bool expiry = lightmapResidencyRetentionExpiryTest;
        const bool expired = expiry && frames >= 5;
        const bool retained = !expiry && lightmapResidentRetentionFrames != 0 &&
                              frames >= 2;
        const std::uint32_t expectedResident =
            expiry ? (expired ? 1u : 2u) : (retained ? 2u : 1u);
        const std::uint64_t expectedCreates =
            expiry ? (frames < 2 ? 1ull : 2ull)
                   : (frames < 2
                          ? 1ull
                          : (retained ? 2ull
                                      : static_cast<std::uint64_t>(frames)));
        const std::uint64_t expectedReleases =
            expiry ? (expired ? 1ull : 0ull)
                   : (frames < 2 ? 0ull
                                 : (retained
                                        ? 0ull
                                        : static_cast<std::uint64_t>(frames - 1)));
        std::printf("lightmap_resident sets=%u resident=%u budget=%u "
                    "resident_bytes_budget=%llu retention=%u\n",
                    diagnostics.lightmapSets, diagnostics.lightmapResidentSets,
                    diagnostics.lightmapResidentSetBudget,
                    static_cast<unsigned long long>(
                        diagnostics.lightmapResidentByteBudget),
                    diagnostics.lightmapResidentRetentionFrames);
        std::printf("lightmap_resident_uploads creates=%llu releases=%llu\n",
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(
                        diagnostics.lightmapTextureReleases));
        std::printf("lightmap_resident_pending pending=%u restore_stalled=%d\n",
                    diagnostics.lightmapResidentPendingSets,
                    diagnostics.lightmapResidentRestoreStalled ? 1 : 0);
        if (diagnostics.lightmapSets != 9 ||
            diagnostics.lightmapResidentSets != expectedResident ||
            diagnostics.lightmapResidentSetBudget != lightmapResidencyBudget ||
            diagnostics.lightmapResidentRetentionFrames !=
                lightmapResidentRetentionFrames ||
            diagnostics.lightmapResidentPendingSets != 0 ||
            diagnostics.lightmapResidentRestoreStalled ||
            diagnostics.lightmapTextureCreates != expectedCreates ||
            diagnostics.lightmapTextureReleases != expectedReleases) {
            std::fprintf(stderr, "lightmap residency switch mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapResidencyReorderTest) {
        const bool expired = frames >= 4;
        const std::uint32_t expectedResident = expired ? 1u : 2u;
        const std::uint64_t expectedReleases = expired ? 1ull : 0ull;
        std::printf("lightmap_resident sets=%u resident=%u budget=%u "
                    "resident_bytes_budget=%llu retention=%u\n",
                    diagnostics.lightmapSets, diagnostics.lightmapResidentSets,
                    diagnostics.lightmapResidentSetBudget,
                    static_cast<unsigned long long>(
                        diagnostics.lightmapResidentByteBudget),
                    diagnostics.lightmapResidentRetentionFrames);
        std::printf("lightmap_resident_uploads creates=%llu releases=%llu\n",
                    static_cast<unsigned long long>(diagnostics.lightmapTextureCreates),
                    static_cast<unsigned long long>(
                        diagnostics.lightmapTextureReleases));
        std::printf("lightmap_resident_pending pending=%u restore_stalled=%d\n",
                    diagnostics.lightmapResidentPendingSets,
                    diagnostics.lightmapResidentRestoreStalled ? 1 : 0);
        if (!lightmapReorderApplied || diagnostics.lightmapSets != 4 ||
            diagnostics.lightmapResidentSets != expectedResident ||
            diagnostics.lightmapResidentSetBudget != 1 ||
            diagnostics.lightmapResidentRetentionFrames != 2 ||
            diagnostics.lightmapResidentPendingSets != 0 ||
            diagnostics.lightmapResidentRestoreStalled ||
            diagnostics.lightmapTextureCreates != 2 ||
            diagnostics.lightmapTextureReleases != expectedReleases) {
            std::fprintf(stderr,
                         "lightmap residency reorder mismatch\n");
            exitCode = 1;
        }
    }
    if (lightmapSetCount > 8) {
        const std::uint32_t expectedGroups = (lightmapSetCount + 7u) / 8u;
        std::printf("lightmap_sets=%u lightmap_groups=%u lightmap_active_groups=%u\n",
                    diagnostics.lightmapSets, diagnostics.lightmapGroups,
                    diagnostics.lightmapActiveGroups);
        if (diagnostics.lightmapSets != lightmapSetCount ||
            diagnostics.lightmapGroups != expectedGroups) {
            std::fprintf(stderr, "lightmap set group mismatch: expected %u/%u got %u/%u\n",
                         lightmapSetCount, expectedGroups, diagnostics.lightmapSets,
                         diagnostics.lightmapGroups);
            exitCode = 1;
        }
        if (lightmapSparse &&
            (!diagnostics.deferred || diagnostics.lightmapActiveGroups != 1)) {
            std::fprintf(stderr,
                         "lightmap sparse group mismatch: deferred=%d active_groups=%u\n",
                         diagnostics.deferred ? 1 : 0, diagnostics.lightmapActiveGroups);
            exitCode = 1;
        }
    }
    if (staticCount > 0 || skinInstances > 0) {
        const hbg::ecs_render::BatchTableStats batchStats =
            ecsBatches ? ecsBatches->stats() : hbg::ecs_render::BatchTableStats{};
        const hbg::ecs_render::InstanceStoreStats storeStats =
            ecsStore ? ecsStore->stats() : hbg::ecs_render::InstanceStoreStats{};
        const double profileScale = profileFrames > 0 ? 1.0 / profileFrames : 0.0;
        std::printf("bench static=%u dynamic=%u skin=%u instances=%u visible=%u import_ms=%.1f "
                    "extract_ms=%.1f batch_ms=%.1f source_ms=%.1f avg_frame_ms=%.3f "
                    "steady_frame_ms=%.3f fps=%.1f avg_fps=%.1f cpu_submit_ms=%.3f "
                    "gpu_frame_ms=%.3f patch_ms=%.2f dirty_ms=%.2f update_ms=%.2f rebuild_ms=%.2f "
                    "render_ms=%.2f draw=%u passes=%u ecs_batches=%u visible_instances=%llu "
                    "batch_active=%u batch_capacity=%llu batch_gpu_bytes=%llu store_physical=%llu "
                    "store_used=%llu gpu_memory=%lld rt_memory=%lld\n",
                    staticCount, dynamic, skinInstances, instanceCount, visibleCount, importMs,
                    extractMs, batchMs,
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

    if (streamTest > 0 && streamer != nullptr) {
        std::string streamError;
        for (const std::string& name : streamer->chunkNames()) {
            if (streamer->state(name) == hbg::ecs_asset::SceneChunkState::Loaded &&
                !streamer->release(name, &streamError)) {
                std::fprintf(stderr, "stream chunk %s release failed: %s\n",
                             name.c_str(), streamError.c_str());
                exitCode = 1;
                break;
            }
        }
        if (ecsDirty != nullptr && ecsBuilder != nullptr && ecsSource != nullptr) {
            extractDirty(world.registry(), renderWorld, *ecsDirty);
            if (!ecsBuilder->update(renderWorld, *ecsDirty, &error)) {
                std::fprintf(stderr, "stream cleanup batch update failed: %s\n",
                             error.c_str());
                exitCode = 1;
            } else {
                ecsSource->rebuild();
                ecsDirty->endFrame();
            }
        }
        const hbg::ecs_asset::SceneStreamerStats streamStats = streamer->stats();
        const hbg::ecs_asset::AssetRegistryStats assetStats = assets.stats();
        std::printf("stream_cleanup entities=%zu live_slots=%zu\n", world.size(),
                    renderWorld.liveCount());
        std::printf("stream_cleanup_assets leases=%zu mesh_refs=%llu material_refs=%llu\n",
                    streamStats.assetLeases,
                    static_cast<unsigned long long>(assetStats.meshReferences),
                    static_cast<unsigned long long>(assetStats.materialReferences));
        if (streamLightmap) {
            if (!bridge.syncLightmaps(*streamer, &error)) {
                std::fprintf(stderr, "stream lightmap cleanup bridge sync failed: %s\n",
                             error.c_str());
                exitCode = 1;
            }
            std::printf("stream_cleanup_lightmaps sets=%zu color_layers=%zu\n",
                        streamer->lightmapSets().size(),
                        streamStats.lightmapLayers);
            if (!streamer->lightmapSets().empty() ||
                !bridge.scene().lightmapSets.empty() ||
                !bridge.scene().lightmaps.colors.empty()) {
                std::fprintf(stderr, "stream cleanup left live lightmaps\n");
                exitCode = 1;
            }
        }
        if (streamPack) {
            if (!bridge.sync(assets, renderWorld, &error)) {
                std::fprintf(stderr, "stream pack cleanup bridge sync failed: %s\n",
                             error.c_str());
                exitCode = 1;
            } else if (!renderer.materialSystem().sync(device.resources(), scene)) {
                std::fprintf(stderr, "stream pack cleanup material sync failed\n");
                exitCode = 1;
            } else {
                const hbg::render::MaterialSystemStats materialStats =
                    renderer.materialSystem().stats();
                std::printf("stream_cleanup_gpu mesh_uploads=%zu mesh_releases=%zu "
                            "material_releases=%zu texture_releases=%zu\n",
                            materialStats.meshUploads, materialStats.meshReleases,
                            materialStats.materialReleases, materialStats.textureReleases);
            }
        }
        if (world.size() != 0 || renderWorld.liveCount() != 0) {
            std::fprintf(stderr, "stream cleanup left live entities or slots\n");
            exitCode = 1;
        }
    }

    ecsObserver.reset();
    ecsDirty.reset();
    renderer.setDrawSource(nullptr);
    ecsSource.reset();
    ecsBuilder.reset();
    ecsBatches.reset();
    ecsAllocator.reset();
    if (debugUi) {
        debugUi->shutdown(device.resources());
        debugUi.reset();
    }
    if (ecsStore) {
        ecsStore->shutdown();
    }
    renderer.shutdown(device.resources());
    device.resources().flushPending(true);
    const std::size_t liveResources = device.resources().liveResourceCount();
    std::printf("resource-live live=%zu leaked=%d\n", liveResources, liveResources != 0 ? 1 : 0);
    if (liveResources != 0) {
        std::fprintf(stderr, "ResourceManager leak check failed: %zu live resources\n", liveResources);
        exitCode = 1;
    }
    device.shutdown();
    window.shutdown();
    return exitCode;
}
