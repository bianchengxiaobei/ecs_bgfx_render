#include "ecs_asset/sidecar.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <fstream>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

namespace hbg::ecs_asset {
namespace {

using json = nlohmann::json;

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

ecs::MotionVectorGenerationMode parseMotionMode(std::string_view value) {
    if (value == "camera") {
        return ecs::MotionVectorGenerationMode::Camera;
    }
    if (value == "forceNoMotion" || value == "force_no_motion") {
        return ecs::MotionVectorGenerationMode::ForceNoMotion;
    }
    return ecs::MotionVectorGenerationMode::Object;
}

ecs::ShadowCastingMode parseShadowMode(std::string_view value) {
    if (value == "off") {
        return ecs::ShadowCastingMode::Off;
    }
    if (value == "twoSided" || value == "two_sided") {
        return ecs::ShadowCastingMode::TwoSided;
    }
    if (value == "shadowsOnly" || value == "shadows_only") {
        return ecs::ShadowCastingMode::ShadowsOnly;
    }
    return ecs::ShadowCastingMode::On;
}

bool parseFilter(const json& value, ecs::RenderFilterSettings& filter, std::string* error) {
    if (!value.is_object()) {
        return setError(error, "instanceGroups[].filter must be an object");
    }

    if (const auto it = value.find("layer"); it != value.end()) {
        if (!it->is_number_integer()) {
            return setError(error, "filter.layer must be an integer");
        }
        filter.layer = it->get<std::int32_t>();
    }
    if (const auto it = value.find("renderingLayerMask"); it != value.end()) {
        if (!it->is_number_unsigned()) {
            return setError(error, "filter.renderingLayerMask must be an unsigned integer");
        }
        filter.renderingLayerMask = it->get<std::uint32_t>();
    }
    if (const auto it = value.find("motion"); it != value.end()) {
        if (!it->is_string()) {
            return setError(error, "filter.motion must be a string");
        }
        filter.motionMode = parseMotionMode(it->get<std::string>());
    }
    if (const auto it = value.find("shadowCasting"); it != value.end()) {
        if (!it->is_string()) {
            return setError(error, "filter.shadowCasting must be a string");
        }
        filter.shadowCastingMode = parseShadowMode(it->get<std::string>());
    }
    if (const auto it = value.find("receiveShadows"); it != value.end()) {
        if (!it->is_boolean()) {
            return setError(error, "filter.receiveShadows must be a boolean");
        }
        filter.receiveShadows = it->get<bool>();
    }
    if (const auto it = value.find("staticShadowCaster"); it != value.end()) {
        if (!it->is_boolean()) {
            return setError(error, "filter.staticShadowCaster must be a boolean");
        }
        filter.staticShadowCaster = it->get<bool>();
    }

    return true;
}

bool parseLightmaps(const json& ecs, EcsSidecar& sidecar, std::string* error) {
    const auto lightmaps = ecs.find("lightmaps");
    if (lightmaps == ecs.end()) {
        return true;
    }
    if (!lightmaps->is_array()) {
        return setError(error, "ecs.lightmaps must be an array");
    }

    for (std::size_t index = 0; index < lightmaps->size(); ++index) {
        const json& value = (*lightmaps)[index];
        if (!value.is_object()) {
            return setError(error, "ecs.lightmaps entries must be objects");
        }
        asset::LightmapSource source;
        if (const auto it = value.find("name"); it != value.end()) {
            if (!it->is_string()) {
                return setError(error, "lightmaps[].name must be a string");
            }
            source.name = it->get<std::string>();
        }
        if (const auto it = value.find("file"); it != value.end()) {
            if (!it->is_string()) {
                return setError(error, "lightmaps[].file must be a string");
            }
            source.file = std::filesystem::path(it->get<std::string>());
        }
        const auto parseOptionalPath = [&](const char* key, std::filesystem::path& path) {
            const auto it = value.find(key);
            if (it == value.end()) {
                return true;
            }
            if (!it->is_string()) {
                return setError(error, "lightmaps[]." + std::string(key) +
                                           " must be a string");
            }
            path = std::filesystem::path(it->get<std::string>());
            if (path.empty()) {
                return setError(error, "lightmaps[]." + std::string(key) +
                                           " must not be empty");
            }
            return true;
        };
        if (!parseOptionalPath("direction", source.direction) ||
            !parseOptionalPath("shadowMask", source.shadowMask)) {
            return false;
        }
        if (source.file.empty()) {
            return setError(error, "lightmaps[] requires a file");
        }
        if (source.name.empty()) {
            source.name = "lightmap" + std::to_string(index);
        }
        sidecar.lightmaps.push_back(std::move(source));
    }
    return true;
}

bool parseLightmapAssignment(const json& value, InstanceGroup& group, std::string* error) {
    if (value.is_boolean() && !value.get<bool>()) {
        group.hasLightmap = false;
        return true;
    }
    if (!value.is_object()) {
        return setError(error, "instanceGroups[].lightmap must be an object or false");
    }

    group.hasLightmap = true;
    if (const auto it = value.find("index"); it != value.end()) {
        if (!it->is_number_unsigned()) {
            return setError(error, "instanceGroups[].lightmap.index must be an unsigned integer");
        }
        group.lightmapIndex = it->get<std::uint32_t>();
    }
    if (const auto it = value.find("st"); it != value.end()) {
        if (!it->is_array() || it->size() != 4) {
            return setError(error, "instanceGroups[].lightmap.st must contain four numbers");
        }
        std::array<float, 4> values{};
        for (std::size_t component = 0; component < 4; ++component) {
            if (!(*it)[component].is_number()) {
                return setError(error, "instanceGroups[].lightmap.st must contain four numbers");
            }
            values[component] = (*it)[component].get<float>();
            if (!std::isfinite(values[component])) {
                return setError(error, "instanceGroups[].lightmap.st must be finite");
            }
        }
        group.lightmapST = Vec4(values[0], values[1], values[2], values[3]);
    }
    return true;
}

bool parseSH(const json& value, ecs::SHCoefficients& sh, std::string* error,
             const std::string& fieldName) {
    if (!value.is_array()) {
        return setError(error, fieldName + " must be an array");
    }

    if (value.size() == 3) {
        std::array<std::array<float, 9>, 3> coefficients{};
        for (std::size_t channel = 0; channel < 3; ++channel) {
            if (!value[channel].is_array() || value[channel].size() != 9) {
                return setError(error, fieldName +
                                           " raw coefficients must contain three arrays of nine numbers");
            }
            for (std::size_t index = 0; index < 9; ++index) {
                const json& component = value[channel][index];
                if (!component.is_number()) {
                    return setError(error, fieldName +
                                               " raw coefficients must contain only numbers");
                }
                coefficients[channel][index] = component.get<float>();
                if (!std::isfinite(coefficients[channel][index])) {
                    return setError(error, fieldName + " raw coefficients must be finite");
                }
            }
        }
        sh = ecs_lighting::packUnitySHCoefficients(coefficients);
        return true;
    }

    if (value.size() != 7 && value.size() != 8) {
        return setError(error, fieldName +
                                   " must contain 7 packed vec4 values or 3x9 raw coefficients");
    }

    ecs::SHCoefficients parsed;
    for (std::size_t index = 0; index < value.size(); ++index) {
        if (!value[index].is_array() || value[index].size() != 4) {
            return setError(error, fieldName + " packed values must contain four numbers each");
        }
        Vec4& component = parsed.sh[index];
        for (std::size_t componentIndex = 0; componentIndex < 4; ++componentIndex) {
            if (!value[index][componentIndex].is_number()) {
                return setError(error, fieldName + " packed values must contain only numbers");
            }
            float* destination = nullptr;
            switch (componentIndex) {
            case 0:
                destination = &component.x;
                break;
            case 1:
                destination = &component.y;
                break;
            case 2:
                destination = &component.z;
                break;
            default:
                destination = &component.w;
                break;
            }
            *destination = value[index][componentIndex].get<float>();
            if (!std::isfinite(*destination)) {
                return setError(error, fieldName + " packed values must be finite");
            }
        }
    }
    if (value.size() == 7) {
        parsed.sh[7] = Vec4(1.0f, 1.0f, 1.0f, 1.0f);
    }
    sh = parsed;
    return true;
}

bool parseAssetPacks(const json& ecs, EcsSidecar& sidecar, std::string* error) {
    const auto packs = ecs.find("assetPacks");
    if (packs == ecs.end()) {
        return true;
    }
    if (!packs->is_array()) {
        return setError(error, "ecs.assetPacks must be an array");
    }

    for (const json& value : *packs) {
        if (!value.is_object()) {
            return setError(error, "ecs.assetPacks entries must be objects");
        }
        AssetPack pack;
        if (const auto it = value.find("name"); it != value.end() && it->is_string()) {
            pack.name = it->get<std::string>();
        }
        if (const auto it = value.find("gltf"); it != value.end() && it->is_string()) {
            pack.gltf = std::filesystem::path(it->get<std::string>());
        }
        if (pack.name.empty()) {
            return setError(error, "assetPacks[].name is required");
        }
        if (pack.gltf.empty()) {
            return setError(error, "assetPacks[].gltf is required");
        }
        const bool duplicate = std::any_of(
            sidecar.assetPacks.begin(), sidecar.assetPacks.end(),
            [&pack](const AssetPack& existing) { return existing.name == pack.name; });
        if (duplicate) {
            return setError(error, "assetPacks contains duplicate name: " + pack.name);
        }
        sidecar.assetPacks.push_back(std::move(pack));
    }
    return true;
}

bool parseProbeVolumes(const json& ecs, EcsSidecar& sidecar, std::string* error) {
    const auto volumes = ecs.find("probeVolumes");
    if (volumes == ecs.end()) {
        return true;
    }
    if (!volumes->is_array()) {
        return setError(error, "ecs.probeVolumes must be an array");
    }

    const auto parseVec3 = [&](const json& value, Vec3& result, const std::string& field,
                               const std::string& name) {
        if (!value.is_array() || value.size() != 3) {
            return setError(error, "probeVolumes[]." + field +
                                       " must contain three numbers for '" + name + "'");
        }
        std::array<float*, 3> components{&result.x, &result.y, &result.z};
        for (std::size_t component = 0; component < 3; ++component) {
            if (!value[component].is_number()) {
                return setError(error, "probeVolumes[]." + field +
                                           " must contain only numbers for '" + name + "'");
            }
            *components[component] = value[component].get<float>();
            if (!std::isfinite(*components[component])) {
                return setError(error, "probeVolumes[]." + field +
                                           " must be finite for '" + name + "'");
            }
        }
        return true;
    };

    for (const json& value : *volumes) {
        if (!value.is_object()) {
            return setError(error, "ecs.probeVolumes entries must be objects");
        }
        ecs_lighting::LightProbeVolume volume;
        const auto name = value.find("name");
        if (name == value.end() || !name->is_string() || name->get<std::string>().empty()) {
            return setError(error, "probeVolumes[] requires a non-empty name");
        }
        volume.name = name->get<std::string>();
        const auto min = value.find("min");
        const auto max = value.find("max");
        const auto resolution = value.find("resolution");
        const auto shValues = value.find("sh");
        if (min == value.end() || max == value.end() || resolution == value.end() ||
            shValues == value.end()) {
            return setError(error, "probeVolumes[] requires min, max, resolution, and sh for '" +
                                       volume.name + "'");
        }
        if (!parseVec3(*min, volume.min, "min", volume.name) ||
            !parseVec3(*max, volume.max, "max", volume.name)) {
            return false;
        }
        if (!resolution->is_array() || resolution->size() != 3) {
            return setError(error, "probeVolumes[].resolution must contain three unsigned integers for '" +
                                       volume.name + "'");
        }
        for (std::size_t axis = 0; axis < 3; ++axis) {
            if (!(*resolution)[axis].is_number_unsigned()) {
                return setError(error, "probeVolumes[].resolution must contain three unsigned integers for '" +
                                           volume.name + "'");
            }
            volume.resolution[axis] = (*resolution)[axis].get<std::uint32_t>();
        }
        if (!shValues->is_array()) {
            return setError(error, "probeVolumes[].sh must be an array for '" + volume.name + "'");
        }
        const std::uint64_t expected =
            static_cast<std::uint64_t>(volume.resolution[0]) * volume.resolution[1] *
            volume.resolution[2];
        if (expected != shValues->size()) {
            return setError(error, "probeVolumes[].sh requires " + std::to_string(expected) +
                                       " SH entries for '" + volume.name + "'");
        }
        volume.sh.reserve(shValues->size());
        for (std::size_t index = 0; index < shValues->size(); ++index) {
            ecs::SHCoefficients sh;
            if (!parseSH((*shValues)[index], sh, error,
                         "probeVolumes[].sh[" + std::to_string(index) + "]")) {
                return false;
            }
            volume.sh.push_back(sh);
        }
        if (!ecs_lighting::validateLightProbeVolume(volume, error)) {
            return false;
        }
        const bool duplicate = std::any_of(
            sidecar.probeVolumes.begin(), sidecar.probeVolumes.end(),
            [&volume](const ecs_lighting::LightProbeVolume& existing) {
                return existing.name == volume.name;
            });
        if (duplicate) {
            return setError(error, "probeVolumes contains duplicate name: " + volume.name);
        }
        sidecar.probeVolumes.push_back(std::move(volume));
    }
    return true;
}

bool parseApvVolumes(const json& ecs, EcsSidecar& sidecar, std::string* error) {
    const auto volumes = ecs.find("apvVolumes");
    if (volumes == ecs.end()) {
        return true;
    }
    if (!volumes->is_array()) {
        return setError(error, "ecs.apvVolumes must be an array");
    }

    const auto parseVec3 = [&](const json& value, Vec3& result, const std::string& field,
                               const std::string& name) {
        if (!value.is_array() || value.size() != 3) {
            return setError(error, "apvVolumes[]." + field +
                                       " must contain three numbers for '" + name + "'");
        }
        std::array<float*, 3> components{&result.x, &result.y, &result.z};
        for (std::size_t component = 0; component < 3; ++component) {
            if (!value[component].is_number()) {
                return setError(error, "apvVolumes[]." + field +
                                           " must contain only numbers for '" + name + "'");
            }
            *components[component] = value[component].get<float>();
            if (!std::isfinite(*components[component])) {
                return setError(error, "apvVolumes[]." + field +
                                           " must be finite for '" + name + "'");
            }
        }
        return true;
    };

    for (const json& value : *volumes) {
        if (!value.is_object()) {
            return setError(error, "ecs.apvVolumes entries must be objects");
        }

        ecs_lighting::ApvVolumeDesc desc;
        const auto name = value.find("name");
        if (name == value.end() || !name->is_string() ||
            name->get<std::string>().empty()) {
            return setError(error, "apvVolumes[] requires a non-empty name");
        }
        desc.name = name->get<std::string>();

        const auto data = value.find("data");
        if (data == value.end() || !data->is_string() ||
            data->get<std::string>().empty()) {
            return setError(error, "apvVolumes[] requires a non-empty data path for '" +
                                       desc.name + "'");
        }
        desc.data = std::filesystem::path(data->get<std::string>());

        const auto min = value.find("min");
        const auto max = value.find("max");
        const auto minDistance = value.find("minDistanceBetweenProbes");
        const auto levels = value.find("simplificationLevels");
        if (min == value.end() || max == value.end() || minDistance == value.end() ||
            levels == value.end()) {
            return setError(error, "apvVolumes[] requires min, max, "
                                   "minDistanceBetweenProbes, and simplificationLevels for '" +
                                       desc.name + "'");
        }
        if (!parseVec3(*min, desc.min, "min", desc.name) ||
            !parseVec3(*max, desc.max, "max", desc.name)) {
            return false;
        }
        if (desc.max.x <= desc.min.x || desc.max.y <= desc.min.y ||
            desc.max.z <= desc.min.z) {
            return setError(error, "apvVolumes[] max must be greater than min on every axis for '" +
                                       desc.name + "'");
        }
        if (!minDistance->is_number()) {
            return setError(error, "apvVolumes[].minDistanceBetweenProbes must be a number for '" +
                                       desc.name + "'");
        }
        desc.minDistanceBetweenProbes = minDistance->get<float>();
        if (!std::isfinite(desc.minDistanceBetweenProbes) ||
            desc.minDistanceBetweenProbes <= 0.0f) {
            return setError(error, "apvVolumes[].minDistanceBetweenProbes must be finite and "
                                   "greater than zero for '" +
                                       desc.name + "'");
        }
        if (!levels->is_number_unsigned()) {
            return setError(error, "apvVolumes[].simplificationLevels must be an unsigned "
                                   "integer for '" +
                                       desc.name + "'");
        }
        desc.simplificationLevels = levels->get<std::uint32_t>();
        if (desc.simplificationLevels < 2 || desc.simplificationLevels > 5) {
            return setError(error, "apvVolumes[].simplificationLevels must be between 2 and 5 "
                                   "for '" +
                                       desc.name + "'");
        }

        if (const auto offset = value.find("probeOffset"); offset != value.end()) {
            if (!parseVec3(*offset, desc.probeOffset, "probeOffset", desc.name)) {
                return false;
            }
        }
        if (const auto shBands = value.find("shBands"); shBands != value.end()) {
            if (!shBands->is_number_unsigned()) {
                return setError(error, "apvVolumes[].shBands must be an unsigned integer for '" +
                                           desc.name + "'");
            }
            desc.shBands = shBands->get<std::uint32_t>();
            if (desc.shBands != 1 && desc.shBands != 2) {
                return setError(error, "apvVolumes[].shBands must be 1 or 2 for '" +
                                           desc.name + "'");
            }
        }
        if (const auto sampling = value.find("sampling"); sampling != value.end()) {
            if (!sampling->is_string()) {
                return setError(error, "apvVolumes[].sampling must be a string for '" +
                                           desc.name + "'");
            }
            const std::string mode = sampling->get<std::string>();
            if (mode == "instance") {
                desc.sampling = ecs_lighting::ApvSamplingMode::Instance;
            } else if (mode == "pixel") {
                desc.sampling = ecs_lighting::ApvSamplingMode::Pixel;
            } else {
                return setError(error, "apvVolumes[].sampling has an unknown value for '" +
                                           desc.name + "'");
            }
        }
        if (const auto sky = value.find("sky"); sky != value.end()) {
            if (!sky->is_string()) {
                return setError(error, "apvVolumes[].sky must be a string for '" +
                                           desc.name + "'");
            }
            const std::string mode = sky->get<std::string>();
            if (mode == "baked") {
                desc.sky = ecs_lighting::ApvSkyMode::Baked;
            } else if (mode == "occlusion") {
                desc.sky = ecs_lighting::ApvSkyMode::Occlusion;
            } else {
                return setError(error, "apvVolumes[].sky has an unknown value for '" +
                                           desc.name + "'");
            }
        }
        if (const auto bands = value.find("skyOcclusionBands"); bands != value.end()) {
            if (!bands->is_number_unsigned()) {
                return setError(error, "apvVolumes[].skyOcclusionBands must be an unsigned "
                                       "integer for '" +
                                           desc.name + "'");
            }
            desc.skyOcclusionBands = bands->get<std::uint32_t>();
            if (desc.skyOcclusionBands != 1) {
                return setError(error, "apvVolumes[].skyOcclusionBands must be 1 for '" +
                                           desc.name + "'");
            }
        }
        if (const auto fallback = value.find("fallback"); fallback != value.end()) {
            if (fallback->is_string()) {
                const std::string mode = fallback->get<std::string>();
                if (mode == "ambient") {
                    desc.fallback = ecs_lighting::ApvFallbackMode::Ambient;
                } else if (mode == "volume") {
                    desc.fallback = ecs_lighting::ApvFallbackMode::Volume;
                } else {
                    return setError(error, "apvVolumes[].fallback has an unknown value for '" +
                                               desc.name + "'");
                }
            } else if (fallback->is_object()) {
                const auto mode = fallback->find("mode");
                if (mode == fallback->end() || !mode->is_string()) {
                    return setError(error, "apvVolumes[].fallback.mode is required for '" +
                                               desc.name + "'");
                }
                const std::string modeValue = mode->get<std::string>();
                if (modeValue == "ambient") {
                    desc.fallback = ecs_lighting::ApvFallbackMode::Ambient;
                } else if (modeValue == "volume") {
                    desc.fallback = ecs_lighting::ApvFallbackMode::Volume;
                } else {
                    return setError(error, "apvVolumes[].fallback.mode has an unknown value for '" +
                                               desc.name + "'");
                }
                if (const auto volume = fallback->find("fallbackVolume");
                    volume != fallback->end()) {
                    if (!volume->is_string() || volume->get<std::string>().empty()) {
                        return setError(error, "apvVolumes[].fallback.fallbackVolume must be a "
                                               "non-empty string for '" +
                                                   desc.name + "'");
                    }
                    desc.fallbackVolume = volume->get<std::string>();
                }
            } else {
                return setError(error, "apvVolumes[].fallback must be a string or object for '" +
                                           desc.name + "'");
            }
        }
        if (desc.fallback == ecs_lighting::ApvFallbackMode::Volume &&
            desc.fallbackVolume.empty()) {
            return setError(error, "apvVolumes[].fallback requires fallbackVolume for volume mode "
                                   "for '" +
                                       desc.name + "'");
        }

        if (const auto bake = value.find("bake"); bake != value.end()) {
            if (!bake->is_object()) {
                return setError(error, "apvVolumes[].bake must be an object for '" +
                                           desc.name + "'");
            }
            const auto parseUnsigned = [&](const char* key, std::uint32_t& destination) {
                const auto it = bake->find(key);
                if (it == bake->end()) {
                    return true;
                }
                if (!it->is_number_unsigned()) {
                    return setError(error, "apvVolumes[].bake." + std::string(key) +
                                               " must be an unsigned integer for '" +
                                               desc.name + "'");
                }
                destination = it->get<std::uint32_t>();
                return true;
            };
            const auto parseBool = [&](const char* key, bool& destination) {
                const auto it = bake->find(key);
                if (it == bake->end()) {
                    return true;
                }
                if (!it->is_boolean()) {
                    return setError(error, "apvVolumes[].bake." + std::string(key) +
                                               " must be a boolean for '" + desc.name + "'");
                }
                destination = it->get<bool>();
                return true;
            };
            const auto parseFloat = [&](const char* key, float& destination) {
                const auto it = bake->find(key);
                if (it == bake->end()) {
                    return true;
                }
                if (!it->is_number()) {
                    return setError(error, "apvVolumes[].bake." + std::string(key) +
                                               " must be a number for '" + desc.name + "'");
                }
                destination = it->get<float>();
                if (!std::isfinite(destination)) {
                    return setError(error, "apvVolumes[].bake." + std::string(key) +
                                               " must be finite for '" + desc.name + "'");
                }
                return true;
            };
            if (!parseUnsigned("samplesPerProbe", desc.bake.samplesPerProbe) ||
                !parseUnsigned("indirectBounces", desc.bake.indirectBounces) ||
                !parseFloat("virtualOffsetDistance", desc.bake.virtualOffsetDistance) ||
                !parseFloat("dilationDistance", desc.bake.dilationDistance) ||
                !parseUnsigned("maxProbes", desc.bake.maxProbes) ||
                !parseUnsigned("seed", desc.bake.seed) ||
                !parseUnsigned("splitTriangleThreshold",
                               desc.bake.splitTriangleThreshold) ||
                !parseUnsigned("skyOcclusionSamples", desc.bake.skyOcclusionSamples) ||
                !parseUnsigned("denoiseIterations", desc.bake.denoiseIterations) ||
                !parseFloat("denoiseDistance", desc.bake.denoiseDistance) ||
                !parseFloat("denoiseStrength", desc.bake.denoiseStrength) ||
                !parseBool("probeOcclusion", desc.bake.probeOcclusion)) {
                return false;
            }
            if (desc.bake.samplesPerProbe == 0 || desc.bake.maxProbes == 0 ||
                desc.bake.skyOcclusionSamples == 0) {
                return setError(error, "apvVolumes[].bake has a zero sample or probe budget for '" +
                                           desc.name + "'");
            }
            if (desc.bake.denoiseIterations > 8 || desc.bake.denoiseDistance < 0.0f ||
                desc.bake.denoiseStrength < 0.0f || desc.bake.denoiseStrength > 1.0f) {
                return setError(error, "apvVolumes[].bake has invalid denoise settings for '" +
                                           desc.name + "'");
            }
        }

        const bool duplicate = std::any_of(
            sidecar.apvVolumes.begin(), sidecar.apvVolumes.end(),
            [&desc](const ecs_lighting::ApvVolumeDesc& existing) {
                return existing.name == desc.name;
            });
        if (duplicate) {
            return setError(error, "apvVolumes contains duplicate name: " + desc.name);
        }
        sidecar.apvVolumes.push_back(std::move(desc));
    }
    return true;
}

bool parseProbeSet(const json& ecs, EcsSidecar& sidecar, std::string* error) {
    const auto probes = ecs.find("probes");
    if (probes == ecs.end()) {
        return true;
    }
    if (!probes->is_object()) {
        return setError(error, "ecs.probes must be an object");
    }

    const auto positions = probes->find("positions");
    const auto shValues = probes->find("sh");
    if (positions == probes->end() || shValues == probes->end()) {
        return setError(error, "ecs.probes requires positions and sh");
    }
    if (!positions->is_array() || !shValues->is_array()) {
        return setError(error, "ecs.probes positions and sh must be arrays");
    }
    if (positions->size() != shValues->size()) {
        return setError(error, "ecs.probes positions and sh must have the same size");
    }

    ecs_lighting::ProbeSet set;
    set.probes.reserve(positions->size());
    for (std::size_t index = 0; index < positions->size(); ++index) {
        const json& position = (*positions)[index];
        if (!position.is_array() || position.size() != 3) {
            return setError(error, "probes.positions entries must contain three numbers");
        }
        ecs_lighting::ProbeSample probe;
        std::array<float*, 3> components{&probe.position.x, &probe.position.y,
                                         &probe.position.z};
        for (std::size_t component = 0; component < 3; ++component) {
            if (!position[component].is_number()) {
                return setError(error,
                                "probes.positions entries must contain only numbers");
            }
            *components[component] = position[component].get<float>();
            if (!std::isfinite(*components[component])) {
                return setError(error, "probes.positions entries must be finite");
            }
        }
        if (!parseSH((*shValues)[index], probe.sh, error,
                     "probes.sh[" + std::to_string(index) + "]")) {
            return false;
        }
        set.probes.push_back(std::move(probe));
    }

    if (const auto tetrahedra = probes->find("tetrahedra"); tetrahedra != probes->end()) {
        if (!tetrahedra->is_array()) {
            return setError(error, "ecs.probes.tetrahedra must be an array");
        }
        set.tetrahedra.reserve(tetrahedra->size());
        for (std::size_t index = 0; index < tetrahedra->size(); ++index) {
            const json& tetrahedron = (*tetrahedra)[index];
            if (!tetrahedron.is_array() || tetrahedron.size() != 4) {
                return setError(error,
                                "probes.tetrahedra entries must contain four probe indices");
            }
            std::array<std::uint32_t, 4> indices{};
            for (std::size_t component = 0; component < 4; ++component) {
                if (!tetrahedron[component].is_number_unsigned()) {
                    return setError(error,
                                    "probes.tetrahedra entries must contain unsigned integers");
                }
                indices[component] = tetrahedron[component].get<std::uint32_t>();
            }
            set.tetrahedra.push_back(indices);
        }
    }

    if (!ecs_lighting::validateProbeSet(set, error)) {
        return false;
    }
    sidecar.probes = std::move(set);
    return true;
}

bool parseProbeMode(const std::string& value, ecs_lighting::ProbeUsage& mode,
                    std::string* error) {
    if (value == "off" || value == "none") {
        mode = ecs_lighting::ProbeUsage::Off;
    } else if (value == "ambient") {
        mode = ecs_lighting::ProbeUsage::Ambient;
    } else if (value == "custom") {
        mode = ecs_lighting::ProbeUsage::Custom;
    } else if (value == "blend") {
        mode = ecs_lighting::ProbeUsage::Blend;
    } else if (value == "proxyVolume" || value == "proxy_volume" || value == "lppv") {
        mode = ecs_lighting::ProbeUsage::ProxyVolume;
    } else if (value == "apv" || value == "adaptiveProbeVolume" ||
               value == "adaptive_probe_volume") {
        mode = ecs_lighting::ProbeUsage::AdaptiveProbeVolume;
    } else {
        return setError(error, "instanceGroups[].probe.mode has an unknown value");
    }
    return true;
}

bool parseProbeAssignment(const json& value, InstanceGroup& group, std::string* error) {
    if (value.is_boolean() && !value.get<bool>()) {
        group.probeUsage = ecs_lighting::ProbeUsage::Off;
        return true;
    }

    if (value.is_string()) {
        return parseProbeMode(value.get<std::string>(), group.probeUsage, error);
    }
    if (!value.is_object()) {
        return setError(error, "instanceGroups[].probe must be a string, object, or false");
    }

    const auto mode = value.find("mode");
    if (mode == value.end() || !mode->is_string()) {
        return setError(error, "instanceGroups[].probe.mode is required");
    }
    if (!parseProbeMode(mode->get<std::string>(), group.probeUsage, error)) {
        return false;
    }
    if (const auto volume = value.find("volume"); volume != value.end()) {
        if (!volume->is_string() || volume->get<std::string>().empty()) {
            return setError(error, "instanceGroups[].probe.volume must be a non-empty string");
        }
        group.probeVolume = volume->get<std::string>();
    }
    const bool needsVolume =
        group.probeUsage == ecs_lighting::ProbeUsage::ProxyVolume ||
        group.probeUsage == ecs_lighting::ProbeUsage::AdaptiveProbeVolume;
    if (needsVolume && group.probeVolume.empty()) {
        return setError(error, "probe volume instance group requires volume");
    }
    if (!needsVolume && !group.probeVolume.empty()) {
        return setError(error, "instanceGroups[].probe.volume requires proxyVolume or apv mode");
    }
    if (const auto sh = value.find("sh"); sh != value.end()) {
        if (!parseSH(*sh, group.customSH, error, "instanceGroups[].probe.sh")) {
            return false;
        }
        group.hasCustomSH = true;
    }
    return true;
}

bool parseInstanceGroups(const json& ecs, EcsSidecar& sidecar, std::string* error) {
    const auto groups = ecs.find("instanceGroups");
    if (groups == ecs.end()) {
        return true;
    }
    if (!groups->is_array()) {
        return setError(error, "ecs.instanceGroups must be an array");
    }

    for (const json& value : *groups) {
        if (!value.is_object()) {
            return setError(error, "ecs.instanceGroups entries must be objects");
        }

        InstanceGroup group;
        if (const auto it = value.find("name"); it != value.end() && it->is_string()) {
            group.name = it->get<std::string>();
        }
        if (const auto it = value.find("mesh"); it != value.end() && it->is_string()) {
            group.mesh = it->get<std::string>();
        }
        if (const auto it = value.find("material"); it != value.end() && it->is_string()) {
            group.material = it->get<std::string>();
        }
        if (const auto it = value.find("submesh"); it != value.end()) {
            if (!it->is_number_integer()) {
                return setError(error, "instanceGroups[].submesh must be an integer");
            }
            group.submesh = it->get<std::int32_t>();
        }
        if (const auto it = value.find("count"); it != value.end()) {
            if (!it->is_number_unsigned()) {
                return setError(error, "instanceGroups[].count must be an unsigned integer");
            }
            group.count = it->get<std::uint32_t>();
        }
        if (const auto it = value.find("transforms"); it != value.end()) {
            if (!it->is_string()) {
                return setError(error, "instanceGroups[].transforms must be a string");
            }
            group.transforms = std::filesystem::path(it->get<std::string>());
        }
        if (const auto it = value.find("static"); it != value.end()) {
            if (!it->is_boolean()) {
                return setError(error, "instanceGroups[].static must be a boolean");
            }
            group.isStatic = it->get<bool>();
        }
        if (const auto it = value.find("lodGroup"); it != value.end() && it->is_string()) {
            group.lodGroup = it->get<std::string>();
        }
        if (const auto it = value.find("filter"); it != value.end()) {
            if (!parseFilter(*it, group.filter, error)) {
                return false;
            }
        }
        if (const auto it = value.find("lightmap"); it != value.end()) {
            if (!parseLightmapAssignment(*it, group, error)) {
                return false;
            }
        }
        if (const auto it = value.find("sh"); it != value.end()) {
            if (!parseSH(*it, group.customSH, error, "instanceGroups[].sh")) {
                return false;
            }
            group.hasCustomSH = true;
        }
        if (const auto it = value.find("probe"); it != value.end()) {
            if (!parseProbeAssignment(*it, group, error)) {
                return false;
            }
        }

        if (group.count == 0) {
            return setError(error, "instanceGroups[].count must be greater than zero");
        }
        if (group.mesh.empty() || group.material.empty()) {
            return setError(error, "instanceGroups[] requires mesh and material");
        }
        if (group.transforms.empty()) {
            return setError(error, "instanceGroups[] requires transforms");
        }
        if (group.hasLightmap &&
            (sidecar.lightmaps.empty() ||
             group.lightmapIndex >= sidecar.lightmaps.size())) {
            return setError(error, "instanceGroups[].lightmap references an unknown lightmap");
        }
        if (group.probeUsage == ecs_lighting::ProbeUsage::Custom && !group.hasCustomSH) {
            return setError(error, "custom probe instance group requires sh");
        }
        if (group.probeUsage == ecs_lighting::ProbeUsage::ProxyVolume ||
            group.probeUsage == ecs_lighting::ProbeUsage::AdaptiveProbeVolume) {
            if (group.probeVolume.empty()) {
                return setError(error, "probe volume instance group requires volume");
            }
            if (group.probeUsage == ecs_lighting::ProbeUsage::ProxyVolume) {
                const bool found = std::any_of(
                    sidecar.probeVolumes.begin(), sidecar.probeVolumes.end(),
                    [&group](const ecs_lighting::LightProbeVolume& volume) {
                        return volume.name == group.probeVolume;
                    });
                if (!found) {
                    return setError(error, "instanceGroups[].probe.volume references an unknown probe volume: " +
                                               group.probeVolume);
                }
            } else {
                const bool found = std::any_of(
                    sidecar.apvVolumes.begin(), sidecar.apvVolumes.end(),
                    [&group](const ecs_lighting::ApvVolumeDesc& volume) {
                        return volume.name == group.probeVolume;
                    });
                if (!found) {
                    return setError(error, "instanceGroups[].probe.volume references an unknown APV volume: " +
                                               group.probeVolume);
                }
            }
        }
        sidecar.instanceGroups.push_back(std::move(group));
    }

    return true;
}

bool parseLODGroups(const json& ecs, EcsSidecar& sidecar, std::string* error) {
    const auto groups = ecs.find("lodGroups");
    if (groups == ecs.end()) {
        return true;
    }
    if (!groups->is_array()) {
        return setError(error, "ecs.lodGroups must be an array");
    }

    for (const json& value : *groups) {
        if (!value.is_object()) {
            return setError(error, "ecs.lodGroups entries must be objects");
        }

        LODGroup group;
        if (const auto it = value.find("name"); it != value.end() && it->is_string()) {
            group.name = it->get<std::string>();
        }
        if (group.name.empty()) {
            return setError(error, "lodGroups[].name is required");
        }
        if (std::any_of(sidecar.lodGroups.begin(), sidecar.lodGroups.end(),
                        [&group](const LODGroup& existing) {
                            return existing.name == group.name;
                        })) {
            return setError(error, "duplicate lod group name: " + group.name);
        }
        if (const auto it = value.find("size"); it != value.end()) {
            if (!it->is_number()) {
                return setError(error, "lodGroups[].size must be a number");
            }
            group.size = it->get<float>();
            if (!std::isfinite(group.size) || group.size <= 0.0f) {
                return setError(error, "lodGroups[].size must be finite and greater than zero");
            }
        }
        if (const auto it = value.find("referencePoint"); it != value.end()) {
            if (!it->is_array() || it->size() != 3) {
                return setError(error, "lodGroups[].referencePoint must contain three numbers");
            }
            float values[3] = {};
            for (std::size_t index = 0; index < 3; ++index) {
                const json& component = (*it)[index];
                if (!component.is_number()) {
                    return setError(error, "lodGroups[].referencePoint must contain three numbers");
                }
                values[index] = component.get<float>();
                if (!std::isfinite(values[index])) {
                    return setError(error, "lodGroups[].referencePoint must be finite");
                }
            }
            group.referencePoint = Vec3(values[0], values[1], values[2]);
        }

        const auto levels = value.find("levels");
        if (levels == value.end() || !levels->is_array() || levels->empty()) {
            return setError(error, "lodGroups[].levels must be a non-empty array");
        }
        if (levels->size() > 8) {
            return setError(error, "lodGroups[].levels cannot exceed 8 entries");
        }
        for (const json& levelValue : *levels) {
            if (!levelValue.is_object()) {
                return setError(error, "lodGroups[].levels entries must be objects");
            }
            LODLevel level;
            if (const auto it = levelValue.find("mesh"); it != levelValue.end() && it->is_string()) {
                level.mesh = it->get<std::string>();
            }
            if (const auto it = levelValue.find("material"); it != levelValue.end()) {
                if (!it->is_string()) {
                    return setError(error, "lod level material must be a string");
                }
                level.material = it->get<std::string>();
            }
            if (const auto it = levelValue.find("screenRelativeHeight"); it != levelValue.end()) {
                if (!it->is_number()) {
                    return setError(error, "lod level screenRelativeHeight must be a number");
                }
                level.screenRelativeHeight = it->get<float>();
            }
            if (level.mesh.empty()) {
                return setError(error, "lod level requires mesh");
            }
            if (!std::isfinite(level.screenRelativeHeight) ||
                level.screenRelativeHeight <= 0.0f) {
                return setError(error,
                                "lod level screenRelativeHeight must be finite and greater than zero");
            }
            if (!group.levels.empty() &&
                level.screenRelativeHeight >= group.levels.back().screenRelativeHeight) {
                return setError(error,
                                "lod level screenRelativeHeight must decrease with each level");
            }
            group.levels.push_back(std::move(level));
        }

        sidecar.lodGroups.push_back(std::move(group));
    }

    return true;
}

} // namespace

bool loadEcsSidecar(const std::filesystem::path& path, EcsSidecar& sidecar, std::string* error) {
    std::ifstream file(path);
    if (!file.good()) {
        return setError(error, "failed to open ecs sidecar: " + path.string());
    }

    json root;
    try {
        file >> root;
    } catch (const std::exception& exception) {
        return setError(error, "failed to parse ecs sidecar: " + std::string(exception.what()));
    }

    if (!root.is_object()) {
        return setError(error, "ecs sidecar root must be an object");
    }

    const auto ecs = root.find("ecs");
    if (ecs == root.end() || !ecs->is_object()) {
        return setError(error, "ecs sidecar requires an 'ecs' object");
    }

    sidecar = EcsSidecar{};
    if (!parseProbeSet(*ecs, sidecar, error)) {
        return false;
    }
    if (!parseProbeVolumes(*ecs, sidecar, error)) {
        return false;
    }
    if (!parseApvVolumes(*ecs, sidecar, error)) {
        return false;
    }
    if (!parseLightmaps(*ecs, sidecar, error)) {
        return false;
    }
    if (!parseAssetPacks(*ecs, sidecar, error)) {
        return false;
    }
    if (!parseInstanceGroups(*ecs, sidecar, error)) {
        return false;
    }
    if (!parseLODGroups(*ecs, sidecar, error)) {
        return false;
    }

    for (const InstanceGroup& group : sidecar.instanceGroups) {
        if (group.lodGroup.empty()) {
            continue;
        }
        const bool found = std::any_of(
            sidecar.lodGroups.begin(), sidecar.lodGroups.end(),
            [&group](const LODGroup& lodGroup) { return lodGroup.name == group.lodGroup; });
        if (!found) {
            return setError(error, "instanceGroups[].lodGroup references an unknown LOD group: " +
                                       group.lodGroup);
        }
    }

    return true;
}

} // namespace hbg::ecs_asset

