#include "asset/gltf_loader.h"
#include "asset/material.h"
#include "ecs_asset/apv_bake_input.h"
#include "ecs_asset/sidecar.h"
#include "ecs_lighting/apv.h"
#include "ecs_lighting/apv_bake.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

struct Options {
    std::filesystem::path scene;
    std::filesystem::path sidecar;
    std::string volume;
    std::uint32_t jobs = 1;
    std::uint32_t samples = 0;
    std::uint32_t bounces = 0;
    std::uint32_t maxProbes = 0;
    bool setMaxProbes = false;
    std::uint32_t denoiseIterations = 0;
    float denoiseDistance = 0.0f;
    float denoiseStrength = 0.5f;
    bool setDenoiseIterations = false;
    bool setDenoiseDistance = false;
    bool setDenoiseStrength = false;
    bool probeOcclusion = false;
    bool setProbeOcclusion = false;
    bool force = false;
    bool validateOnly = false;
    bool useConstant = false;
    hbg::Vec3 constantColor{0.5f, 0.5f, 0.5f};
    hbg::Vec3 skyColor{0.5f, 0.5f, 0.5f};
    float skyIntensity = 1.0f;
};

void printUsage(const char* executable) {
    std::fprintf(stderr,
                 "usage: %s --scene <scene.gltf> --sidecar <scene.hdrp.json>\n"
                 "          [--volume <name>] [--jobs <N>] [--force] [--validate-only]\n"
                 "          [--samples <N>] [--bounces <N>] [--max-probes <N>]\n"
                 "          [--denoise-iterations <N>] [--denoise-distance <value>]\n"
                 "          [--denoise-strength <value>] [--probe-occlusion]\n"
                 "          [--sky-color <r,g,b>] [--sky-intensity <value>]\n"
                 "          [--constant-sh <r,g,b>]\n",
                 executable);
}

bool takeValue(const int argc, char** argv, int& index, const std::string& argument,
               const char* name, std::string& value) {
    const std::string prefix = std::string(name) + "=";
    if (argument == name) {
        if (index + 1 >= argc) {
            std::fprintf(stderr, "%s requires a value\n", name);
            return false;
        }
        value = argv[++index];
        return true;
    }
    if (argument.rfind(prefix, 0) == 0) {
        value = argument.substr(prefix.size());
        return !value.empty();
    }
    return false;
}

bool parseColor(const std::string& value, hbg::Vec3& color) {
    std::string normalized = value;
    std::replace(normalized.begin(), normalized.end(), ',', ' ');
    std::istringstream stream(normalized);
    hbg::Vec3 parsed;
    if (!(stream >> parsed.x >> parsed.y >> parsed.z)) {
        return false;
    }
    std::string extra;
    if (stream >> extra) {
        return false;
    }
    if (!std::isfinite(parsed.x) || !std::isfinite(parsed.y) ||
        !std::isfinite(parsed.z)) {
        return false;
    }
    color = parsed;
    return true;
}

std::string meshName(const hbg::asset::Mesh& mesh, const std::size_t index) {
    return mesh.name.empty() ? "mesh_" + std::to_string(index) : mesh.name;
}

void appendSceneMeshes(const hbg::render::RenderScene& scene, const std::string& prefix,
                       std::vector<hbg::ecs_asset::ApvStaticMeshSource>& sources,
                       std::unordered_map<std::string, std::size_t>& names) {
    for (std::size_t index = 0; index < scene.meshes.size(); ++index) {
        const hbg::asset::Mesh& mesh = scene.meshes[index];
        const std::string localName = meshName(mesh, index);
        const auto append = [&](const std::string& name) {
            if (name.empty() || names.find(name) != names.end()) {
                return;
            }
            names.emplace(name, sources.size());
            hbg::ecs_asset::ApvStaticMeshSource source;
            source.name = name;
            source.mesh = &mesh;
            source.solid = hbg::ecs_asset::isApvMeshClosed(mesh);
            sources.push_back(std::move(source));
        };
        if (!prefix.empty()) {
            append(prefix + "/" + localName);
        }
        append(localName);
    }
}

