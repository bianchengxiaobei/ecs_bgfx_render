#include "ecs_asset/instance_blob.h"

#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <utility>

namespace hbg::ecs_asset {
namespace {

constexpr std::uint32_t kMagic = 0x49534345u;
constexpr std::uint32_t kVersion = 1;
constexpr std::uint32_t kTransformSize = sizeof(float) * 16;
constexpr std::uint32_t kMaxInstances = 4u * 1000u * 1000u;

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

} // namespace

bool loadInstanceBlob(const std::filesystem::path& path, InstanceBlob& blob, std::string* error) {
    std::ifstream file(path, std::ios::binary);
    if (!file.good()) {
        return setError(error, "failed to open instance blob: " + path.string());
    }

    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    std::uint32_t count = 0;
    std::uint32_t stride = 0;
    std::uint32_t flags = 0;
    file.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    file.read(reinterpret_cast<char*>(&version), sizeof(version));
    file.read(reinterpret_cast<char*>(&count), sizeof(count));
    file.read(reinterpret_cast<char*>(&stride), sizeof(stride));
    file.read(reinterpret_cast<char*>(&flags), sizeof(flags));
    if (!file.good()) {
        return setError(error, "instance blob header is truncated: " + path.string());
    }
    if (magic != kMagic) {
        return setError(error, "instance blob magic mismatch: " + path.string());
    }
    if (version != kVersion) {
        return setError(error, "unsupported instance blob version");
    }
    if (stride < kTransformSize) {
        return setError(error, "instance blob stride is smaller than a transform");
    }

    const bool hasPrevious = (flags & InstanceBlob::kHasPrevious) != 0;
    const std::uint64_t requiredStride = hasPrevious ? kTransformSize * 2u : kTransformSize;
    if (stride < requiredStride) {
        return setError(error, "instance blob stride does not fit the requested records");
    }

    const std::uint64_t payloadSize = static_cast<std::uint64_t>(count) * stride;
    const std::uint64_t expectedSize = 5u * sizeof(std::uint32_t) + payloadSize;
    file.seekg(0, std::ios::end);
    const std::uint64_t actualSize = static_cast<std::uint64_t>(file.tellg());
    if (actualSize < expectedSize) {
        return setError(error, "instance blob is smaller than count * stride");
    }
    if (count > std::numeric_limits<std::uint32_t>::max() / 2u) {
        return setError(error, "instance blob count is unreasonable");
    }

    file.seekg(5u * sizeof(std::uint32_t), std::ios::beg);
    blob = InstanceBlob{};
    blob.count = count;
    blob.stride = stride;
    blob.flags = flags;
    blob.transforms.resize(count);
    if (hasPrevious) {
        blob.previousTransforms.resize(count);
    }

    for (std::uint32_t index = 0; index < count; ++index) {
        std::array<float, 16> values{};
        file.read(reinterpret_cast<char*>(values.data()), kTransformSize);
        std::memcpy(blob.transforms[index].values.data(), values.data(), kTransformSize);
        if (hasPrevious) {
            file.read(reinterpret_cast<char*>(values.data()), kTransformSize);
            std::memcpy(blob.previousTransforms[index].values.data(), values.data(), kTransformSize);
        }
        const std::uint32_t remaining = stride - static_cast<std::uint32_t>(requiredStride);
        if (remaining != 0) {
            file.seekg(remaining, std::ios::cur);
        }
    }

    if (!file.good()) {
        return setError(error, "instance blob payload is truncated");
    }
    return true;
}

} // namespace hbg::ecs_asset

