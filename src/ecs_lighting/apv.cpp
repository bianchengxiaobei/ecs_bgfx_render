#include "ecs_lighting/apv.h"

#include "ecs_asset/priority_task_pool.h"
#include "ecs_lighting/probes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace hbg::ecs_lighting {
namespace {

constexpr std::uint64_t kFnvOffsetBasis = 14695981039346656037ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;
constexpr std::size_t kContentHashOffset = offsetof(ApvHeader, contentHash);

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

bool finiteVec3(const Vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool finiteVec4(const Vec4& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) &&
           std::isfinite(value.z) && std::isfinite(value.w);
}

bool mulOverflow(const std::uint64_t lhs, const std::uint64_t rhs,
                 std::uint64_t& result) {
    if (lhs != 0 && rhs > std::numeric_limits<std::uint64_t>::max() / lhs) {
        return true;
    }
    result = lhs * rhs;
    return false;
}

bool addOverflow(const std::uint64_t lhs, const std::uint64_t rhs,
                 std::uint64_t& result) {
    if (rhs > std::numeric_limits<std::uint64_t>::max() - lhs) {
        return true;
    }
    result = lhs + rhs;
    return false;
}

std::uint64_t powerOfThree(const std::uint32_t level) {
    std::uint64_t result = 1;
    for (std::uint32_t index = 0; index < level; ++index) {
        result *= 3;
    }
    return result;
}

float readFloat(const std::uint8_t* data) {
    float value = 0.0f;
    std::memcpy(&value, data, sizeof(value));
    return value;
}

template <typename T>
void appendPod(std::vector<std::uint8_t>& data, const T& value) {
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);
    data.insert(data.end(), bytes, bytes + sizeof(T));
}

std::array<std::array<float, 9>, 3> unpackUnitySHCoefficients(
    const ecs::SHCoefficients& sh) {
    std::array<std::array<float, 9>, 3> coefficients{};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        auto& c = coefficients[channel];
        const Vec4& a = sh.sh[channel];
        const Vec4& b = sh.sh[3 + channel];
        c[6] = b.z / 3.0f;
        c[0] = a.w + c[6];
        c[1] = a.y;
        c[2] = a.z;
        c[3] = a.x;
        c[4] = b.x;
        c[5] = b.y;
        c[7] = b.w;
        c[8] = sh.sh[6].x;
        if (channel == 1) {
            c[8] = sh.sh[6].y;
        } else if (channel == 2) {
            c[8] = sh.sh[6].z;
        }
    }
    return coefficients;
}

std::array<float, 9> shCombineBasis(const Vec3& direction) {
    const Vec3 d = normalize(direction);
    return {1.0f,
            d.y,
            d.z,
            d.x,
            d.x * d.y,
            d.y * d.z,
            3.0f * d.z * d.z - 1.0f,
            d.z * d.x,
            d.x * d.x - d.y * d.y};
}

Vec3 sampleCombineDirection(const std::uint32_t index, const std::uint32_t count) {
    const float z = 1.0f - (2.0f * static_cast<float>(index) + 1.0f) /
                               static_cast<float>(count);
    const float radius = std::sqrt(std::max(0.0f, 1.0f - z * z));
    const float angle = 2.39996323f * static_cast<float>(index);
    return Vec3(radius * std::cos(angle), radius * std::sin(angle), z);
}

bool isConstantSkySH(const ecs::SHCoefficients& sh, std::array<float, 3>& colors) {
    constexpr float epsilon = 1.0e-6f;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const Vec4& a = sh.sh[channel];
        const Vec4& b = sh.sh[3 + channel];
        if (std::fabs(a.x) > epsilon || std::fabs(a.y) > epsilon ||
            std::fabs(a.z) > epsilon || std::fabs(b.x) > epsilon ||
            std::fabs(b.y) > epsilon || std::fabs(b.z) > epsilon ||
            std::fabs(b.w) > epsilon || std::fabs(sh.sh[6].x) > epsilon ||
            std::fabs(sh.sh[6].y) > epsilon || std::fabs(sh.sh[6].z) > epsilon) {
            return false;
        }
        colors[channel] = a.w;
    }
    return true;
}

float skyOcclusionVisibility(const Vec4& occlusion, const Vec3& direction) {
    const float value = occlusion.x + occlusion.y * direction.x +
                        occlusion.z * direction.y + occlusion.w * direction.z;
    return std::clamp(value, 0.0f, 1.0f);
}

void setSampleInfo(ApvSampleInfo* info, const ApvSampleStatus status,
                   const std::uint32_t invalidProbes, const bool usedNearestProbe,
                   const bool combinedSkyOcclusion) {
    if (info == nullptr) {
        return;
    }
    info->status = status;
    info->invalidProbes = invalidProbes;
    info->usedNearestProbe = usedNearestProbe;
    info->combinedSkyOcclusion = combinedSkyOcclusion;
}

struct SectionRange {
    std::uint64_t begin = 0;
    std::uint64_t end = 0;
    const char* name = "";
};

bool addSectionRange(std::vector<SectionRange>& ranges, const std::uint64_t fileSize,
                     const std::uint64_t offset, const std::uint64_t size,
                     const char* name, std::string* error) {
    if (offset == 0) {
        return setError(error, std::string("APV ") + name + " offset is missing");
    }
    if (offset < kApvHeaderSize) {
        return setError(error, std::string("APV ") + name + " overlaps the header");
    }
    if ((offset & 15u) != 0) {
        return setError(error, std::string("APV ") + name + " is not 16-byte aligned");
    }
    std::uint64_t end = 0;
    if (addOverflow(offset, size, end) || end > fileSize) {
        return setError(error, std::string("APV ") + name + " is outside the file");
    }
    ranges.push_back(SectionRange{offset, end, name});
    return true;
}

struct ApvSectionSizes {
    std::uint64_t cells = 0;
    std::uint64_t bricks = 0;
    std::uint64_t sh = 0;
    std::uint64_t validity = 0;
    std::uint64_t sky = 0;
    std::uint64_t probeOcclusion = 0;
    std::uint64_t support = 0;
};

bool computeApvSectionSizes(const ApvHeader& header, ApvSectionSizes& sizes,
                            std::string* error) {
    const bool hasSky = (header.flags & ApvFlagHasSkyOcclusion) != 0;
    const bool hasProbeOcclusion = (header.flags & ApvFlagHasProbeOcclusion) != 0;
    const bool hasSupport = (header.flags & ApvFlagHasVirtualOffsets) != 0;
    const std::uint64_t coefficientCount = header.shBands == 1 ? 4u : 9u;
    if (mulOverflow(header.cellCount, sizeof(ApvCellDesc), sizes.cells) ||
        mulOverflow(header.brickCount, sizeof(ApvBrick), sizes.bricks) ||
        mulOverflow(header.probeCount, 3u, sizes.sh) ||
        mulOverflow(sizes.sh, coefficientCount, sizes.sh) ||
        mulOverflow(sizes.sh, sizeof(float), sizes.sh) ||
        mulOverflow(header.probeCount, sizeof(std::uint8_t), sizes.validity) ||
        (hasSky && mulOverflow(header.probeCount, sizeof(Vec4), sizes.sky)) ||
        (hasProbeOcclusion &&
         mulOverflow(header.probeCount, 4u * sizeof(std::uint8_t),
                     sizes.probeOcclusion)) ||
        (hasSupport && mulOverflow(header.probeCount, sizeof(Vec3), sizes.support))) {
        return setError(error, "APV section size overflow");
    }
    return true;
}

bool validateApvFileSections(const ApvHeader& header, const std::uint64_t fileSize,
                             ApvSectionSizes& sizes, std::string* error) {
    const bool hasSky = (header.flags & ApvFlagHasSkyOcclusion) != 0;
    const bool hasProbeOcclusion = (header.flags & ApvFlagHasProbeOcclusion) != 0;
    const bool hasSupport = (header.flags & ApvFlagHasVirtualOffsets) != 0;
    if (hasSky != (header.skyOcclusionOffset != 0)) {
        return setError(error, "APV sky occlusion offset does not match the flag");
    }
    if (hasProbeOcclusion != (header.probeOcclusionOffset != 0)) {
        return setError(error, "APV probe occlusion offset does not match the flag");
    }
    if (hasSupport != (header.supportOffset != 0)) {
        return setError(error, "APV support offset does not match the flag");
    }
    if (!computeApvSectionSizes(header, sizes, error)) {
        return false;
    }

    std::vector<SectionRange> ranges;
    ranges.push_back(SectionRange{0, sizeof(ApvHeader), "header"});
    if (!addSectionRange(ranges, fileSize, header.cellTableOffset, sizes.cells,
                         "cell table", error) ||
        !addSectionRange(ranges, fileSize, header.brickTableOffset, sizes.bricks,
                         "brick table", error) ||
        !addSectionRange(ranges, fileSize, header.shOffset, sizes.sh, "SH section",
                         error) ||
        !addSectionRange(ranges, fileSize, header.validityOffset, sizes.validity,
                         "validity section", error) ||
        (hasSky && !addSectionRange(ranges, fileSize, header.skyOcclusionOffset,
                                    sizes.sky, "sky occlusion section", error)) ||
        (hasProbeOcclusion &&
         !addSectionRange(ranges, fileSize, header.probeOcclusionOffset,
                          sizes.probeOcclusion, "probe occlusion section", error)) ||
        (hasSupport && !addSectionRange(ranges, fileSize, header.supportOffset,
                                        sizes.support, "support section", error))) {
        return false;
    }
    std::sort(ranges.begin(), ranges.end(),
              [](const SectionRange& lhs, const SectionRange& rhs) {
                  return lhs.begin < rhs.begin;
              });
    for (std::size_t index = 1; index < ranges.size(); ++index) {
        if (ranges[index].begin < ranges[index - 1].end) {
            return setError(error, "APV sections overlap");
        }
    }
    return true;
}

bool readFileRange(std::ifstream& file, const std::uint64_t offset,
                   const std::uint64_t size, std::uint8_t* destination,
                   std::string* error) {
    if (size == 0) {
        return true;
    }
    if (destination == nullptr ||
        offset > static_cast<std::uint64_t>(
                     std::numeric_limits<std::streamoff>::max()) ||
        size > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max())) {
        return setError(error, "APV file range is not readable");
    }
    file.clear();
    file.seekg(static_cast<std::streamoff>(offset));
    if (!file.good()) {
        return setError(error, "failed to seek APV file section");
    }
    file.read(reinterpret_cast<char*>(destination),
              static_cast<std::streamsize>(size));
    if (!file.good()) {
        return setError(error, "failed to read APV file section");
    }
    return true;
}

bool computeApvFileContentHash(std::ifstream& file, const std::uint64_t fileSize,
                               std::uint64_t& hash, std::string* error) {
    file.clear();
    file.seekg(0);
    if (!file.good()) {
        return setError(error, "failed to seek APV file for hashing");
    }
    constexpr std::size_t kBufferSize = 64 * 1024;
    std::array<char, kBufferSize> buffer{};
    std::uint64_t offset = 0;
    hash = kFnvOffsetBasis;
    while (offset < fileSize) {
        const std::uint64_t remaining = fileSize - offset;
        const auto chunk = static_cast<std::streamsize>(
            std::min<std::uint64_t>(remaining, kBufferSize));
        file.read(buffer.data(), chunk);
        if (file.gcount() != chunk) {
            return setError(error, "failed to read APV file for hashing");
        }
        for (std::streamsize index = 0; index < chunk; ++index) {
            const std::uint64_t byteIndex = offset + static_cast<std::uint64_t>(index);
            std::uint8_t byte = static_cast<std::uint8_t>(
                buffer[static_cast<std::size_t>(index)]);
            if (byteIndex >= kContentHashOffset &&
                byteIndex < kContentHashOffset + sizeof(std::uint64_t)) {
                byte = 0;
            }
            hash ^= byte;
            hash *= kFnvPrime;
        }
        offset += static_cast<std::uint64_t>(chunk);
    }
    return true;
}

