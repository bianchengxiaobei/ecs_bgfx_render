#pragma once

#include "core/math.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hbg::ecs_asset {

struct InstanceBlob {
    std::uint32_t count = 0;
    std::uint32_t stride = 0;
    std::uint32_t flags = 0;
    std::vector<Mat4> transforms;
    std::vector<Mat4> previousTransforms;

    static constexpr std::uint32_t kHasPrevious = 1u << 0;
};

bool loadInstanceBlob(const std::filesystem::path& path, InstanceBlob& blob,
                      std::string* error = nullptr);

} // namespace hbg::ecs_asset
