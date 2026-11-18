#include "ecs_asset/sidecar.h"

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

        if (group.count == 0) {
            return setError(error, "instanceGroups[].count must be greater than zero");
        }
        if (group.mesh.empty() || group.material.empty()) {
            return setError(error, "instanceGroups[] requires mesh and material");
        }
        if (group.transforms.empty()) {
            return setError(error, "instanceGroups[] requires transforms");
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

        const auto levels = value.find("levels");
        if (levels == value.end() || !levels->is_array() || levels->empty()) {
            return setError(error, "lodGroups[].levels must be a non-empty array");
        }
        for (const json& levelValue : *levels) {
            if (!levelValue.is_object()) {
                return setError(error, "lodGroups[].levels entries must be objects");
            }
            LODLevel level;
            if (const auto it = levelValue.find("mesh"); it != levelValue.end() && it->is_string()) {
                level.mesh = it->get<std::string>();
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
    if (!parseInstanceGroups(*ecs, sidecar, error)) {
        return false;
    }
    if (!parseLODGroups(*ecs, sidecar, error)) {
        return false;
    }

    return true;
}

} // namespace hbg::ecs_asset