bool validateHeaderBasics(const ApvHeader& header, std::string* error) {
    if (header.magic != kApvMagic) {
        return setError(error, "APV magic does not match");
    }
    if (header.version != kApvVersion) {
        return setError(error, "APV version is not supported");
    }
    if (header.headerSize != kApvHeaderSize || header.headerSize != sizeof(ApvHeader)) {
        return setError(error, "APV header size is not supported");
    }

    constexpr std::uint32_t kKnownFlags =
        ApvFlagHasVirtualOffsets | ApvFlagHasSkyOcclusion | ApvFlagHalfSH |
        ApvFlagHasL2 | ApvFlagHasProbeOcclusion;
    if ((header.flags & ~kKnownFlags) != 0) {
        return setError(error, "APV header contains unknown flags");
    }
    if ((header.flags & ApvFlagHalfSH) != 0) {
        return setError(error, "APV half-precision SH is not supported");
    }
    if (header.shBands != 1 && header.shBands != 2) {
        return setError(error, "APV shBands must be 1 or 2");
    }
    const bool hasL2 = (header.flags & ApvFlagHasL2) != 0;
    if (hasL2 != (header.shBands == 2)) {
        return setError(error, "APV HasL2 flag does not match shBands");
    }
    if (header.simplificationLevels < 2 || header.simplificationLevels > 5) {
        return setError(error, "APV simplificationLevels must be between 2 and 5");
    }
    if (!std::isfinite(header.minDistanceBetweenProbes) ||
        header.minDistanceBetweenProbes <= 0.0f) {
        return setError(error, "APV minDistanceBetweenProbes must be finite and greater than zero");
    }
    if (!finiteVec3(header.min)) {
        return setError(error, "APV min must be finite");
    }
    if (header.reserved0 != 0) {
        return setError(error, "APV reserved header fields must be zero");
    }

    std::uint64_t cellProduct = 1;
    for (std::uint32_t axis = 0; axis < 3; ++axis) {
        if (header.cellCounts[axis] == 0) {
            return setError(error, "APV cellCounts must be non-zero");
        }
        if (mulOverflow(cellProduct, header.cellCounts[axis], cellProduct)) {
            return setError(error, "APV cellCounts overflow");
        }
    }
    if (cellProduct != header.cellCount) {
        return setError(error, "APV cellCount does not match cellCounts");
    }
    if (header.brickCount == 0) {
        return setError(error, "APV brickCount must be greater than zero");
    }
    std::uint64_t expectedProbes = 0;
    if (mulOverflow(header.brickCount, kApvProbesPerBrick, expectedProbes) ||
        expectedProbes > std::numeric_limits<std::uint32_t>::max()) {
        return setError(error, "APV brickCount overflows probeCount");
    }
    if (expectedProbes != header.probeCount) {
        return setError(error, "APV probeCount must equal brickCount * 64");
    }
    return true;
}

std::uint64_t brickKey(const std::uint32_t level, const std::int32_t x,
                       const std::int32_t y, const std::int32_t z) {
    const auto ux = static_cast<std::uint64_t>(x);
    const auto uy = static_cast<std::uint64_t>(y);
    const auto uz = static_cast<std::uint64_t>(z);
    return (((static_cast<std::uint64_t>(level) * 256u + ux) * 256u + uy) * 256u + uz);
}

bool validateCellBricks(const ApvVolume& volume, const std::uint32_t cellIndex,
                        const std::uint64_t cellSize, std::string* error) {
    const ApvCellDesc& cell = volume.cells[cellIndex];
    if (cell.brickCount == 0) {
        return setError(error, "APV cell " + std::to_string(cellIndex) +
                                   " has no bricks");
    }
    if (cell.brickStart > volume.bricks.size() ||
        cell.brickCount > volume.bricks.size() - cell.brickStart) {
        return setError(error, "APV cell " + std::to_string(cellIndex) +
                                   " has an invalid brick range");
    }

    std::vector<std::uint64_t> keys;
    keys.reserve(cell.brickCount);
    for (std::uint32_t local = 0; local < cell.brickCount; ++local) {
        const ApvBrick& brick = volume.bricks[cell.brickStart + local];
        const std::uint32_t level = brick.subdivisionLevel;
        if (level > volume.header.simplificationLevels) {
            return setError(error, "APV brick subdivisionLevel exceeds simplificationLevels");
        }
        const std::uint64_t span = powerOfThree(level);
        for (std::uint32_t axis = 0; axis < 3; ++axis) {
            if (brick.position[axis] < 0) {
                return setError(error, "APV brick position must be non-negative");
            }
            const auto position = static_cast<std::uint64_t>(brick.position[axis]);
            if (position + span > cellSize) {
                return setError(error, "APV brick exceeds its cell");
            }
            if (span != 0 && (position % span) != 0) {
                return setError(error, "APV brick position is not aligned to its level");
            }
        }
        keys.push_back(brickKey(level, brick.position[0], brick.position[1],
                                brick.position[2]));
    }

    std::sort(keys.begin(), keys.end());
    if (std::adjacent_find(keys.begin(), keys.end()) != keys.end()) {
        return setError(error, "APV cell contains overlapping bricks");
    }

    for (std::uint32_t local = 0; local < cell.brickCount; ++local) {
        const ApvBrick& brick = volume.bricks[cell.brickStart + local];
        for (std::uint32_t ancestorLevel = brick.subdivisionLevel + 1;
             ancestorLevel <= volume.header.simplificationLevels; ++ancestorLevel) {
            const std::uint64_t span = powerOfThree(ancestorLevel);
            const std::int32_t ax = static_cast<std::int32_t>(
                (static_cast<std::uint64_t>(brick.position[0]) / span) * span);
            const std::int32_t ay = static_cast<std::int32_t>(
                (static_cast<std::uint64_t>(brick.position[1]) / span) * span);
            const std::int32_t az = static_cast<std::int32_t>(
                (static_cast<std::uint64_t>(brick.position[2]) / span) * span);
            if (std::binary_search(keys.begin(), keys.end(),
                                   brickKey(ancestorLevel, ax, ay, az))) {
                return setError(error, "APV cell contains overlapping bricks");
            }
        }
    }

    const auto covers = [&](auto&& self, const std::uint32_t level, const std::int32_t x,
                            const std::int32_t y, const std::int32_t z) -> bool {
        if (std::binary_search(keys.begin(), keys.end(), brickKey(level, x, y, z))) {
            return true;
        }
        if (level == 0) {
            return false;
        }
        const std::uint32_t childLevel = level - 1;
        const auto childSpan = static_cast<std::int32_t>(powerOfThree(childLevel));
        for (std::int32_t childZ = 0; childZ < 3; ++childZ) {
            for (std::int32_t childY = 0; childY < 3; ++childY) {
                for (std::int32_t childX = 0; childX < 3; ++childX) {
                    if (!self(self, childLevel, x + childX * childSpan,
                              y + childY * childSpan, z + childZ * childSpan)) {
                        return false;
                    }
                }
            }
        }
        return true;
    };
    if (!covers(covers, volume.header.simplificationLevels, 0, 0, 0)) {
        return setError(error, "APV cell bricks do not cover the cell");
    }
    return true;
}

} // namespace

std::uint64_t computeApvContentHash(const std::uint8_t* data, const std::size_t size) {
    std::uint64_t hash = kFnvOffsetBasis;
    for (std::size_t index = 0; index < size; ++index) {
        std::uint8_t byte = data[index];
        if (index >= kContentHashOffset && index < kContentHashOffset + sizeof(std::uint64_t)) {
            byte = 0;
        }
        hash ^= byte;
        hash *= kFnvPrime;
    }
    return hash;
}

bool validateApvVolumeTables(const ApvVolume& volume, std::string* error) {
    const std::uint64_t cellSize = powerOfThree(volume.header.simplificationLevels);
    std::vector<std::uint8_t> seenCells(volume.cells.size(), 0);
    std::vector<std::uint8_t> assignedBricks(volume.bricks.size(), 0);
    for (std::uint32_t cellIndex = 0; cellIndex < volume.cells.size(); ++cellIndex) {
        const ApvCellDesc& cell = volume.cells[cellIndex];
        std::uint32_t cellX = 0;
        std::uint32_t cellY = 0;
        std::uint32_t cellZ = 0;
        for (std::uint32_t axis = 0; axis < 3; ++axis) {
            if (cell.coord[axis] < 0 ||
                static_cast<std::uint32_t>(cell.coord[axis]) >=
                    volume.header.cellCounts[axis]) {
                return setError(error, "APV cell coordinate is outside cellCounts");
            }
        }
        cellX = static_cast<std::uint32_t>(cell.coord[0]);
        cellY = static_cast<std::uint32_t>(cell.coord[1]);
        cellZ = static_cast<std::uint32_t>(cell.coord[2]);
        const std::uint64_t linear =
            (static_cast<std::uint64_t>(cellZ) * volume.header.cellCounts[1] + cellY) *
                volume.header.cellCounts[0] +
            cellX;
        if (linear >= seenCells.size()) {
            return setError(error, "APV cell coordinate is outside cellCounts");
        }
        if (seenCells[linear] != 0) {
            return setError(error, "APV volume contains duplicate cell coordinates");
        }
        seenCells[linear] = 1;

        if (cell.brickStart > volume.bricks.size() ||
            cell.brickCount > volume.bricks.size() - cell.brickStart) {
            return setError(error, "APV cell has an invalid brick range");
        }
        for (std::uint32_t local = 0; local < cell.brickCount; ++local) {
            const std::uint32_t brickIndex = cell.brickStart + local;
            if (assignedBricks[brickIndex] != 0) {
                return setError(error, "APV brick is assigned to multiple cells");
            }
            assignedBricks[brickIndex] = 1;
        }
        if (!validateCellBricks(volume, cellIndex, cellSize, error)) {
            return false;
        }
    }

    if (std::find(assignedBricks.begin(), assignedBricks.end(), 0) !=
        assignedBricks.end()) {
        return setError(error, "APV volume contains bricks not assigned to a cell");
    }
    return true;
}

bool validateApvVolume(const ApvVolume& volume, std::string* error) {
    if (!validateHeaderBasics(volume.header, error)) {
        return false;
    }
    if (volume.header.cellCount != volume.cells.size() ||
        volume.header.brickCount != volume.bricks.size() ||
        volume.header.probeCount != volume.probes.size()) {
        return setError(error, "APV header counts do not match the loaded tables");
    }
    if (volume.validity.size() != volume.probes.size()) {
        return setError(error, "APV validity count does not match probeCount");
    }
    const bool hasSky = (volume.header.flags & ApvFlagHasSkyOcclusion) != 0;
    if (hasSky != !volume.skyOcclusion.empty()) {
        return setError(error, "APV sky occlusion data does not match the flag");
    }
    if (hasSky && volume.skyOcclusion.size() != volume.probes.size()) {
        return setError(error, "APV sky occlusion count does not match probeCount");
    }
    const bool hasProbeOcclusion =
        (volume.header.flags & ApvFlagHasProbeOcclusion) != 0;
    if (hasProbeOcclusion != !volume.probeOcclusion.empty()) {
        return setError(error, "APV probe occlusion data does not match the flag");
    }
    if (hasProbeOcclusion && volume.probeOcclusion.size() != volume.probes.size()) {
        return setError(error, "APV probe occlusion count does not match probeCount");
    }
    const bool hasSupport = (volume.header.flags & ApvFlagHasVirtualOffsets) != 0;
    if (hasSupport != !volume.support.empty()) {
        return setError(error, "APV support data does not match the flag");
    }
    if (hasSupport && volume.support.size() != volume.probes.size()) {
        return setError(error, "APV support count does not match probeCount");
    }

    for (std::size_t index = 0; index < volume.probes.size(); ++index) {
        for (const Vec4& coefficient : volume.probes[index].sh) {
            if (!finiteVec4(coefficient)) {
                return setError(error, "APV probe SH " + std::to_string(index) +
                                           " must be finite");
            }
        }
    }
    for (const Vec4& occlusion : volume.skyOcclusion) {
        if (!finiteVec4(occlusion)) {
            return setError(error, "APV sky occlusion values must be finite");
        }
    }
    for (const Vec4& occlusion : volume.probeOcclusion) {
        if (!finiteVec4(occlusion) || occlusion.x < 0.0f || occlusion.x > 1.0f ||
            occlusion.y < 0.0f || occlusion.y > 1.0f || occlusion.z < 0.0f ||
            occlusion.z > 1.0f || occlusion.w < 0.0f || occlusion.w > 1.0f) {
            return setError(error, "APV probe occlusion values must be in [0, 1]");
        }
    }
    for (const Vec3& offset : volume.support) {
        if (!finiteVec3(offset)) {
            return setError(error, "APV virtual offsets must be finite");
        }
    }

    return validateApvVolumeTables(volume, error);
}