bool loadScene(const std::filesystem::path& path, hbg::render::RenderScene& scene,
               std::string& error) {
    hbg::asset::GltfLoadResult result = hbg::asset::GltfLoader::load(path);
    if (!result.ok()) {
        error = result.error;
        return false;
    }
    scene = std::move(*result.scene);
    return true;
}

bool addFallbackSceneGeometry(const hbg::render::RenderScene& scene,
                              std::vector<hbg::ecs_lighting::ApvBakeTriangle>& triangles,
                              std::size_t& instances) {
    std::vector<std::uint8_t> solidCache(scene.meshes.size(), 0);
    bool added = false;
    for (const hbg::render::RenderObject& object : scene.objects) {
        if (object.meshIndex >= scene.meshes.size() || object.skin.valid()) {
            continue;
        }
        const hbg::asset::Mesh& mesh = scene.meshes[object.meshIndex];
        if (mesh.hasSkin || mesh.hasMorphTargets()) {
            continue;
        }
        if (solidCache[object.meshIndex] == 0) {
            solidCache[object.meshIndex] =
                hbg::ecs_asset::isApvMeshClosed(mesh) ? 2u : 1u;
        }
        const bool solid = solidCache[object.meshIndex] == 2u;
        std::vector<hbg::ecs_lighting::ApvBakeTriangle> objectTriangles =
            hbg::ecs_asset::makeApvMeshTriangles(mesh, object.world, solid, nullptr,
                                                 &scene.materials);
        triangles.insert(triangles.end(), objectTriangles.begin(),
                         objectTriangles.end());
        ++instances;
        added = true;
    }
    return added;
}

std::string materialName(const hbg::asset::Material& material, const std::size_t index) {
    return material.name.empty() ? "material_" + std::to_string(index) : material.name;
}

std::string lowerAscii(std::string value) {
    for (char& character : value) {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    return value;
}

void appendSceneMaterials(const hbg::render::RenderScene& scene, const std::string& prefix,
                          std::unordered_map<std::string, const hbg::asset::Material*>& materials) {
    for (std::size_t index = 0; index < scene.materials.size(); ++index) {
        const hbg::asset::Material& material = scene.materials[index];
        const std::string localName = materialName(material, index);
        const auto append = [&](const std::string& name) {
            if (!name.empty()) {
                materials.emplace(name, &material);
                materials.emplace(lowerAscii(name), &material);
            }
        };
        if (!prefix.empty()) {
            append(prefix + "/" + localName);
        }
        append(localName);
    }
}

hbg::ecs_lighting::ApvBakeLight makeApvLight(const hbg::render::Light& light) {
    hbg::ecs_lighting::ApvBakeLight result;
    switch (light.type) {
    case hbg::render::LightType::Directional:
        result.type = hbg::ecs_lighting::ApvBakeLightType::Directional;
        break;
    case hbg::render::LightType::Point:
        result.type = hbg::ecs_lighting::ApvBakeLightType::Point;
        break;
    case hbg::render::LightType::Spot:
        result.type = hbg::ecs_lighting::ApvBakeLightType::Spot;
        break;
    case hbg::render::LightType::Area:
        result.type = hbg::ecs_lighting::ApvBakeLightType::Area;
        break;
    }
    result.color = light.color;
    result.intensity = light.intensity;
    result.range = light.range;
    result.innerConeAngle = light.innerConeAngle;
    result.outerConeAngle = light.outerConeAngle;
    result.world = light.world;
    result.areaWidth = light.areaWidth;
    result.areaHeight = light.areaHeight;
    result.occlusionMaskChannel = light.occlusionMaskChannel;
    switch (light.areaShape) {
    case hbg::render::LightAreaShape::Rectangle:
        result.areaShape = hbg::ecs_lighting::ApvBakeAreaShape::Rectangle;
        break;
    case hbg::render::LightAreaShape::Tube:
        result.areaShape = hbg::ecs_lighting::ApvBakeAreaShape::Tube;
        break;
    case hbg::render::LightAreaShape::Disc:
        result.areaShape = hbg::ecs_lighting::ApvBakeAreaShape::Disc;
        break;
    }
    return result;
}

void appendSceneLights(const hbg::render::RenderScene& scene,
                       std::vector<hbg::ecs_lighting::ApvBakeLight>& lights) {
    for (const hbg::render::Light& light : scene.lights) {
        lights.push_back(makeApvLight(light));
    }
}

} // namespace

