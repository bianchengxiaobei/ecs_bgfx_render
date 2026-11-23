#pragma once

#include "asset/lightmap.h"

#include <filesystem>
#include <string>
#include <vector>

namespace hbg::ecs_lighting {

using LightmapSet = asset::LightmapSet;
using LightmapSource = asset::LightmapSource;

bool validateLightmapSet(const LightmapSet& set, std::string* error = nullptr);

bool loadLightmapSet(const std::vector<LightmapSource>& sources,
                     const std::filesystem::path& baseDirectory, LightmapSet& set,
                     std::string* error = nullptr);

} // namespace hbg::ecs_lighting