bool loadApvVolume(const std::filesystem::path& path, ApvVolume& volume,
                   std::string* error) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.good()) {
        return setError(error, "failed to open APV file: " + path.string());
    }
    const std::streamoff end = file.tellg();
    if (end < 0) {
        return setError(error, "failed to read APV file size: " + path.string());
    }
    const auto fileSize = static_cast<std::uint64_t>(end);
    if (fileSize < sizeof(ApvHeader)) {
        return setError(error, "APV file is smaller than its header: " + path.string());
    }
    if (fileSize > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()) ||
        fileSize > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max())) {
        return setError(error, "APV file is too large: " + path.string());
    }

    std::vector<std::uint8_t> data(static_cast<std::size_t>(fileSize));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(data.data()),
                   static_cast<std::streamsize>(fileSize))) {
        return setError(error, "failed to read APV file: " + path.string());
    }

    ApvHeader header;
    std::memcpy(&header, data.data(), sizeof(header));
    if (!validateHeaderBasics(header, error)) {
        return false;
    }
    if (computeApvContentHash(data.data(), data.size()) != header.contentHash) {
        return setError(error, "APV contentHash does not match the file contents");
    }

    const bool hasSky = (header.flags & ApvFlagHasSkyOcclusion) != 0;
    const bool hasProbeOcclusion =
        (header.flags & ApvFlagHasProbeOcclusion) != 0;
    const bool hasSupport = (header.flags & ApvFlagHasVirtualOffsets) != 0;
    if (hasSky != (header.skyOcclusionOffset != 0)) {
        return setError(error, "APV sky occlusion offset does not match the flag");
    }
    if (hasProbeOcclusion != (header.probeOcclusionOffset != 0)) {
        return setError(error, "APV probe occlusion offset does not match the flag");
    }
    if (hasSupport != (header.supportOffset != 0)) {
        return setError(error, "APV support offset does not match the flag");
    }

    const std::uint64_t coefficientCount = header.shBands == 1 ? 4u : 9u;
    std::uint64_t cellBytes = 0;
    std::uint64_t brickBytes = 0;
    std::uint64_t shBytes = 0;
    std::uint64_t validityBytes = 0;
    std::uint64_t skyBytes = 0;
    std::uint64_t probeOcclusionBytes = 0;
    std::uint64_t supportBytes = 0;
    if (mulOverflow(header.cellCount, sizeof(ApvCellDesc), cellBytes) ||
        mulOverflow(header.brickCount, sizeof(ApvBrick), brickBytes) ||
        mulOverflow(header.probeCount, 3u, shBytes) ||
        mulOverflow(shBytes, coefficientCount, shBytes) ||
        mulOverflow(shBytes, sizeof(float), shBytes) ||
        mulOverflow(header.probeCount, sizeof(std::uint8_t), validityBytes) ||
        (hasSky && mulOverflow(header.probeCount, sizeof(Vec4), skyBytes)) ||
        (hasProbeOcclusion &&
         mulOverflow(header.probeCount, 4u * sizeof(std::uint8_t),
                     probeOcclusionBytes)) ||
        (hasSupport && mulOverflow(header.probeCount, sizeof(Vec3), supportBytes))) {
        return setError(error, "APV section size overflow");
    }

    std::vector<SectionRange> ranges;
    ranges.push_back(SectionRange{0, sizeof(ApvHeader), "header"});
    if (!addSectionRange(ranges, fileSize, header.cellTableOffset, cellBytes, "cell table",
                         error) ||
        !addSectionRange(ranges, fileSize, header.brickTableOffset, brickBytes,
                         "brick table", error) ||
        !addSectionRange(ranges, fileSize, header.shOffset, shBytes, "SH section", error) ||
        !addSectionRange(ranges, fileSize, header.validityOffset, validityBytes,
                         "validity section", error)) {
        return false;
    }
    if (hasSky &&
        !addSectionRange(ranges, fileSize, header.skyOcclusionOffset, skyBytes,
                         "sky occlusion section", error)) {
        return false;
    }
    if (hasProbeOcclusion &&
        !addSectionRange(ranges, fileSize, header.probeOcclusionOffset,
                         probeOcclusionBytes, "probe occlusion section", error)) {
        return false;
    }
    if (hasSupport &&
        !addSectionRange(ranges, fileSize, header.supportOffset, supportBytes,
                         "support section", error)) {
        return false;
    }
    std::sort(ranges.begin(), ranges.end(),
              [](const SectionRange& lhs, const SectionRange& rhs) {
                  return lhs.begin < rhs.begin;
              });
    for (std::size_t index = 1; index < ranges.size(); ++index) {
        if (ranges[index].begin < ranges[index - 1].end) {
            return setError(error, "APV sections overlap");
        }
    }

    volume = ApvVolume{};
    volume.header = header;
    volume.cells.resize(header.cellCount);
    volume.bricks.resize(header.brickCount);
    volume.probes.resize(header.probeCount);
    volume.validity.resize(header.probeCount);
    if (hasSky) {
        volume.skyOcclusion.resize(header.probeCount);
    }
    if (hasProbeOcclusion) {
        volume.probeOcclusion.resize(header.probeCount);
    }
    if (hasSupport) {
        volume.support.resize(header.probeCount);
    }

    std::memcpy(volume.cells.data(), data.data() + header.cellTableOffset, cellBytes);
    std::memcpy(volume.bricks.data(), data.data() + header.brickTableOffset, brickBytes);

    const std::uint8_t* shData = data.data() + header.shOffset;
    for (std::size_t probeIndex = 0; probeIndex < volume.probes.size(); ++probeIndex) {
        std::array<std::array<float, 9>, 3> coefficients{};
        for (std::size_t channel = 0; channel < 3; ++channel) {
            for (std::uint64_t coefficient = 0; coefficient < coefficientCount;
                 ++coefficient) {
                const std::size_t offset =
                    (probeIndex * 3 + channel) * coefficientCount + coefficient;
                const float value = readFloat(shData + offset * sizeof(float));
                if (!std::isfinite(value)) {
                    return setError(error, "APV SH coefficients must be finite");
                }
                coefficients[channel][coefficient] = value;
            }
        }
        volume.probes[probeIndex] = packUnitySHCoefficients(coefficients);
    }

    std::memcpy(volume.validity.data(), data.data() + header.validityOffset, validityBytes);
    if (hasSky) {
        const std::uint8_t* skyData = data.data() + header.skyOcclusionOffset;
        for (std::size_t probeIndex = 0; probeIndex < volume.skyOcclusion.size();
             ++probeIndex) {
            float values[4]{};
            std::memcpy(values, skyData + probeIndex * sizeof(values), sizeof(values));
            volume.skyOcclusion[probeIndex] = Vec4(values[0], values[1], values[2], values[3]);
        }
    }
    if (hasProbeOcclusion) {
        const std::uint8_t* occlusionData =
            data.data() + header.probeOcclusionOffset;
        const auto decode = [](const std::uint8_t value) {
            return static_cast<float>(value) * (1.0f / 255.0f);
        };
        for (std::size_t probeIndex = 0; probeIndex < volume.probeOcclusion.size();
             ++probeIndex) {
            const std::uint8_t* values = occlusionData + probeIndex * 4u;
            volume.probeOcclusion[probeIndex] =
                Vec4(decode(values[0]), decode(values[1]), decode(values[2]),
                     decode(values[3]));
        }
    }
    if (hasSupport) {
        const std::uint8_t* supportData = data.data() + header.supportOffset;
        for (std::size_t probeIndex = 0; probeIndex < volume.support.size(); ++probeIndex) {
            float values[3]{};
            std::memcpy(values, supportData + probeIndex * sizeof(values), sizeof(values));
            volume.support[probeIndex] = Vec3(values[0], values[1], values[2]);
        }
    }

    return validateApvVolume(volume, error);
}

bool loadApvVolumeInfo(const std::filesystem::path& path, ApvVolumeInfo& info,
                       std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.good()) {
        return setError(error, "failed to open APV file: " + path.string());
    }
    const std::streamoff end = file.tellg();
    if (end < 0) {
        return setError(error, "failed to read APV file size: " + path.string());
    }
    const auto fileSize = static_cast<std::uint64_t>(end);
    if (fileSize < sizeof(ApvHeader)) {
        return setError(error, "APV file is smaller than its header: " + path.string());
    }
    if (fileSize > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()) ||
        fileSize > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return setError(error, "APV file is too large: " + path.string());
    }

    file.seekg(0);
    ApvHeader header;
    file.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!file.good()) {
        return setError(error, "failed to read APV header: " + path.string());
    }
    if (!validateHeaderBasics(header, error)) {
        return false;
    }

    ApvSectionSizes sizes;
    if (!validateApvFileSections(header, fileSize, sizes, error)) {
        return false;
    }

    std::uint64_t contentHash = 0;
    if (!computeApvFileContentHash(file, fileSize, contentHash, error)) {
        return false;
    }
    if (contentHash != header.contentHash) {
        return setError(error, "APV contentHash does not match the file contents");
    }

    ApvVolumeInfo loaded;
    loaded.header = header;
    loaded.cells.resize(header.cellCount);
    loaded.bricks.resize(header.brickCount);
    if (!readFileRange(file, header.cellTableOffset, sizes.cells,
                       reinterpret_cast<std::uint8_t*>(loaded.cells.data()), error) ||
        !readFileRange(file, header.brickTableOffset, sizes.bricks,
                       reinterpret_cast<std::uint8_t*>(loaded.bricks.data()), error)) {
        return false;
    }

    ApvVolume metadata;
    metadata.header = header;
    metadata.cells = loaded.cells;
    metadata.bricks = loaded.bricks;
    if (!validateApvVolumeTables(metadata, error)) {
        return false;
    }

    info = std::move(loaded);
    return true;
}