int main(int argc, char** argv) {
    Options options;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        std::string value;
        if (argument == "--help" || argument == "-h") {
            printUsage(argv[0]);
            return 0;
        }
        if (takeValue(argc, argv, index, argument, "--scene", value)) {
            options.scene = value;
            continue;
        }
        if (takeValue(argc, argv, index, argument, "--sidecar", value)) {
            options.sidecar = value;
            continue;
        }
        if (takeValue(argc, argv, index, argument, "--volume", value)) {
            options.volume = value;
            continue;
        }
        if (takeValue(argc, argv, index, argument, "--jobs", value)) {
            const unsigned long parsed = std::strtoul(value.c_str(), nullptr, 10);
            if (parsed == 0) {
                std::fprintf(stderr, "--jobs must be greater than zero\n");
                return 2;
            }
            options.jobs = static_cast<std::uint32_t>(parsed);
            continue;
        }
        if (takeValue(argc, argv, index, argument, "--samples", value)) {
            const unsigned long parsed = std::strtoul(value.c_str(), nullptr, 10);
            if (parsed == 0) {
                std::fprintf(stderr, "--samples must be greater than zero\n");
                return 2;
            }
            options.samples = static_cast<std::uint32_t>(parsed);
            continue;
        }
        if (takeValue(argc, argv, index, argument, "--bounces", value)) {
            const unsigned long parsed = std::strtoul(value.c_str(), nullptr, 10);
            if (parsed == 0) {
                std::fprintf(stderr, "--bounces must be greater than zero\n");
                return 2;
            }
            options.bounces = static_cast<std::uint32_t>(parsed);
            continue;
        }
        if (takeValue(argc, argv, index, argument, "--max-probes", value)) {
            const unsigned long parsed = std::strtoul(value.c_str(), nullptr, 10);
            if (parsed == 0) {
                std::fprintf(stderr, "--max-probes must be greater than zero\n");
                return 2;
            }
            options.maxProbes = static_cast<std::uint32_t>(parsed);
            options.setMaxProbes = true;
            continue;
        }
        if (takeValue(argc, argv, index, argument, "--denoise-iterations", value)) {
            const unsigned long parsed = std::strtoul(value.c_str(), nullptr, 10);
            if (parsed > 8) {
                std::fprintf(stderr, "--denoise-iterations must be between 0 and 8\n");
                return 2;
            }
            options.denoiseIterations = static_cast<std::uint32_t>(parsed);
            options.setDenoiseIterations = true;
            continue;
        }
        if (takeValue(argc, argv, index, argument, "--denoise-distance", value)) {
            char* end = nullptr;
            const float parsed = std::strtof(value.c_str(), &end);
            if (end == value.c_str() || *end != '\0' || !std::isfinite(parsed) ||
                parsed < 0.0f) {
                std::fprintf(stderr, "--denoise-distance requires a finite non-negative value\n");
                return 2;
            }
            options.denoiseDistance = parsed;
            options.setDenoiseDistance = true;
            continue;
        }
        if (takeValue(argc, argv, index, argument, "--denoise-strength", value)) {
            char* end = nullptr;
            const float parsed = std::strtof(value.c_str(), &end);
            if (end == value.c_str() || *end != '\0' || !std::isfinite(parsed) ||
                parsed < 0.0f || parsed > 1.0f) {
                std::fprintf(stderr, "--denoise-strength requires a value in [0, 1]\n");
                return 2;
            }
            options.denoiseStrength = parsed;
            options.setDenoiseStrength = true;
            continue;
        }
        if (takeValue(argc, argv, index, argument, "--sky-color", value)) {
            if (!parseColor(value, options.skyColor)) {
                std::fprintf(stderr, "--sky-color requires three finite values\n");
                return 2;
            }
            continue;
        }
        if (takeValue(argc, argv, index, argument, "--sky-intensity", value)) {
            char* end = nullptr;
            const float parsed = std::strtof(value.c_str(), &end);
            if (end == value.c_str() || *end != '\0' || !std::isfinite(parsed) ||
                parsed < 0.0f) {
                std::fprintf(stderr, "--sky-intensity requires a finite non-negative value\n");
                return 2;
            }
            options.skyIntensity = parsed;
            continue;
        }
        if (takeValue(argc, argv, index, argument, "--constant-sh", value)) {
            if (!parseColor(value, options.constantColor)) {
                std::fprintf(stderr, "--constant-sh requires three finite values\n");
                return 2;
            }
            options.useConstant = true;
            continue;
        }
        if (argument == "--probe-occlusion") {
            options.probeOcclusion = true;
            options.setProbeOcclusion = true;
            continue;
        }
        if (argument == "--force") {
            options.force = true;
            continue;
        }
        if (argument == "--validate-only") {
            options.validateOnly = true;
            continue;
        }
        std::fprintf(stderr, "unknown option: %s\n", argument.c_str());
        printUsage(argv[0]);
        return 2;
    }

    if (options.sidecar.empty()) {
        printUsage(argv[0]);
        return 2;
    }
    if (!options.validateOnly && options.scene.empty()) {
        printUsage(argv[0]);
        return 2;
    }

    std::string error;
    hbg::ecs_asset::EcsSidecar sidecar;
    if (!hbg::ecs_asset::loadEcsSidecar(options.sidecar, sidecar, &error)) {
        std::fprintf(stderr, "failed to load sidecar: %s\n", error.c_str());
        return 1;
    }

    std::vector<const hbg::ecs_lighting::ApvVolumeDesc*> selected;
    if (options.volume.empty()) {
        for (const hbg::ecs_lighting::ApvVolumeDesc& desc : sidecar.apvVolumes) {
            selected.push_back(&desc);
        }
    } else {
        const auto it = std::find_if(
            sidecar.apvVolumes.begin(), sidecar.apvVolumes.end(),
            [&options](const hbg::ecs_lighting::ApvVolumeDesc& desc) {
                return desc.name == options.volume;
            });
        if (it == sidecar.apvVolumes.end()) {
            std::fprintf(stderr, "unknown APV volume: %s\n", options.volume.c_str());
            return 1;
        }
        selected.push_back(&*it);
    }
    if (selected.empty()) {
        std::fprintf(stderr, "sidecar contains no ecs.apvVolumes entries\n");
        return 1;
    }

    if (options.validateOnly) {
        for (const hbg::ecs_lighting::ApvVolumeDesc* desc : selected) {
            const std::filesystem::path output =
                desc->data.is_absolute() ? desc->data
                                         : options.sidecar.parent_path() / desc->data;
            hbg::ecs_lighting::ApvVolume volume;
            if (!hbg::ecs_lighting::loadApvVolume(output, volume, &error)) {
                std::fprintf(stderr, "failed to load '%s': %s\n", output.string().c_str(),
                             error.c_str());
                return 1;
            }
            if (!hbg::ecs_lighting::validateApvVolume(volume, &error) ||
                !hbg::ecs_lighting::validateApvVolumeDesc(*desc, volume, &error)) {
                std::fprintf(stderr, "invalid APV volume '%s': %s\n", output.string().c_str(),
                             error.c_str());
                return 1;
            }
            const std::uintmax_t bytes = std::filesystem::file_size(output);
            std::printf("apv_bake: validated '%s' cells=%u bricks=%u probes=%u bytes=%ju "
                        "hash=%016llx\n",
                        desc->name.c_str(), volume.header.cellCount,
                        volume.header.brickCount, volume.header.probeCount,
                        static_cast<std::uintmax_t>(bytes),
                        static_cast<unsigned long long>(volume.header.contentHash));
        }
        return 0;
    }

    hbg::render::RenderScene scene;
    if (!loadScene(options.scene, scene, error)) {
        std::fprintf(stderr, "failed to load scene: %s\n", error.c_str());
        return 1;
    }

    std::vector<std::unique_ptr<hbg::render::RenderScene>> packScenes;
    packScenes.reserve(sidecar.assetPacks.size());
    for (const hbg::ecs_asset::AssetPack& pack : sidecar.assetPacks) {
        const std::filesystem::path gltfPath =
            pack.gltf.is_absolute() ? pack.gltf : options.sidecar.parent_path() / pack.gltf;
        std::unique_ptr<hbg::render::RenderScene> packScene(new hbg::render::RenderScene());
        if (!loadScene(gltfPath, *packScene, error)) {
            std::fprintf(stderr, "failed to load asset pack '%s': %s\n", pack.name.c_str(),
                         error.c_str());
            return 1;
        }
        packScenes.push_back(std::move(packScene));
    }

    std::vector<hbg::ecs_asset::ApvStaticMeshSource> meshSources;
    std::unordered_map<std::string, std::size_t> meshNames;
    std::unordered_map<std::string, const hbg::asset::Material*> materialSources;
    appendSceneMeshes(scene, {}, meshSources, meshNames);
    appendSceneMaterials(scene, {}, materialSources);
    for (std::size_t index = 0; index < sidecar.assetPacks.size(); ++index) {
        appendSceneMeshes(*packScenes[index], sidecar.assetPacks[index].name, meshSources,
                          meshNames);
        appendSceneMaterials(*packScenes[index], sidecar.assetPacks[index].name,
                             materialSources);
    }

    hbg::ecs_lighting::ApvBakeLighting lighting;
    lighting.environment.skyColor = options.skyColor;
    lighting.environment.skyIntensity = options.skyIntensity;
    appendSceneLights(scene, lighting.lights);

    std::vector<hbg::ecs_lighting::ApvBakeTriangle> triangles;
    hbg::ecs_asset::ApvSceneGeometryStats geometryStats;
    std::vector<std::string> warnings;
    if (!hbg::ecs_asset::collectApvStaticGroupTriangles(
            sidecar, options.sidecar, meshSources, triangles, &geometryStats, &warnings,
            &error, &materialSources)) {
        std::fprintf(stderr, "failed to collect static geometry: %s\n", error.c_str());
        return 1;
    }
    for (const std::string& warning : warnings) {
        std::fprintf(stderr, "apv_bake: warning: %s\n", warning.c_str());
    }
    if (sidecar.instanceGroups.empty()) {
        std::size_t fallbackInstances = 0;
        if (addFallbackSceneGeometry(scene, triangles, fallbackInstances)) {
            geometryStats.instances += fallbackInstances;
            geometryStats.triangles = triangles.size();
            std::fprintf(stderr, "apv_bake: warning: no instanceGroups, using static scene "
                                 "objects\n");
        }
    }
    std::printf("apv_bake: staticGroups=%zu instances=%zu triangles=%zu lights=%zu\n",
                geometryStats.staticGroups, geometryStats.instances, triangles.size(),
                lighting.lights.size());

    hbg::ecs_lighting::ApvBvh bvh;
    bvh.build(std::move(triangles));

    bool wroteAny = false;
    bool skippedAny = false;
    for (const hbg::ecs_lighting::ApvVolumeDesc* desc : selected) {
        hbg::ecs_lighting::ApvVolumeDesc volumeDesc = *desc;
        if (options.samples != 0) {
            volumeDesc.bake.samplesPerProbe = options.samples;
        }
        if (options.bounces != 0) {
            volumeDesc.bake.indirectBounces = options.bounces;
        }
        if (options.setMaxProbes) {
            volumeDesc.bake.maxProbes = options.maxProbes;
        }
        if (options.setDenoiseIterations) {
            volumeDesc.bake.denoiseIterations = options.denoiseIterations;
        }
        if (options.setDenoiseDistance) {
            volumeDesc.bake.denoiseDistance = options.denoiseDistance;
        }
        if (options.setDenoiseStrength) {
            volumeDesc.bake.denoiseStrength = options.denoiseStrength;
        }
        if (options.setProbeOcclusion) {
            volumeDesc.bake.probeOcclusion = options.probeOcclusion;
        }
        const std::filesystem::path output =
            volumeDesc.data.is_absolute() ? volumeDesc.data
                                          : options.sidecar.parent_path() / volumeDesc.data;
        if (std::filesystem::exists(output) && !options.force) {
            std::printf("apv_bake: skipping '%s' because '%s' exists (use --force)\n",
                        volumeDesc.name.c_str(), output.string().c_str());
            skippedAny = true;
            continue;
        }

        const auto bakeBegin = std::chrono::steady_clock::now();
        hbg::ecs_lighting::ApvBakeResult bake;
        const bool baked =
            options.useConstant
                ? hbg::ecs_lighting::bakeApvPlacement(volumeDesc, bvh, options.constantColor,
                                                      bake, &error)
                : hbg::ecs_lighting::bakeApvVolume(volumeDesc, bvh, lighting, bake, &error);
        if (!baked) {
            std::fprintf(stderr, "failed to bake '%s': %s\n", volumeDesc.name.c_str(),
                         error.c_str());
            return 1;
        }
        if (bake.stats.rootBudgetExceeded) {
            std::fprintf(stderr,
                         "apv_bake: warning: '%s' root placement needs %u probes, over "
                         "maxProbes=%u\n",
                         volumeDesc.name.c_str(), bake.stats.probes,
                         volumeDesc.bake.maxProbes);
        } else if (bake.stats.budgetLimited) {
            std::fprintf(stderr,
                         "apv_bake: warning: '%s' subdivision stopped at maxProbes=%u\n",
                         volumeDesc.name.c_str(), volumeDesc.bake.maxProbes);
        }

        if (!output.parent_path().empty()) {
            std::error_code createError;
            std::filesystem::create_directories(output.parent_path(), createError);
            if (createError) {
                std::fprintf(stderr, "failed to create output directory '%s': %s\n",
                             output.parent_path().string().c_str(),
                             createError.message().c_str());
                return 1;
            }
        }
        if (!hbg::ecs_lighting::writeApvVolume(output, bake.volume, &error)) {
            std::fprintf(stderr, "failed to write '%s': %s\n", output.string().c_str(),
                         error.c_str());
            return 1;
        }

        hbg::ecs_lighting::ApvVolume loaded;
        if (!hbg::ecs_lighting::loadApvVolume(output, loaded, &error) ||
            !hbg::ecs_lighting::validateApvVolumeDesc(volumeDesc, loaded, &error)) {
            std::fprintf(stderr, "failed to validate '%s': %s\n", output.string().c_str(),
                         error.c_str());
            return 1;
        }
        const auto bakeEnd = std::chrono::steady_clock::now();
        const double bakeMilliseconds =
            std::chrono::duration<double, std::milli>(bakeEnd - bakeBegin).count();
        const std::uintmax_t bytes = std::filesystem::file_size(output);

        std::printf(
            "apv_bake: baked '%s' cells=%u bricks=%u probes=%u unique=%u valid=%u "
            "invalid=%u dilated=%u denoised=%u denoiseSamples=%llu offsets=%u sharedSlots=%u lightSamples=%llu "
            "pathRays=%llu shadowRays=%llu skyOcclusionRays=%llu skyOcclusionProbes=%u "
            "probeOcclusionRays=%llu probeOcclusionProbes=%u "
            "emissiveHits=%u bytes=%ju hash=%016llx time_ms=%.1f\n",
            volumeDesc.name.c_str(), bake.stats.cells, bake.stats.bricks, bake.stats.probes,
            bake.stats.uniqueProbes, bake.stats.validProbes, bake.stats.invalidProbes,
            bake.stats.dilatedProbes, bake.stats.denoisedProbes,
            static_cast<unsigned long long>(bake.stats.denoiseSamples), bake.stats.offsetProbes,
            bake.stats.sharedProbeSlots,
            static_cast<unsigned long long>(bake.stats.lightSamples),
            static_cast<unsigned long long>(bake.stats.pathRays),
            static_cast<unsigned long long>(bake.stats.shadowRays),
            static_cast<unsigned long long>(bake.stats.skyOcclusionRays),
            bake.stats.skyOcclusionProbes,
            static_cast<unsigned long long>(bake.stats.probeOcclusionRays),
            bake.stats.probeOcclusionProbes, bake.stats.emissiveHits,
            static_cast<std::uintmax_t>(bytes),
            static_cast<unsigned long long>(loaded.header.contentHash), bakeMilliseconds);
        wroteAny = true;
    }

    if (!wroteAny && !skippedAny) {
        std::fprintf(stderr, "apv_bake: no volumes were written\n");
        return 1;
    }
    (void)options.jobs;
    return 0;
}
