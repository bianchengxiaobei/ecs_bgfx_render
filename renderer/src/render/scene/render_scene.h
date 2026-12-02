#pragma once

#include "asset/lightmap.h"
#include "asset/material.h"
#include "asset/mesh.h"
#include "asset/texture_loader.h"
#include "core/bounds.h"
#include "core/math.h"
#include "render/atmosphere/local_fog_volume.h"
#include "render/lighting/apv_gpu.h"
#include "render/scene/decal.h"
#include "render/scene/light.h"
#include "render/scene/planar_light.h"
#include "render/scene/reflection_probe.h"
#include "render/scene/render_object.h"
#include "render/scene/sprite.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace hbg::render {

struct Camera {
    enum class Projection : uint8_t { Perspective, Orthographic };

    std::string name;
    Projection projection = Projection::Perspective;
    Mat4 world = Mat4::identity();
    float yfov = 1.0471975512f;
    float aspect = 1.7777778f;
    float nearClip = 0.1f;
    float farClip = 1000.0f;
    float xmag = 1.0f;
    float ymag = 1.0f;
    Vec4 clearColor{0.0627f, 0.0627f, 0.0941f, 1.0f};
};

struct RenderScene {
    std::string sourcePath;
    std::vector<asset::Mesh> meshes;
    std::vector<std::uint64_t> meshIds;
    std::vector<asset::Material> materials;
    std::vector<std::uint64_t> materialIds;
    std::vector<asset::ImageAsset> images;
    std::vector<std::uint64_t> imageIds;
    std::vector<std::uint64_t> imageRevisions;
    std::vector<RenderObject> objects;
    std::vector<Sprite> sprites;
    std::array<PlanarLightStyle, kMaxPlanarLightStyles> planarLightStyles{};
    std::vector<PlanarLight> planarLights;
    std::vector<PlanarLightVertex> planarLightVertices;
    std::vector<std::uint32_t> planarLightIndices;
    std::vector<PlanarShadowCaster> planarShadowCasters;
    std::vector<Vec2> planarShadowPoints;
    std::vector<Light> lights;
    std::vector<LocalFogVolume> localFogVolumes;
    std::vector<Decal> decals;
    std::vector<ReflectionProbe> probes;
    std::vector<Camera> cameras;
    asset::LightmapSet lightmaps;
    std::vector<asset::LightmapSet> lightmapSets;
    std::vector<ApvGpuVolume> apvVolumes;
    Bounds bounds;
    std::uint64_t assetRevision = 0;
    std::uint64_t lightmapRevision = 0;
    std::uint64_t apvRevision = 0;

    void recomputeBounds();
};

} // namespace hbg::render