bool loadApvVolumeCell(const std::filesystem::path& path, const ApvVolumeInfo& info,
                       const std::uint32_t cellIndex, ApvVolume& volume,
                       std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (!validateHeaderBasics(info.header, error)) {
        return false;
    }
    if (info.header.cellCount != info.cells.size() ||
        info.header.brickCount != info.bricks.size()) {
        return setError(error, "APV metadata counts do not match the header");
    }
    if (cellIndex >= info.cells.size()) {
        return setError(error, "APV cell index is outside the volume");
    }

    const ApvCellDesc& cell = info.cells[cellIndex];
    if (cell.brickStart > info.bricks.size() ||
        cell.brickCount > info.bricks.size() - cell.brickStart) {
        return setError(error, "APV cell has an invalid brick range");
    }
    const std::uint64_t probeStart =
        static_cast<std::uint64_t>(cell.brickStart) * kApvProbesPerBrick;
    const std::uint64_t probeCount =
        static_cast<std::uint64_t>(cell.brickCount) * kApvProbesPerBrick;
    if (probeStart > info.header.probeCount ||
        probeCount > info.header.probeCount - probeStart) {
        return setError(error, "APV cell probes are outside the volume");
    }

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.good()) {
        return setError(error, "failed to open APV file: " + path.string());
    }
    const std::streamoff end = file.tellg();
    if (end < 0) {
        return setError(error, "failed to read APV file size: " + path.string());
    }
    const auto fileSize = static_cast<std::uint64_t>(end);
    ApvSectionSizes sectionSizes;
    if (!validateApvFileSections(info.header, fileSize, sectionSizes, error)) {
        return false;
    }

    const bool hasSky = (info.header.flags & ApvFlagHasSkyOcclusion) != 0;
    const bool hasProbeOcclusion =
        (info.header.flags & ApvFlagHasProbeOcclusion) != 0;
    const bool hasSupport = (info.header.flags & ApvFlagHasVirtualOffsets) != 0;
    const std::uint64_t coefficientCount = info.header.shBands == 1 ? 4u : 9u;
    std::uint64_t shBytes = 0;
    std::uint64_t skyBytes = 0;
    std::uint64_t probeOcclusionBytes = 0;
    std::uint64_t supportBytes = 0;
    if (mulOverflow(probeCount, 3u, shBytes) ||
        mulOverflow(shBytes, coefficientCount, shBytes) ||
        mulOverflow(shBytes, sizeof(float), shBytes) ||
        (hasSky && mulOverflow(probeCount, sizeof(Vec4), skyBytes)) ||
        (hasProbeOcclusion &&
         mulOverflow(probeCount, 4u * sizeof(std::uint8_t),
                     probeOcclusionBytes)) ||
        (hasSupport && mulOverflow(probeCount, sizeof(Vec3), supportBytes))) {
        return setError(error, "APV cell section size overflow");
    }

    const float cellSize =
        3.0f * info.header.minDistanceBetweenProbes *
        static_cast<float>(powerOfThree(info.header.simplificationLevels));
    const Vec3 cellMin(info.header.min.x + static_cast<float>(cell.coord[0]) * cellSize,
                       info.header.min.y + static_cast<float>(cell.coord[1]) * cellSize,
                       info.header.min.z + static_cast<float>(cell.coord[2]) * cellSize);

    std::vector<std::uint8_t> shData(static_cast<std::size_t>(shBytes));
    std::vector<std::uint8_t> validity(static_cast<std::size_t>(probeCount));
    std::vector<std::uint8_t> skyData(static_cast<std::size_t>(skyBytes));
    std::vector<std::uint8_t> probeOcclusionData(
        static_cast<std::size_t>(probeOcclusionBytes));
    std::vector<std::uint8_t> supportData(static_cast<std::size_t>(supportBytes));
    const std::uint64_t shOffset =
        info.header.shOffset +
        probeStart * 3u * coefficientCount * sizeof(float);
    if (!readFileRange(file, shOffset, shBytes, shData.data(), error) ||
        !readFileRange(file, info.header.validityOffset + probeStart, probeCount,
                       validity.data(), error) ||
        (hasSky && !readFileRange(file,
                                  info.header.skyOcclusionOffset +
                                      probeStart * sizeof(Vec4),
                                  skyBytes, skyData.data(), error)) ||
        (hasProbeOcclusion &&
         !readFileRange(file,
                        info.header.probeOcclusionOffset + probeStart * 4u,
                        probeOcclusionBytes, probeOcclusionData.data(), error)) ||
        (hasSupport && !readFileRange(file,
                                      info.header.supportOffset +
                                          probeStart * sizeof(Vec3),
                                      supportBytes, supportData.data(), error))) {
        return false;
    }

    ApvVolume loaded;
    loaded.header = info.header;
    loaded.header.cellCount = 1;
    loaded.header.cellCounts[0] = 1;
    loaded.header.cellCounts[1] = 1;
    loaded.header.cellCounts[2] = 1;
    loaded.header.brickCount = cell.brickCount;
    loaded.header.probeCount = static_cast<std::uint32_t>(probeCount);
    loaded.header.min = cellMin;
    loaded.header.contentHash = 0;

    ApvCellDesc localCell = cell;
    localCell.coord[0] = 0;
    localCell.coord[1] = 0;
    localCell.coord[2] = 0;
    localCell.brickStart = 0;
    localCell.flags = 0;
    localCell.reserved = 0;
    localCell.reserved2 = 0;
    loaded.cells.push_back(localCell);
    loaded.bricks.assign(info.bricks.begin() + static_cast<std::ptrdiff_t>(cell.brickStart),
                         info.bricks.begin() +
                             static_cast<std::ptrdiff_t>(cell.brickStart + cell.brickCount));
    loaded.probes.resize(static_cast<std::size_t>(probeCount));
    loaded.validity = std::move(validity);
    if (hasSky) {
        loaded.skyOcclusion.resize(static_cast<std::size_t>(probeCount));
    }
    if (hasProbeOcclusion) {
        loaded.probeOcclusion.resize(static_cast<std::size_t>(probeCount));
    }
    if (hasSupport) {
        loaded.support.resize(static_cast<std::size_t>(probeCount));
    }

    for (std::size_t probeIndex = 0; probeIndex < loaded.probes.size(); ++probeIndex) {
        std::array<std::array<float, 9>, 3> coefficients{};
        for (std::size_t channel = 0; channel < 3; ++channel) {
            for (std::uint64_t coefficient = 0; coefficient < coefficientCount;
                 ++coefficient) {
                const std::size_t offset =
                    (probeIndex * 3 + channel) * coefficientCount + coefficient;
                const float value = readFloat(shData.data() + offset * sizeof(float));
                if (!std::isfinite(value)) {
                    return setError(error, "APV SH coefficients must be finite");
                }
                coefficients[channel][coefficient] = value;
            }
        }
        loaded.probes[probeIndex] = packUnitySHCoefficients(coefficients);
    }
    if (hasSky) {
        for (std::size_t probeIndex = 0; probeIndex < loaded.skyOcclusion.size();
             ++probeIndex) {
            float values[4]{};
            std::memcpy(values, skyData.data() + probeIndex * sizeof(values),
                        sizeof(values));
            loaded.skyOcclusion[probeIndex] =
                Vec4(values[0], values[1], values[2], values[3]);
        }
    }
    if (hasProbeOcclusion) {
        const auto decode = [](const std::uint8_t value) {
            return static_cast<float>(value) * (1.0f / 255.0f);
        };
        for (std::size_t probeIndex = 0; probeIndex < loaded.probeOcclusion.size();
             ++probeIndex) {
            const std::uint8_t* values =
                probeOcclusionData.data() + probeIndex * 4u;
            loaded.probeOcclusion[probeIndex] =
                Vec4(decode(values[0]), decode(values[1]), decode(values[2]),
                     decode(values[3]));
        }
    }
    if (hasSupport) {
        for (std::size_t probeIndex = 0; probeIndex < loaded.support.size();
             ++probeIndex) {
            float values[3]{};
            std::memcpy(values, supportData.data() + probeIndex * sizeof(values),
                        sizeof(values));
            loaded.support[probeIndex] = Vec3(values[0], values[1], values[2]);
        }
    }

    if (!validateApvVolume(loaded, error)) {
        return false;
    }
    volume = std::move(loaded);
    return true;
}

bool writeApvVolume(const std::filesystem::path& path, const ApvVolume& volume,
                    std::string* error) {
    ApvVolume normalized = volume;
    normalized.header.magic = kApvMagic;
    normalized.header.version = kApvVersion;
    normalized.header.headerSize = kApvHeaderSize;
    normalized.header.reserved0 = 0;
    normalized.header.probeOcclusionOffset = 0;
    normalized.header.cellCount = static_cast<std::uint32_t>(normalized.cells.size());
    normalized.header.brickCount = static_cast<std::uint32_t>(normalized.bricks.size());
    normalized.header.probeCount = static_cast<std::uint32_t>(normalized.probes.size());
    for (ApvCellDesc& cell : normalized.cells) {
        cell.flags = 0;
        cell.reserved = 0;
        cell.reserved2 = 0;
    }
    normalized.header.flags = 0;
    if (normalized.header.shBands == 2) {
        normalized.header.flags |= ApvFlagHasL2;
    }
    if (!normalized.skyOcclusion.empty()) {
        normalized.header.flags |= ApvFlagHasSkyOcclusion;
    }
    if (!normalized.probeOcclusion.empty()) {
        normalized.header.flags |= ApvFlagHasProbeOcclusion;
    }
    if (!normalized.support.empty()) {
        normalized.header.flags |= ApvFlagHasVirtualOffsets;
    }
    if (!validateApvVolume(normalized, error)) {
        return false;
    }

    const std::uint64_t coefficientCount = normalized.header.shBands == 1 ? 4u : 9u;
    std::vector<std::uint8_t> data(sizeof(ApvHeader), 0);
    const auto appendAligned = [&data]() {
        while ((data.size() & 15u) != 0) {
            data.push_back(0);
        }
        return static_cast<std::uint64_t>(data.size());
    };

    normalized.header.cellTableOffset = appendAligned();
    const auto* cellBytes = reinterpret_cast<const std::uint8_t*>(normalized.cells.data());
    data.insert(data.end(), cellBytes,
                cellBytes + normalized.cells.size() * sizeof(ApvCellDesc));

    normalized.header.brickTableOffset = appendAligned();
    const auto* brickBytes = reinterpret_cast<const std::uint8_t*>(normalized.bricks.data());
    data.insert(data.end(), brickBytes,
                brickBytes + normalized.bricks.size() * sizeof(ApvBrick));

    normalized.header.shOffset = appendAligned();
    for (const ecs::SHCoefficients& sh : normalized.probes) {
        const auto coefficients = unpackUnitySHCoefficients(sh);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            for (std::uint64_t coefficient = 0; coefficient < coefficientCount;
                 ++coefficient) {
                appendPod(data, coefficients[channel][coefficient]);
            }
        }
    }

    normalized.header.validityOffset = appendAligned();
    data.insert(data.end(), normalized.validity.begin(), normalized.validity.end());

    normalized.header.skyOcclusionOffset = 0;
    if (!normalized.skyOcclusion.empty()) {
        normalized.header.skyOcclusionOffset = appendAligned();
        for (const Vec4& value : normalized.skyOcclusion) {
            appendPod(data, value.x);
            appendPod(data, value.y);
            appendPod(data, value.z);
            appendPod(data, value.w);
        }
    }

    normalized.header.probeOcclusionOffset = 0;
    if (!normalized.probeOcclusion.empty()) {
        normalized.header.probeOcclusionOffset = appendAligned();
        for (const Vec4& value : normalized.probeOcclusion) {
            const auto encode = [](const float channel) {
                return static_cast<std::uint8_t>(
                    std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f));
            };
            data.push_back(encode(value.x));
            data.push_back(encode(value.y));
            data.push_back(encode(value.z));
            data.push_back(encode(value.w));
        }
    }

    normalized.header.supportOffset = 0;
    if (!normalized.support.empty()) {
        normalized.header.supportOffset = appendAligned();
        for (const Vec3& value : normalized.support) {
            appendPod(data, value.x);
            appendPod(data, value.y);
            appendPod(data, value.z);
        }
    }

    normalized.header.contentHash = 0;
    std::memcpy(data.data(), &normalized.header, sizeof(normalized.header));
    normalized.header.contentHash = computeApvContentHash(data.data(), data.size());
    std::memcpy(data.data(), &normalized.header, sizeof(normalized.header));

    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output.good()) {
        return setError(error, "failed to open APV file for writing: " + path.string());
    }
    output.write(reinterpret_cast<const char*>(data.data()),
                 static_cast<std::streamsize>(data.size()));
    if (!output.good()) {
        return setError(error, "failed to write APV file: " + path.string());
    }
    return true;
}

bool validateApvVolumeDesc(const ApvVolumeDesc& desc, const ApvVolume& volume,
                           std::string* error) {
    if (desc.name.empty()) {
        return setError(error, "APV volume description requires a name");
    }
    if (!finiteVec3(desc.min) || !finiteVec3(desc.max) ||
        !finiteVec3(desc.probeOffset)) {
        return setError(error, "APV volume '" + desc.name + "' bounds must be finite");
    }
    if (desc.max.x <= desc.min.x || desc.max.y <= desc.min.y ||
        desc.max.z <= desc.min.z) {
        return setError(error, "APV volume '" + desc.name +
                                   "' max must be greater than min on every axis");
    }
    if (!std::isfinite(desc.bake.virtualOffsetDistance) ||
        desc.bake.virtualOffsetDistance < 0.0f ||
        !std::isfinite(desc.bake.dilationDistance) ||
        desc.bake.dilationDistance < 0.0f ||
        !std::isfinite(desc.bake.denoiseDistance) ||
        desc.bake.denoiseDistance < 0.0f ||
        !std::isfinite(desc.bake.denoiseStrength) ||
        desc.bake.denoiseStrength < 0.0f || desc.bake.denoiseStrength > 1.0f ||
        desc.bake.denoiseIterations > 8) {
        return setError(error, "APV volume '" + desc.name +
                                   "' bake distances and denoise settings are invalid");
    }
    if (!std::isfinite(desc.minDistanceBetweenProbes) ||
        desc.minDistanceBetweenProbes <= 0.0f) {
        return setError(error, "APV volume '" + desc.name +
                                   "' minDistanceBetweenProbes must be greater than zero");
    }
    if (desc.simplificationLevels < 2 || desc.simplificationLevels > 5) {
        return setError(error, "APV volume '" + desc.name +
                                   "' simplificationLevels must be between 2 and 5");
    }
    if (desc.shBands != 1 && desc.shBands != 2) {
        return setError(error, "APV volume '" + desc.name + "' shBands must be 1 or 2");
    }
    if (desc.skyOcclusionBands != 1) {
        return setError(error, "APV volume '" + desc.name +
                                   "' skyOcclusionBands must be 1");
    }
    if (desc.shBands != volume.header.shBands) {
        return setError(error, "APV volume '" + desc.name +
                                   "' shBands does not match the file");
    }
    if (desc.simplificationLevels != volume.header.simplificationLevels) {
        return setError(error, "APV volume '" + desc.name +
                                   "' simplificationLevels does not match the file");
    }
    const float tolerance = 1.0e-4f * std::max(1.0f, desc.minDistanceBetweenProbes);
    if (std::fabs(desc.minDistanceBetweenProbes -
                  volume.header.minDistanceBetweenProbes) > tolerance) {
        return setError(error, "APV volume '" + desc.name +
                                   "' minDistanceBetweenProbes does not match the file");
    }
    const bool hasSky = (volume.header.flags & ApvFlagHasSkyOcclusion) != 0;
    if ((desc.sky == ApvSkyMode::Occlusion) != hasSky) {
        return setError(error, "APV volume '" + desc.name +
                                   "' sky mode does not match the file");
    }
    const bool hasProbeOcclusion =
        (volume.header.flags & ApvFlagHasProbeOcclusion) != 0;
    if (desc.bake.probeOcclusion != hasProbeOcclusion) {
        return setError(error, "APV volume '" + desc.name +
                                   "' probe occlusion setting does not match the file");
    }
    return true;
}

ecs::SHCoefficients combineApvSkyOcclusion(
    const ecs::SHCoefficients& staticSH, const Vec4& skyOcclusion,
    const ecs::SHCoefficients& skySH, const std::uint32_t shBands) {
    auto coefficients = unpackUnitySHCoefficients(staticSH);
    std::array<float, 3> skyColor{};
    if (isConstantSkySH(skySH, skyColor)) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
            const float color = std::max(skyColor[channel], 0.0f);
            coefficients[channel][0] += skyOcclusion.x * color;
            coefficients[channel][1] += skyOcclusion.z * color;
            coefficients[channel][2] += skyOcclusion.w * color;
            coefficients[channel][3] += skyOcclusion.y * color;
        }
        return packUnitySHCoefficients(coefficients, staticSH.sh[7]);
    }

    const std::uint32_t coefficientCount = shBands == 2 ? 9u : 4u;
    const std::uint32_t sampleCount = shBands == 2 ? 32u : 16u;
    std::array<std::array<double, 9>, 3> contribution{};
    for (std::uint32_t sample = 0; sample < sampleCount; ++sample) {
        const Vec3 direction = sampleCombineDirection(sample, sampleCount);
        const float visibility = skyOcclusionVisibility(skyOcclusion, direction);
        if (visibility <= 0.0f) {
            continue;
        }
        const Vec3 sky = evaluateSH9(skySH, direction);
        const std::array<float, 9> basis = shCombineBasis(direction);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            const float channelValue = channel == 0 ? sky.x : (channel == 1 ? sky.y : sky.z);
            for (std::uint32_t index = 0; index < coefficientCount; ++index) {
                contribution[channel][index] +=
                    static_cast<double>(channelValue * visibility * basis[index]) /
                    static_cast<double>(sampleCount);
            }
        }
    }
    for (std::size_t channel = 0; channel < 3; ++channel) {
        for (std::uint32_t index = 0; index < coefficientCount; ++index) {
            coefficients[channel][index] += static_cast<float>(contribution[channel][index]);
        }
    }
    return packUnitySHCoefficients(coefficients, staticSH.sh[7]);
}

namespace {

bool sampleApvVolumeSHInternal(const ApvVolume& volume, const Vec3 position,
                               const ecs::SHCoefficients* skySH,
                               ecs::SHCoefficients& sh, ApvSampleInfo* info,
                               std::string* error) {
    const auto fail = [&](const ApvSampleStatus status, std::string message) {
        setSampleInfo(info, status, 0, false, false);
        return setError(error, std::move(message));
    };
    const ApvHeader& header = volume.header;
    if (header.probeCount == 0 || volume.probes.size() != header.probeCount ||
        volume.validity.size() != header.probeCount || volume.cells.empty() ||
        volume.bricks.empty() ||
        (!volume.skyOcclusion.empty() &&
         volume.skyOcclusion.size() != header.probeCount)) {
        return fail(ApvSampleStatus::InvalidVolume, "APV volume is not loaded");
    }
    if (!finiteVec3(position)) {
        return fail(ApvSampleStatus::InvalidVolume,
                    "APV sample position must be finite");
    }
    if (!std::isfinite(header.minDistanceBetweenProbes) ||
        header.minDistanceBetweenProbes <= 0.0f) {
        return fail(ApvSampleStatus::InvalidVolume,
                    "APV volume has an invalid minDistanceBetweenProbes");
    }

    const float brickSize0 = 3.0f * header.minDistanceBetweenProbes;
    const float cellSize = brickSize0 *
                           static_cast<float>(powerOfThree(header.simplificationLevels));
    if (cellSize <= 0.0f) {
        return fail(ApvSampleStatus::InvalidVolume,
                    "APV volume has an invalid cell size");
    }
    const Vec3 cellMax(header.min.x + cellSize * static_cast<float>(header.cellCounts[0]),
                       header.min.y + cellSize * static_cast<float>(header.cellCounts[1]),
                       header.min.z + cellSize * static_cast<float>(header.cellCounts[2]));
    if (position.x < header.min.x || position.y < header.min.y ||
        position.z < header.min.z || position.x >= cellMax.x || position.y >= cellMax.y ||
        position.z >= cellMax.z) {
        return fail(ApvSampleStatus::OutsideVolume,
                    "APV sample position is outside the volume");
    }

    std::int32_t cellCoord[3]{};
    cellCoord[0] = static_cast<std::int32_t>(
        std::floor((position.x - header.min.x) / cellSize));
    cellCoord[1] = static_cast<std::int32_t>(
        std::floor((position.y - header.min.y) / cellSize));
    cellCoord[2] = static_cast<std::int32_t>(
        std::floor((position.z - header.min.z) / cellSize));
    const ApvCellDesc* cell = nullptr;
    for (const ApvCellDesc& candidate : volume.cells) {
        if (candidate.coord[0] == cellCoord[0] && candidate.coord[1] == cellCoord[1] &&
            candidate.coord[2] == cellCoord[2]) {
            cell = &candidate;
            break;
        }
    }
    if (cell == nullptr) {
        return fail(ApvSampleStatus::MissingCell, "APV sample position has no cell");
    }

    const Vec3 cellMin(header.min.x + static_cast<float>(cell->coord[0]) * cellSize,
                       header.min.y + static_cast<float>(cell->coord[1]) * cellSize,
                       header.min.z + static_cast<float>(cell->coord[2]) * cellSize);
    const ApvBrick* brick = nullptr;
    std::uint32_t brickIndex = 0;
    float brickSpan = 0.0f;
    Vec3 brickMin{};
    for (std::uint32_t local = 0; local < cell->brickCount; ++local) {
        const std::uint32_t candidateIndex = cell->brickStart + local;
        const ApvBrick& candidate = volume.bricks[candidateIndex];
        const float span = brickSize0 *
                           static_cast<float>(powerOfThree(candidate.subdivisionLevel));
        const Vec3 candidateMin(
            cellMin.x + static_cast<float>(candidate.position[0]) * brickSize0,
            cellMin.y + static_cast<float>(candidate.position[1]) * brickSize0,
            cellMin.z + static_cast<float>(candidate.position[2]) * brickSize0);
        if (position.x >= candidateMin.x && position.y >= candidateMin.y &&
            position.z >= candidateMin.z && position.x < candidateMin.x + span &&
            position.y < candidateMin.y + span && position.z < candidateMin.z + span) {
            brick = &candidate;
            brickIndex = candidateIndex;
            brickSpan = span;
            brickMin = candidateMin;
            break;
        }
    }
    if (brick == nullptr) {
        return fail(ApvSampleStatus::MissingBrick, "APV sample position has no brick");
    }

    const float spacing = brickSpan / 3.0f;
    const auto axisSample = [spacing](const float value, const float origin,
                                      std::uint32_t& base, float& fraction) {
        const float local = (value - origin) / spacing;
        const float clamped = std::clamp(local, 0.0f, 3.0f);
        base = static_cast<std::uint32_t>(std::floor(clamped));
        if (base > 2) {
            base = 2;
        }
        fraction = std::clamp(clamped - static_cast<float>(base), 0.0f, 1.0f);
    };
    std::uint32_t baseX = 0;
    std::uint32_t baseY = 0;
    std::uint32_t baseZ = 0;
    float fractionX = 0.0f;
    float fractionY = 0.0f;
    float fractionZ = 0.0f;
    axisSample(position.x, brickMin.x, baseX, fractionX);
    axisSample(position.y, brickMin.y, baseY, fractionY);
    axisSample(position.z, brickMin.z, baseZ, fractionZ);

    const bool hasSkyOcclusion = !volume.skyOcclusion.empty();
    const bool hasProbeOcclusion = !volume.probeOcclusion.empty();
    ecs::SHCoefficients result;
    Vec4 occlusion;
    Vec4 probeOcclusion(0.0f, 0.0f, 0.0f, 0.0f);
    float totalWeight = 0.0f;
    std::uint32_t invalidProbes = 0;
    for (std::uint32_t corner = 0; corner < 8; ++corner) {
        const bool useX1 = (corner & 1u) != 0;
        const bool useY1 = (corner & 2u) != 0;
        const bool useZ1 = (corner & 4u) != 0;
        const std::uint32_t localX = useX1 ? baseX + 1 : baseX;
        const std::uint32_t localY = useY1 ? baseY + 1 : baseY;
        const std::uint32_t localZ = useZ1 ? baseZ + 1 : baseZ;
        const std::uint32_t localIndex = localX + 4u * (localY + 4u * localZ);
        const std::size_t probeIndex =
            static_cast<std::size_t>(brickIndex) * kApvProbesPerBrick + localIndex;
        if (probeIndex >= volume.probes.size() || probeIndex >= volume.validity.size()) {
            return fail(ApvSampleStatus::InvalidVolume,
                        "APV probe index is outside the volume");
        }
        const std::uint8_t validity = volume.validity[probeIndex];
        if (validity == 0) {
            ++invalidProbes;
        }
        const float weight = (useX1 ? fractionX : 1.0f - fractionX) *
                             (useY1 ? fractionY : 1.0f - fractionY) *
                             (useZ1 ? fractionZ : 1.0f - fractionZ) *
                             (static_cast<float>(validity) / 255.0f);
        if (weight <= 0.0f) {
            continue;
        }
        const ecs::SHCoefficients& source = volume.probes[probeIndex];
        for (std::size_t coefficient = 0; coefficient < result.sh.size(); ++coefficient) {
            const Vec4& value = source.sh[coefficient];
            Vec4& destination = result.sh[coefficient];
            destination.x += value.x * weight;
            destination.y += value.y * weight;
            destination.z += value.z * weight;
            destination.w += value.w * weight;
        }
        if (hasSkyOcclusion) {
            const Vec4& sourceOcclusion = volume.skyOcclusion[probeIndex];
            occlusion.x += sourceOcclusion.x * weight;
            occlusion.y += sourceOcclusion.y * weight;
            occlusion.z += sourceOcclusion.z * weight;
            occlusion.w += sourceOcclusion.w * weight;
        }
        if (hasProbeOcclusion) {
            const Vec4& sourceOcclusion = volume.probeOcclusion[probeIndex];
            probeOcclusion.x += sourceOcclusion.x * weight;
            probeOcclusion.y += sourceOcclusion.y * weight;
            probeOcclusion.z += sourceOcclusion.z * weight;
            probeOcclusion.w += sourceOcclusion.w * weight;
        }
        totalWeight += weight;
    }

    bool combinedSky = false;
    if (totalWeight > 1.0e-8f) {
        const float inverseWeight = 1.0f / totalWeight;
        for (Vec4& coefficient : result.sh) {
            coefficient.x *= inverseWeight;
            coefficient.y *= inverseWeight;
            coefficient.z *= inverseWeight;
            coefficient.w *= inverseWeight;
        }
        if (hasSkyOcclusion) {
            occlusion.x *= inverseWeight;
            occlusion.y *= inverseWeight;
            occlusion.z *= inverseWeight;
            occlusion.w *= inverseWeight;
        }
        if (hasProbeOcclusion) {
            probeOcclusion.x *= inverseWeight;
            probeOcclusion.y *= inverseWeight;
            probeOcclusion.z *= inverseWeight;
            probeOcclusion.w *= inverseWeight;
            result.sh[7] = probeOcclusion;
        }
        if (hasSkyOcclusion && skySH != nullptr) {
            result = combineApvSkyOcclusion(result, occlusion, *skySH, header.shBands);
            combinedSky = true;
        }
        sh = result;
        setSampleInfo(info, ApvSampleStatus::Success, invalidProbes, false, combinedSky);
        return true;
    }

    float nearestDistance = std::numeric_limits<float>::max();
    std::size_t nearestIndex = volume.probes.size();
    for (std::uint32_t localZ = 0; localZ < kApvProbesPerBrickAxis; ++localZ) {
        for (std::uint32_t localY = 0; localY < kApvProbesPerBrickAxis; ++localY) {
            for (std::uint32_t localX = 0; localX < kApvProbesPerBrickAxis; ++localX) {
                const std::uint32_t localIndex =
                    localX + 4u * (localY + 4u * localZ);
                const std::size_t probeIndex =
                    static_cast<std::size_t>(brickIndex) * kApvProbesPerBrick + localIndex;
                if (probeIndex >= volume.validity.size() ||
                    volume.validity[probeIndex] == 0) {
                    continue;
                }
                const Vec3 probePosition(
                    brickMin.x + static_cast<float>(localX) * spacing,
                    brickMin.y + static_cast<float>(localY) * spacing,
                    brickMin.z + static_cast<float>(localZ) * spacing);
                const Vec3 delta = position - probePosition;
                const float distance = delta.x * delta.x + delta.y * delta.y +
                                       delta.z * delta.z;
                if (distance < nearestDistance) {
                    nearestDistance = distance;
                    nearestIndex = probeIndex;
                }
            }
        }
    }
    if (nearestIndex >= volume.probes.size()) {
        setSampleInfo(info, ApvSampleStatus::NoValidProbes, invalidProbes, false, false);
        return setError(error, "APV brick has no valid probes");
    }
    result = volume.probes[nearestIndex];
    if (hasProbeOcclusion) {
        result.sh[7] = volume.probeOcclusion[nearestIndex];
    }
    if (hasSkyOcclusion && skySH != nullptr) {
        result = combineApvSkyOcclusion(result, volume.skyOcclusion[nearestIndex], *skySH,
                                        header.shBands);
        combinedSky = true;
    }
    sh = result;
    setSampleInfo(info, ApvSampleStatus::Success, invalidProbes, true, combinedSky);
    return true;
}

} // namespace

bool sampleApvVolumeSH(const ApvVolume& volume, const Vec3 position,
                       ecs::SHCoefficients& sh, std::string* error) {
    return sampleApvVolumeSHInternal(volume, position, nullptr, sh, nullptr, error);
}

bool sampleApvVolumeSH(const ApvVolume& volume, const Vec3 position,
                       ecs::SHCoefficients& sh, ApvSampleInfo* info,
                       std::string* error) {
    return sampleApvVolumeSHInternal(volume, position, nullptr, sh, info, error);
}

bool sampleApvVolumeSHWithSky(const ApvVolume& volume, const Vec3 position,
                              const ecs::SHCoefficients& skySH,
                              ecs::SHCoefficients& sh, ApvSampleInfo* info,
                              std::string* error) {
    return sampleApvVolumeSHInternal(volume, position, &skySH, sh, info, error);
}

std::size_t updateApvProbeEntities(entt::registry& registry,
                                   const std::vector<ApvVolume>& volumes,
                                   std::string* error) {
    ApvRuntimeSettings settings;
    return updateApvProbeEntities(registry, volumes, settings, nullptr, error);
}

std::size_t updateApvProbeEntities(entt::registry& registry,
                                   const std::vector<ApvVolume>& volumes,
                                   const ApvRuntimeSettings& settings,
                                   ApvUpdateStats* stats, std::string* error) {
    if (stats != nullptr) {
        *stats = {};
    }
    if (volumes.empty()) {
        return 0;
    }
    for (const ApvVolume& volume : volumes) {
        if (!validateApvVolume(volume, error)) {
            return 0;
        }
    }

    std::vector<std::int32_t> fallbackIndices(volumes.size(), -1);
    const std::vector<LightProbeVolume>* fallbackVolumes = settings.fallbackVolumes;
    if (fallbackVolumes != nullptr) {
        for (std::size_t volumeIndex = 0; volumeIndex < volumes.size(); ++volumeIndex) {
            const ApvVolume& volume = volumes[volumeIndex];
            if (volume.fallback != ApvFallbackMode::Volume ||
                volume.fallbackVolumeName.empty()) {
                continue;
            }
            const auto it = std::find_if(
                fallbackVolumes->begin(), fallbackVolumes->end(),
                [&volume](const LightProbeVolume& candidate) {
                    return candidate.name == volume.fallbackVolumeName;
                });
            if (it != fallbackVolumes->end()) {
                fallbackIndices[volumeIndex] =
                    static_cast<std::int32_t>(std::distance(fallbackVolumes->begin(), it));
            }
        }
    }

    ApvUpdateStats localStats;
    ApvUpdateStats& out = stats != nullptr ? *stats : localStats;
    const float moveEpsilon = std::max(settings.moveEpsilon, 0.0f);
    const float moveEpsilonSq = moveEpsilon * moveEpsilon;
    auto view = registry.view<ecs::ApvProbeTag, ecs::LocalToWorld,
                              ecs::BuiltinMaterialPropertyUnity_SHCoefficients>();
    for (const entt::entity entity : view) {
        ++out.entities;
        ecs::ApvProbeTag& tag = view.get<ecs::ApvProbeTag>(entity);
        if (tag.volumeIndex >= volumes.size()) {
            setError(error, "APV probe references an unknown volume");
            return out.patched;
        }
        const ApvVolume& volume = volumes[tag.volumeIndex];
        const ecs::LocalToWorld& transform = view.get<ecs::LocalToWorld>(entity);
        const Vec3 position(transform.value.values[12], transform.value.values[13],
                            transform.value.values[14]);
        const Vec3 delta = position - tag.lastPosition;
        const bool moved = !tag.hasLastPosition ||
                           delta.x * delta.x + delta.y * delta.y + delta.z * delta.z >
                               moveEpsilonSq;
        const bool hasSkyOcclusion = !volume.skyOcclusion.empty();
        const bool skyDirty =
            settings.sky.enabled && hasSkyOcclusion &&
            (!tag.hasLastSkyRevision || tag.lastSkyRevision != settings.sky.revision);
        if (!moved && !skyDirty) {
            ++out.skipped;
            continue;
        }
        if (moved) {
            ++out.moved;
        }
        if (skyDirty) {
            ++out.skyUpdates;
        }

        ecs::SHCoefficients sampled;
        ApvSampleInfo sampleInfo;
        bool sampledOk = false;
        std::string sampleError;
        if (settings.sky.enabled) {
            sampledOk = sampleApvVolumeSHWithSky(volume, position, settings.sky.sh, sampled,
                                                  &sampleInfo, &sampleError);
        } else {
            sampledOk = sampleApvVolumeSH(volume, position, sampled, &sampleInfo,
                                          &sampleError);
        }
        if (sampledOk) {
            ++out.sampled;
            out.invalidProbes += sampleInfo.invalidProbes;
        } else {
            ++out.fallbacks;
            out.invalidProbes += sampleInfo.invalidProbes;
            bool usedVolume = false;
            if (sampleInfo.status != ApvSampleStatus::InvalidVolume &&
                volume.fallback == ApvFallbackMode::Volume &&
                fallbackIndices[tag.volumeIndex] >= 0) {
                const LightProbeVolume& fallback =
                    (*fallbackVolumes)[static_cast<std::size_t>(
                        fallbackIndices[tag.volumeIndex])];
                std::string fallbackError;
                if (sampleLightProbeVolumeSH(fallback, position, sampled, &fallbackError)) {
                    usedVolume = true;
                    ++out.volumeFallbacks;
                }
            }
            if (!usedVolume) {
                sampled = settings.ambientSH;
                ++out.ambientFallbacks;
            }
        }

        ecs::BuiltinMaterialPropertyUnity_SHCoefficients& component =
            view.get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity);
        if (component.value != sampled) {
            registry.patch<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
                entity, [&sampled](ecs::BuiltinMaterialPropertyUnity_SHCoefficients& value) {
                    value.value = sampled;
                });
            ++out.patched;
        }
        if (sampledOk) {
            tag.lastPosition = position;
            tag.hasLastPosition = true;
            if (settings.sky.enabled && hasSkyOcclusion) {
                tag.lastSkyRevision = settings.sky.revision;
                tag.hasLastSkyRevision = true;
            }
        }
    }
    return out.patched;
}

struct ApvCellStreamer::Impl {
    struct AsyncLoad {
        std::mutex mutex;
        bool ready = false;
        bool canceled = false;
        bool ok = false;
        ApvVolume volume;
        std::string error;
    };

    struct Cell {
        ApvCellState state = ApvCellState::NotLoaded;
        std::uint32_t refCount = 0;
        int priority = 0;
        std::uint64_t revision = 0;
        std::string error;
        std::unique_ptr<ApvVolume> payload;
        hbg::ecs_asset::PriorityTaskPool::Handle task;
        std::shared_ptr<AsyncLoad> async;
    };

    struct Volume {
        ApvStreamingVolumeDesc desc;
        std::shared_ptr<const ApvVolumeInfo> info;
        std::vector<Cell> cells;
        std::vector<std::uint8_t> cameraCells;
        bool open = true;
    };

    explicit Impl(const unsigned workerCount) : pool(workerCount) {}

    Volume* volume(const std::uint32_t volumeIndex) noexcept {
        return volumeIndex < volumes.size() && volumes[volumeIndex].open
                   ? &volumes[volumeIndex]
                   : nullptr;
    }

    const Volume* volume(const std::uint32_t volumeIndex) const noexcept {
        return volumeIndex < volumes.size() && volumes[volumeIndex].open
                   ? &volumes[volumeIndex]
                   : nullptr;
    }

    static float cellSize(const ApvHeader& header) noexcept {
        return 3.0f * header.minDistanceBetweenProbes *
               static_cast<float>(powerOfThree(header.simplificationLevels));
    }

    static void cellBounds(const Volume& source, const ApvCellDesc& cell,
                           Vec3& min, Vec3& max) noexcept {
        const float size = cellSize(source.info->header);
        min = Vec3(source.info->header.min.x +
                       static_cast<float>(cell.coord[0]) * size,
                   source.info->header.min.y +
                       static_cast<float>(cell.coord[1]) * size,
                   source.info->header.min.z +
                       static_cast<float>(cell.coord[2]) * size);
        max = Vec3(min.x + size, min.y + size, min.z + size);
    }

    static float distanceSquaredToBox(const Vec3& point, const Vec3& min,
                                      const Vec3& max) noexcept {
        const auto axis = [](const float value, const float low, const float high) {
            if (value < low) {
                const float delta = low - value;
                return delta * delta;
            }
            if (value > high) {
                const float delta = value - high;
                return delta * delta;
            }
            return 0.0f;
        };
        return axis(point.x, min.x, max.x) + axis(point.y, min.y, max.y) +
               axis(point.z, min.z, max.z);
    }

    static int priorityForDistance(const float distanceSquared) noexcept {
        return -static_cast<int>(
            std::min(distanceSquared, 1.0e9f));
    }

    void cancel(Cell& cell) noexcept {
        if (cell.async != nullptr) {
            std::lock_guard lock(cell.async->mutex);
            cell.async->canceled = true;
            cell.async->ready = false;
            cell.async->volume = {};
        }
        if (cell.task) {
            pool.cancel(cell.task);
        }
        cell.task = {};
        cell.async.reset();
    }

    std::vector<Volume> volumes;
    hbg::ecs_asset::PriorityTaskPool pool;
    std::size_t cellLoads = 0;
    std::size_t cellUnloads = 0;
};

ApvCellStreamer::ApvCellStreamer(const unsigned workerCount)
    : m_impl(std::make_unique<Impl>(workerCount)) {}

ApvCellStreamer::~ApvCellStreamer() {
    for (Impl::Volume& volume : m_impl->volumes) {
        for (Impl::Cell& cell : volume.cells) {
            m_impl->cancel(cell);
        }
    }
}

bool ApvCellStreamer::openVolume(const ApvStreamingVolumeDesc& desc,
                                 std::uint32_t& volumeIndex, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (desc.name.empty()) {
        return setError(error, "APV streaming volume requires a name");
    }
    if (desc.path.empty()) {
        return setError(error, "APV streaming volume requires a data path");
    }
    for (const Impl::Volume& existing : m_impl->volumes) {
        if (existing.open && existing.desc.name == desc.name) {
            return setError(error, "APV streaming volume name is already open: " +
                                       desc.name);
        }
    }

    auto info = std::make_shared<ApvVolumeInfo>();
    if (!loadApvVolumeInfo(desc.path, *info, error)) {
        return false;
    }

    Impl::Volume volume;
    volume.desc = desc;
    volume.info = std::move(info);
    volume.cells.resize(volume.info->cells.size());
    volume.cameraCells.assign(volume.cells.size(), 0);
    volumeIndex = static_cast<std::uint32_t>(m_impl->volumes.size());
    m_impl->volumes.push_back(std::move(volume));
    return true;
}

bool ApvCellStreamer::closeVolume(const std::uint32_t volumeIndex,
                                  std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    Impl::Volume* volume = m_impl->volume(volumeIndex);
    if (volume == nullptr) {
        return setError(error, "APV streaming volume is not open");
    }

    for (std::uint32_t index = 0; index < volume->cells.size(); ++index) {
        if (volume->cameraCells[index] != 0) {
            std::string releaseError;
            releaseCell(volumeIndex, index, &releaseError);
        }
    }
    for (Impl::Cell& cell : volume->cells) {
        if (cell.state == ApvCellState::Loaded) {
            ++m_impl->cellUnloads;
        }
        m_impl->cancel(cell);
        cell.payload.reset();
        cell.state = ApvCellState::NotLoaded;
        ++cell.revision;
    }
    volume->cameraCells.assign(volume->cells.size(), 0);
    volume->cells.clear();
    volume->info.reset();
    volume->open = false;
    return true;
}

bool ApvCellStreamer::requestCell(const std::uint32_t volumeIndex,
                                  const std::uint32_t cellIndex, const int priority,
                                  std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    Impl::Volume* volume = m_impl->volume(volumeIndex);
    if (volume == nullptr) {
        return setError(error, "APV streaming volume is not open");
    }
    if (cellIndex >= volume->cells.size()) {
        return setError(error, "APV streaming cell index is outside the volume");
    }

    Impl::Cell& cell = volume->cells[cellIndex];
    if (cell.state == ApvCellState::Loaded) {
        ++cell.refCount;
        if (priority > cell.priority) {
            cell.priority = priority;
        }
        return true;
    }
    if (cell.state == ApvCellState::Loading) {
        ++cell.refCount;
        if (priority > cell.priority) {
            cell.priority = priority;
            m_impl->pool.reprioritize(cell.task, priority);
        }
        return true;
    }

    ++cell.refCount;
    cell.state = ApvCellState::Loading;
    cell.priority = priority;
    cell.error.clear();
    cell.payload.reset();
    ++cell.revision;
    cell.async = std::make_shared<Impl::AsyncLoad>();
    const std::shared_ptr<Impl::AsyncLoad> async = cell.async;
    const std::shared_ptr<const ApvVolumeInfo> info = volume->info;
    const std::filesystem::path path = volume->desc.path;
    try {
        cell.task = m_impl->pool.submit(
            priority, [path, info, cellIndex, async]() {
                ApvVolume loaded;
                std::string loadError;
                bool ok = false;
                try {
                    ok = loadApvVolumeCell(path, *info, cellIndex, loaded, &loadError);
                } catch (const std::exception& exception) {
                    loadError = "APV cell load failed: " +
                                std::string(exception.what());
                } catch (...) {
                    loadError = "APV cell load failed";
                }
                std::lock_guard lock(async->mutex);
                if (!async->canceled) {
                    async->ok = ok;
                    async->volume = std::move(loaded);
                    async->error = std::move(loadError);
                    async->ready = true;
                }
            });
    } catch (const std::exception& exception) {
        cell.state = ApvCellState::Failed;
        cell.refCount = 0;
        cell.error = "failed to start APV cell load: " +
                     std::string(exception.what());
        cell.async.reset();
        ++cell.revision;
        return setError(error, cell.error);
    }
    return true;
}

bool ApvCellStreamer::releaseCell(const std::uint32_t volumeIndex,
                                  const std::uint32_t cellIndex,
                                  std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    Impl::Volume* volume = m_impl->volume(volumeIndex);
    if (volume == nullptr) {
        return setError(error, "APV streaming volume is not open");
    }
    if (cellIndex >= volume->cells.size()) {
        return setError(error, "APV streaming cell index is outside the volume");
    }

    Impl::Cell& cell = volume->cells[cellIndex];
    if (cell.refCount == 0) {
        return setError(error, "APV streaming cell is not acquired");
    }
    --cell.refCount;
    if (cell.refCount != 0) {
        return true;
    }

    switch (cell.state) {
    case ApvCellState::Loaded:
        cell.payload.reset();
        ++m_impl->cellUnloads;
        break;
    case ApvCellState::Loading:
        m_impl->cancel(cell);
        break;
    case ApvCellState::Failed:
    case ApvCellState::NotLoaded:
        break;
    }
    cell.state = ApvCellState::NotLoaded;
    cell.error.clear();
    ++cell.revision;
    return true;
}

bool ApvCellStreamer::setCellPriority(const std::uint32_t volumeIndex,
                                      const std::uint32_t cellIndex,
                                      const int priority, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    Impl::Volume* volume = m_impl->volume(volumeIndex);
    if (volume == nullptr) {
        return setError(error, "APV streaming volume is not open");
    }
    if (cellIndex >= volume->cells.size()) {
        return setError(error, "APV streaming cell index is outside the volume");
    }
    Impl::Cell& cell = volume->cells[cellIndex];
    cell.priority = priority;
    if (cell.state == ApvCellState::Loading) {
        m_impl->pool.reprioritize(cell.task, priority);
    }
    return true;
}

bool ApvCellStreamer::setCamera(const std::uint32_t volumeIndex,
                                const Vec3 cameraPosition,
                                const std::uint32_t maxCells, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    Impl::Volume* volume = m_impl->volume(volumeIndex);
    if (volume == nullptr) {
        return setError(error, "APV streaming volume is not open");
    }
    if (!finiteVec3(cameraPosition)) {
        return setError(error, "APV streaming camera position must be finite");
    }

    std::vector<std::pair<float, std::uint32_t>> distances;
    distances.reserve(volume->cells.size());
    for (std::uint32_t index = 0; index < volume->cells.size(); ++index) {
        Vec3 min;
        Vec3 max;
        Impl::cellBounds(*volume, volume->info->cells[index], min, max);
        distances.emplace_back(
            Impl::distanceSquaredToBox(cameraPosition, min, max), index);
    }
    std::sort(distances.begin(), distances.end(),
              [](const auto& lhs, const auto& rhs) {
                  return lhs.first < rhs.first ||
                         (lhs.first == rhs.first && lhs.second < rhs.second);
              });

    const std::size_t limit =
        maxCells == 0 ? distances.size()
                      : std::min<std::size_t>(maxCells, distances.size());
    std::vector<std::uint8_t> selected(volume->cells.size(), 0);
    for (std::size_t index = 0; index < limit; ++index) {
        selected[distances[index].second] = 1;
    }

    for (std::uint32_t index = 0; index < volume->cells.size(); ++index) {
        if (volume->cameraCells[index] != 0 && selected[index] == 0) {
            volume->cameraCells[index] = 0;
            std::string releaseError;
            releaseCell(volumeIndex, index, &releaseError);
        }
    }
    for (std::size_t index = 0; index < limit; ++index) {
        const std::uint32_t cellIndex = distances[index].second;
        if (volume->cameraCells[cellIndex] != 0) {
            continue;
        }
        if (!requestCell(volumeIndex, cellIndex,
                         Impl::priorityForDistance(distances[index].first), error)) {
            return false;
        }
        volume->cameraCells[cellIndex] = 1;
    }
    return true;
}

bool ApvCellStreamer::clearCamera(const std::uint32_t volumeIndex,
                                  std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    Impl::Volume* volume = m_impl->volume(volumeIndex);
    if (volume == nullptr) {
        return setError(error, "APV streaming volume is not open");
    }
    for (std::uint32_t index = 0; index < volume->cameraCells.size(); ++index) {
        if (volume->cameraCells[index] == 0) {
            continue;
        }
        volume->cameraCells[index] = 0;
        std::string releaseError;
        releaseCell(volumeIndex, index, &releaseError);
    }
    return true;
}

bool ApvCellStreamer::poll(std::string* error) {
    if (error != nullptr) {
        error->clear();
    }

    bool success = true;
    for (std::uint32_t volumeIndex = 0; volumeIndex < m_impl->volumes.size();
         ++volumeIndex) {
        Impl::Volume& volume = m_impl->volumes[volumeIndex];
        for (std::uint32_t cellIndex = 0; cellIndex < volume.cells.size(); ++cellIndex) {
            Impl::Cell& cell = volume.cells[cellIndex];
            if (cell.state != ApvCellState::Loading) {
                continue;
            }
            if (cell.refCount == 0) {
                m_impl->cancel(cell);
                cell.state = ApvCellState::NotLoaded;
                ++cell.revision;
                continue;
            }

            ApvVolume loaded;
            std::string loadError;
            bool ok = false;
            const auto takeResult = [&]() {
                if (cell.async == nullptr) {
                    return false;
                }
                std::lock_guard lock(cell.async->mutex);
                if (!cell.async->ready) {
                    return false;
                }
                cell.async->ready = false;
                ok = cell.async->ok;
                loaded = std::move(cell.async->volume);
                loadError = std::move(cell.async->error);
                return true;
            };
            bool ready = takeResult();
            if (!ready && cell.task &&
                hbg::ecs_asset::PriorityTaskPool::isDone(cell.task)) {
                ready = takeResult();
                if (!ready) {
                    cell.task = {};
                    cell.async.reset();
                    cell.state = ApvCellState::Failed;
                    cell.error = "APV cell load task ended without a result";
                    ++cell.revision;
                    if (error != nullptr) {
                        *error = cell.error;
                    }
                    success = false;
                    continue;
                }
            }
            if (!ready) {
                continue;
            }

            cell.task = {};
            cell.async.reset();
            if (!ok) {
                cell.state = ApvCellState::Failed;
                cell.error = loadError.empty() ? "APV cell load failed" : loadError;
                ++cell.revision;
                if (error != nullptr) {
                    *error = cell.error;
                }
                success = false;
                continue;
            }

            cell.payload = std::make_unique<ApvVolume>(std::move(loaded));
            cell.state = ApvCellState::Loaded;
            cell.error.clear();
            ++cell.revision;
            ++m_impl->cellLoads;
        }
    }
    return success;
}

std::size_t ApvCellStreamer::volumeCount() const noexcept {
    return m_impl->volumes.size();
}

bool ApvCellStreamer::volumeOpen(const std::uint32_t volumeIndex) const noexcept {
    return m_impl->volume(volumeIndex) != nullptr;
}

const ApvVolumeInfo* ApvCellStreamer::volumeInfo(
    const std::uint32_t volumeIndex) const noexcept {
    const Impl::Volume* volume = m_impl->volume(volumeIndex);
    return volume != nullptr ? volume->info.get() : nullptr;
}

const std::string& ApvCellStreamer::volumeName(
    const std::uint32_t volumeIndex) const noexcept {
    static const std::string empty;
    const Impl::Volume* volume = m_impl->volume(volumeIndex);
    return volume != nullptr ? volume->desc.name : empty;
}

const ApvVolume* ApvCellStreamer::loadedCellPayload(
    const std::uint32_t volumeIndex, const std::uint32_t cellIndex) const noexcept {
    const Impl::Volume* volume = m_impl->volume(volumeIndex);
    if (volume == nullptr || cellIndex >= volume->cells.size()) {
        return nullptr;
    }
    const Impl::Cell& cell = volume->cells[cellIndex];
    return cell.state == ApvCellState::Loaded ? cell.payload.get() : nullptr;
}

bool ApvCellStreamer::volumeHasSkyOcclusion(
    const std::uint32_t volumeIndex) const noexcept {
    const Impl::Volume* volume = m_impl->volume(volumeIndex);
    return volume != nullptr &&
           (volume->info->header.flags & ApvFlagHasSkyOcclusion) != 0;
}

ApvFallbackMode ApvCellStreamer::volumeFallback(
    const std::uint32_t volumeIndex) const noexcept {
    const Impl::Volume* volume = m_impl->volume(volumeIndex);
    return volume != nullptr ? volume->desc.fallback : ApvFallbackMode::Ambient;
}

const std::string& ApvCellStreamer::volumeFallbackVolume(
    const std::uint32_t volumeIndex) const noexcept {
    static const std::string empty;
    const Impl::Volume* volume = m_impl->volume(volumeIndex);
    return volume != nullptr ? volume->desc.fallbackVolume : empty;
}

bool ApvCellStreamer::cellIndexForPosition(const std::uint32_t volumeIndex,
                                           const Vec3 position,
                                           std::uint32_t& cellIndex) const noexcept {
    const Impl::Volume* volume = m_impl->volume(volumeIndex);
    if (volume == nullptr || !finiteVec3(position)) {
        return false;
    }
    const ApvHeader& header = volume->info->header;
    const float size = Impl::cellSize(header);
    if (size <= 0.0f) {
        return false;
    }
    const Vec3 max(header.min.x + static_cast<float>(header.cellCounts[0]) * size,
                   header.min.y + static_cast<float>(header.cellCounts[1]) * size,
                   header.min.z + static_cast<float>(header.cellCounts[2]) * size);
    if (position.x < header.min.x || position.y < header.min.y ||
        position.z < header.min.z || position.x >= max.x || position.y >= max.y ||
        position.z >= max.z) {
        return false;
    }
    const std::int32_t coord[3] = {
        static_cast<std::int32_t>(std::floor((position.x - header.min.x) / size)),
        static_cast<std::int32_t>(std::floor((position.y - header.min.y) / size)),
        static_cast<std::int32_t>(std::floor((position.z - header.min.z) / size))};
    for (std::uint32_t index = 0; index < volume->info->cells.size(); ++index) {
        const ApvCellDesc& cell = volume->info->cells[index];
        if (cell.coord[0] == coord[0] && cell.coord[1] == coord[1] &&
            cell.coord[2] == coord[2]) {
            cellIndex = index;
            return true;
        }
    }
    return false;
}

ApvCellState ApvCellStreamer::cellState(const std::uint32_t volumeIndex,
                                        const std::uint32_t cellIndex) const noexcept {
    const Impl::Volume* volume = m_impl->volume(volumeIndex);
    return volume != nullptr && cellIndex < volume->cells.size()
               ? volume->cells[cellIndex].state
               : ApvCellState::NotLoaded;
}

std::uint32_t ApvCellStreamer::cellRefCount(
    const std::uint32_t volumeIndex, const std::uint32_t cellIndex) const noexcept {
    const Impl::Volume* volume = m_impl->volume(volumeIndex);
    return volume != nullptr && cellIndex < volume->cells.size()
               ? volume->cells[cellIndex].refCount
               : 0;
}

std::uint64_t ApvCellStreamer::cellRevision(
    const std::uint32_t volumeIndex, const std::uint32_t cellIndex) const noexcept {
    const Impl::Volume* volume = m_impl->volume(volumeIndex);
    return volume != nullptr && cellIndex < volume->cells.size()
               ? volume->cells[cellIndex].revision
               : 0;
}

bool ApvCellStreamer::sampleSH(const std::uint32_t volumeIndex,
                               const Vec3 position,
                               const ecs::SHCoefficients* skySH,
                               ecs::SHCoefficients& sh, ApvSampleInfo* info,
                               std::string* error) const {
    std::uint32_t cellIndex = 0;
    if (!cellIndexForPosition(volumeIndex, position, cellIndex)) {
        setSampleInfo(info, ApvSampleStatus::MissingCell, 0, false, false);
        return setError(error, "APV sample position has no loaded cell");
    }
    const Impl::Volume* volume = m_impl->volume(volumeIndex);
    const Impl::Cell& cell = volume->cells[cellIndex];
    if (cell.state != ApvCellState::Loaded || cell.payload == nullptr) {
        setSampleInfo(info, ApvSampleStatus::MissingCell, 0, false, false);
        return setError(error, "APV cell is not loaded");
    }
    if (skySH != nullptr) {
        return sampleApvVolumeSHWithSky(*cell.payload, position, *skySH, sh, info,
                                        error);
    }
    return sampleApvVolumeSH(*cell.payload, position, sh, info, error);
}

ApvCellStreamerStats ApvCellStreamer::stats() const {
    ApvCellStreamerStats result;
    result.queuedLoads = m_impl->pool.queued();
    result.activeLoads = m_impl->pool.active();
    result.cellLoads = m_impl->cellLoads;
    result.cellUnloads = m_impl->cellUnloads;
    for (const Impl::Volume& volume : m_impl->volumes) {
        if (!volume.open) {
            continue;
        }
        ++result.volumes;
        result.cells += volume.cells.size();
        for (const Impl::Cell& cell : volume.cells) {
            switch (cell.state) {
            case ApvCellState::Loaded:
                ++result.loadedCells;
                if (cell.payload != nullptr) {
                    result.loadedProbes +=
                        cell.payload->bricks.size() * kApvProbesPerBrick;
                }
                break;
            case ApvCellState::Loading:
                ++result.loadingCells;
                break;
            case ApvCellState::Failed:
                ++result.failedCells;
                break;
            case ApvCellState::NotLoaded:
                break;
            }
        }
    }
    return result;
}

std::size_t updateApvProbeEntities(entt::registry& registry,
                                   const ApvCellStreamer& streamer,
                                   const ApvRuntimeSettings& settings,
                                   ApvUpdateStats* stats, std::string* error) {
    if (stats != nullptr) {
        *stats = {};
    }
    const std::size_t volumeCount = streamer.volumeCount();
    if (volumeCount == 0) {
        return 0;
    }

    std::vector<std::int32_t> fallbackIndices(volumeCount, -1);
    const std::vector<LightProbeVolume>* fallbackVolumes = settings.fallbackVolumes;
    if (fallbackVolumes != nullptr) {
        for (std::size_t volumeIndex = 0; volumeIndex < volumeCount; ++volumeIndex) {
            const std::string& fallbackName =
                streamer.volumeFallbackVolume(static_cast<std::uint32_t>(volumeIndex));
            if (streamer.volumeFallback(static_cast<std::uint32_t>(volumeIndex)) !=
                    ApvFallbackMode::Volume ||
                fallbackName.empty()) {
                continue;
            }
            const auto it = std::find_if(
                fallbackVolumes->begin(), fallbackVolumes->end(),
                [&fallbackName](const LightProbeVolume& candidate) {
                    return candidate.name == fallbackName;
                });
            if (it != fallbackVolumes->end()) {
                fallbackIndices[volumeIndex] =
                    static_cast<std::int32_t>(std::distance(fallbackVolumes->begin(), it));
            }
        }
    }

    ApvUpdateStats localStats;
    ApvUpdateStats& out = stats != nullptr ? *stats : localStats;
    const ApvCellStreamerStats streamerStats = streamer.stats();
    out.cellsLoaded = streamerStats.loadedCells;
    const float moveEpsilon = std::max(settings.moveEpsilon, 0.0f);
    const float moveEpsilonSq = moveEpsilon * moveEpsilon;
    auto view = registry.view<ecs::ApvProbeTag, ecs::LocalToWorld,
                              ecs::BuiltinMaterialPropertyUnity_SHCoefficients>();
    for (const entt::entity entity : view) {
        ++out.entities;
        ecs::ApvProbeTag& tag = view.get<ecs::ApvProbeTag>(entity);
        if (tag.volumeIndex >= volumeCount || !streamer.volumeOpen(tag.volumeIndex)) {
            setError(error, "APV probe references an unknown streaming volume");
            return out.patched;
        }
        const ecs::LocalToWorld& transform = view.get<ecs::LocalToWorld>(entity);
        const Vec3 position(transform.value.values[12], transform.value.values[13],
                            transform.value.values[14]);
        const Vec3 delta = position - tag.lastPosition;
        const bool moved = !tag.hasLastPosition ||
                           delta.x * delta.x + delta.y * delta.y + delta.z * delta.z >
                               moveEpsilonSq;
        const bool hasSkyOcclusion = streamer.volumeHasSkyOcclusion(tag.volumeIndex);
        const bool skyDirty =
            settings.sky.enabled && hasSkyOcclusion &&
            (!tag.hasLastSkyRevision || tag.lastSkyRevision != settings.sky.revision);
        std::uint32_t cellIndex = 0;
        const bool hasCell =
            streamer.cellIndexForPosition(tag.volumeIndex, position, cellIndex);
        const std::uint64_t cellRevision =
            hasCell ? streamer.cellRevision(tag.volumeIndex, cellIndex) : 0;
        const bool cellDirty =
            hasCell && (!tag.hasLastCell || tag.lastCellIndex != cellIndex ||
                        tag.lastCellRevision != cellRevision);
        if (!moved && !skyDirty && !cellDirty) {
            ++out.skipped;
            continue;
        }
        if (moved) {
            ++out.moved;
        }
        if (skyDirty) {
            ++out.skyUpdates;
        }

        ecs::SHCoefficients sampled;
        ApvSampleInfo sampleInfo;
        std::string sampleError;
        const bool sampledOk = streamer.sampleSH(
            tag.volumeIndex, position, settings.sky.enabled ? &settings.sky.sh : nullptr,
            sampled, &sampleInfo, &sampleError);
        if (sampledOk) {
            ++out.sampled;
            out.invalidProbes += sampleInfo.invalidProbes;
        } else {
            ++out.fallbacks;
            out.invalidProbes += sampleInfo.invalidProbes;
            if (sampleInfo.status == ApvSampleStatus::MissingCell) {
                ++out.cellFallbacks;
            }
            bool usedVolume = false;
            if (sampleInfo.status != ApvSampleStatus::InvalidVolume &&
                streamer.volumeFallback(tag.volumeIndex) == ApvFallbackMode::Volume &&
                fallbackIndices[tag.volumeIndex] >= 0) {
                const LightProbeVolume& fallback =
                    (*fallbackVolumes)[static_cast<std::size_t>(
                        fallbackIndices[tag.volumeIndex])];
                std::string fallbackError;
                if (sampleLightProbeVolumeSH(fallback, position, sampled,
                                             &fallbackError)) {
                    usedVolume = true;
                    ++out.volumeFallbacks;
                }
            }
            if (!usedVolume) {
                sampled = settings.ambientSH;
                ++out.ambientFallbacks;
            }
        }

        ecs::BuiltinMaterialPropertyUnity_SHCoefficients& component =
            view.get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity);
        if (component.value != sampled) {
            registry.patch<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
                entity, [&sampled](ecs::BuiltinMaterialPropertyUnity_SHCoefficients& value) {
                    value.value = sampled;
                });
            ++out.patched;
        }

        tag.lastPosition = position;
        tag.hasLastPosition = true;
        if (hasCell) {
            tag.lastCellIndex = cellIndex;
            tag.lastCellRevision = cellRevision;
            tag.hasLastCell = true;
        } else {
            tag.hasLastCell = false;
        }
        if (settings.sky.enabled && hasSkyOcclusion) {
            tag.lastSkyRevision = settings.sky.revision;
            tag.hasLastSkyRevision = true;
        }
    }
    return out.patched;
}

} // namespace hbg::ecs_lighting
