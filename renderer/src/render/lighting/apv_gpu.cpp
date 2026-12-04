#include "render/lighting/apv_gpu.h"

#include "core/log.h"
#include "gfx/encoder.h"
#include "gfx/resource_manager.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

namespace hbg::render {
namespace {

constexpr std::uint32_t kApvProbesPerBrick = 64;
constexpr std::uint32_t kApvProbesPerBrickAxis = 4;
constexpr std::uint32_t kApvMaxPoolTexels = 4u * 1024u * 1024u;
constexpr std::uint32_t kApvPoolStage = 5;
constexpr std::uint32_t kApvPoolL2Stage = 7;
constexpr std::uint32_t kApvIndexStage = 15;
constexpr std::uint32_t kApvForwardIndexStage = 13;
constexpr std::uint32_t kApvForwardWordsPerProbe = 10;
constexpr std::uint32_t kApvInvalidSlot = std::numeric_limits<std::uint32_t>::max();

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

std::uint64_t powerOfThree(std::uint32_t level) {
    std::uint64_t result = 1;
    for (std::uint32_t index = 0; index < level; ++index) {
        result *= 3;
    }
    return result;
}

std::uint32_t ceilCubeRoot(std::uint32_t value) {
    std::uint32_t result = 1;
    while (static_cast<std::uint64_t>(result) * result * result < value) {
        ++result;
    }
    return result;
}

bool writePoolProbe(std::vector<float>& pool, std::uint32_t poolWidth, std::uint32_t poolHeight,
                    std::uint32_t x, std::uint32_t y, std::uint32_t z, const Vec4& value) {
    const std::uint64_t index =
        ((static_cast<std::uint64_t>(z) * poolHeight + y) * poolWidth + x) * 4ull;
    if (index + 3 >= pool.size()) {
        return false;
    }
    pool[static_cast<std::size_t>(index) + 0] = value.x;
    pool[static_cast<std::size_t>(index) + 1] = value.y;
    pool[static_cast<std::size_t>(index) + 2] = value.z;
    pool[static_cast<std::size_t>(index) + 3] = value.w;
    return true;
}


std::uint32_t packedIndex(std::uint32_t slot, std::uint32_t level) {
    return ((level + 1u) << 16u) | (slot + 1u);
}

bool validVolume(const ApvGpuVolume& volume, std::string* error) {
    if (volume.cells.empty() || volume.bricks.empty() || volume.probes.empty()) {
        return setError(error, "APV GPU volume is empty");
    }
    if (volume.simplificationLevels < 1 || volume.simplificationLevels > 5) {
        return setError(error, "APV GPU simplification levels are invalid");
    }
    if (volume.shBands != 1 && volume.shBands != 2) {
        return setError(error, "APV GPU SH bands are invalid");
    }
    if (volume.cellCounts[0] == 0 || volume.cellCounts[1] == 0 || volume.cellCounts[2] == 0) {
        return setError(error, "APV GPU cell counts are invalid");
    }
    if (volume.probes.size() != static_cast<std::size_t>(volume.bricks.size()) * kApvProbesPerBrick) {
        return setError(error, "APV GPU probe count does not match bricks");
    }
    if (volume.validity.size() != volume.probes.size()) {
        return setError(error, "APV GPU validity count does not match probes");
    }
    if (volume.skyOcclusion &&
        volume.skyOcclusionValues.size() != volume.probes.size()) {
        return setError(error, "APV GPU sky occlusion count does not match probes");
    }
    if (volume.probeOcclusion &&
        volume.probeOcclusionValues.size() != volume.probes.size()) {
        return setError(error, "APV GPU probe occlusion count does not match probes");
    }
    if (!volume.cellResident.empty() && volume.cellResident.size() != volume.cells.size()) {
        return setError(error, "APV GPU resident cell count does not match cells");
    }
    return true;
}

} // namespace

bool ApvGpu::init(gfx::ResourceManager& resources, std::string* error) {
    if (m_initialized) {
        return setError(error, "APV GPU is already initialized");
    }
    m_resources = &resources;
    m_slotReuses = 0;
    m_slotDefrags = 0;
    if (!createFallbacks(error)) {
        destroyFallbacks(resources);
        m_resources = nullptr;
        return false;
    }
    m_poolSHSampler = resources.createUniform({"s_apvPoolSH", gfx::UniformType::Sampler, 1});
    m_poolAuxSampler = resources.createUniform({"s_apvPoolAux", gfx::UniformType::Sampler, 1});
    m_poolL2Sampler = resources.createUniform({"s_apvPoolL2", gfx::UniformType::Sampler, 1});
    if (!m_poolSHSampler.valid() || !m_poolAuxSampler.valid() ||
        !m_poolL2Sampler.valid()) {
        shutdown(resources);
        return setError(error, "failed to create APV GPU sampler uniforms");
    }
    m_initialized = true;
    return true;
}

bool ApvGpu::setBudget(const ApvGpuBudget& budget, std::string* error) {
    if (budget.maxVolumes == 0 || budget.maxBricks == 0 ||
        budget.maxRootEntries == 0 || budget.maxPoolBytes == 0) {
        return setError(error, "APV GPU budget limits must be greater than zero");
    }
    if (budget.maxVolumes == m_budget.maxVolumes &&
        budget.maxBricks == m_budget.maxBricks &&
        budget.maxRootEntries == m_budget.maxRootEntries &&
        budget.maxPoolBytes == m_budget.maxPoolBytes) {
        return true;
    }
    m_budget = budget;
    m_budgetDirty = true;
    return true;
}

bool ApvGpu::createFallbacks(std::string* error) {
    if (m_resources == nullptr) {
        return setError(error, "APV GPU has no resource manager");
    }

    const std::array<float, 4> zero{0.0f, 0.0f, 0.0f, 0.0f};
    gfx::TextureDesc desc;
    desc.width = 1;
    desc.height = 1;
    desc.depth = 1;
    desc.is3D = true;
    desc.format = gfx::TextureFormat::RGBA32F;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP;
    desc.data = zero.data();
    desc.dataSize = static_cast<std::uint32_t>(zero.size() * sizeof(float));
    desc.name = "apv.fallbackPoolSH";
    m_fallbackPoolSH = m_resources->createTexture(desc);
    desc.name = "apv.fallbackPoolAux";
    m_fallbackPoolAux = m_resources->createTexture(desc);
    desc.name = "apv.fallbackPoolL2";
    m_fallbackPoolL2 = m_resources->createTexture(desc);

    const std::uint32_t zeroIndex = 0;
    gfx::BufferDesc indexDesc;
    indexDesc.type = gfx::BufferType::Storage;
    indexDesc.data = &zeroIndex;
    indexDesc.size = static_cast<std::uint32_t>(sizeof(zeroIndex));
    indexDesc.count = 1;
    indexDesc.name = "apv.fallbackIndices";
    m_fallbackIndexBuffer = m_resources->createBuffer(indexDesc);

    gfx::BufferDesc forwardDesc;
    forwardDesc.type = gfx::BufferType::Storage;
    forwardDesc.data = zero.data();
    forwardDesc.size = static_cast<std::uint32_t>(zero.size() * sizeof(float));
    forwardDesc.count = static_cast<std::uint32_t>(zero.size());
    forwardDesc.name = "apv.fallbackForward";
    m_fallbackForwardBuffer = m_resources->createBuffer(forwardDesc);

    if (!m_fallbackPoolSH.valid() || !m_fallbackPoolAux.valid() ||
        !m_fallbackPoolL2.valid() || !m_fallbackIndexBuffer.valid() ||
        !m_fallbackForwardBuffer.valid()) {
        return setError(error, "failed to create APV GPU fallback resources");
    }
    return true;
}

void ApvGpu::destroyFallbacks(gfx::ResourceManager& resources) {
    for (gfx::TextureHandle* texture :
         {&m_fallbackPoolSH, &m_fallbackPoolAux, &m_fallbackPoolL2}) {
        if (texture->valid()) {
            resources.destroyTexture(*texture);
            *texture = {};
        }
    }
    if (m_fallbackIndexBuffer.valid()) {
        resources.destroyBuffer(m_fallbackIndexBuffer);
        m_fallbackIndexBuffer = {};
    }
    if (m_fallbackForwardBuffer.valid()) {
        resources.destroyBuffer(m_fallbackForwardBuffer);
        m_fallbackForwardBuffer = {};
    }
}

void ApvGpu::destroyPool(gfx::ResourceManager& resources) {
    for (gfx::TextureHandle* texture : {&m_poolSH, &m_poolAux, &m_poolL2}) {
        if (texture->valid()) {
            resources.destroyTexture(*texture);
            *texture = {};
        }
    }
    if (m_indexBuffer.valid()) {
        resources.destroyBuffer(m_indexBuffer);
        m_indexBuffer = {};
    }
    if (m_forwardBuffer.valid()) {
        resources.destroyBuffer(m_forwardBuffer);
        m_forwardBuffer = {};
    }
}

void ApvGpu::setInactive() {
    m_active = false;
    m_stats = {};
    m_uniforms = {};
    m_layout.clear();
    m_rootEntries.clear();
    m_slotCapacity = 0;
    m_slotUsed.clear();
    m_slotEverUsed.clear();
    m_freeSlots.clear();
}

bool ApvGpu::allocateSlot(std::uint32_t& slot) {
    if (m_freeSlots.empty()) {
        return false;
    }
    slot = m_freeSlots.back();
    m_freeSlots.pop_back();
    if (slot >= m_slotCapacity || slot >= m_slotUsed.size()) {
        return false;
    }
    if (m_slotUsed[slot] != 0) {
        return false;
    }
    if (m_slotEverUsed[slot] != 0) {
        ++m_slotReuses;
    }
    m_slotUsed[slot] = 1;
    m_slotEverUsed[slot] = 1;
    return true;
}

void ApvGpu::freeSlot(const std::uint32_t slot) {
    if (slot >= m_slotCapacity || slot >= m_slotUsed.size() ||
        m_slotUsed[slot] == 0) {
        return;
    }
    m_slotUsed[slot] = 0;
    m_freeSlots.push_back(slot);
}

std::uint32_t ApvGpu::residentBrickCount(
    const std::vector<ApvGpuVolume>& volumes) const {
    std::uint64_t count = 0;
    for (const ApvGpuVolume& volume : volumes) {
        for (std::size_t cellIndex = 0; cellIndex < volume.cells.size(); ++cellIndex) {
            const bool resident = volume.cellResident.empty() ||
                                  volume.cellResident[cellIndex] != 0;
            if (resident) {
                count += volume.cells[cellIndex].brickCount;
            }
        }
    }
    return static_cast<std::uint32_t>(
        std::min<std::uint64_t>(count, std::numeric_limits<std::uint32_t>::max()));
}

void ApvGpu::release() {
    if (m_resources != nullptr) {
        destroyPool(*m_resources);
    }
    setInactive();
}

void ApvGpu::shutdown(gfx::ResourceManager& resources) {
    release();
    destroyFallbacks(resources);
    for (gfx::UniformHandle* sampler :
         {&m_poolSHSampler, &m_poolAuxSampler, &m_poolL2Sampler}) {
        if (sampler->valid()) {
            resources.destroyUniform(*sampler);
            *sampler = {};
        }
    }
    m_resources = nullptr;
    m_initialized = false;
    m_slotReuses = 0;
    m_slotDefrags = 0;
}

bool ApvGpu::sameLayout(const std::vector<ApvGpuVolume>& volumes) const {
    if (!m_active || m_layout.size() != volumes.size()) {
        return false;
    }
    for (std::size_t volumeIndex = 0; volumeIndex < volumes.size(); ++volumeIndex) {
        const ApvGpuVolume& volume = volumes[volumeIndex];
        const LayoutVolume& layout = m_layout[volumeIndex];
        if (volume.min.x != layout.min.x || volume.min.y != layout.min.y ||
            volume.min.z != layout.min.z ||
            volume.cellCounts[0] != layout.cellCounts[0] ||
            volume.cellCounts[1] != layout.cellCounts[1] ||
            volume.cellCounts[2] != layout.cellCounts[2] ||
            volume.simplificationLevels != layout.simplificationLevels ||
            volume.shBands != layout.shBands ||
            volume.minDistanceBetweenProbes != layout.minDistanceBetweenProbes ||
            volume.skyOcclusion != layout.skyOcclusion ||
            volume.probeOcclusion != layout.probeOcclusion ||
            volume.cells.size() != layout.cells.size() ||
            volume.bricks.size() != layout.bricks.size()) {
            return false;
        }
        for (std::size_t cellIndex = 0; cellIndex < volume.cells.size(); ++cellIndex) {
            const ApvGpuCell& cell = volume.cells[cellIndex];
            const ApvGpuCell& cached = layout.cells[cellIndex];
            if (cell.coord[0] != cached.coord[0] || cell.coord[1] != cached.coord[1] ||
                cell.coord[2] != cached.coord[2] ||
                cell.brickStart != cached.brickStart ||
                cell.brickCount != cached.brickCount) {
                return false;
            }
        }
        for (std::size_t brickIndex = 0; brickIndex < volume.bricks.size(); ++brickIndex) {
            const ApvGpuBrick& brick = volume.bricks[brickIndex];
            const ApvGpuBrick& cached = layout.bricks[brickIndex];
            if (brick.position[0] != cached.position[0] ||
                brick.position[1] != cached.position[1] ||
                brick.position[2] != cached.position[2] ||
                brick.subdivisionLevel != cached.subdivisionLevel) {
                return false;
            }
        }
    }
    return true;
}

bool ApvGpu::syncResidentSlots(const std::vector<ApvGpuVolume>& volumes,
                               std::string* error) {
    if (!m_active || m_layout.size() != volumes.size() || m_slotCapacity == 0) {
        return setError(error, "APV GPU pool is not active");
    }
    for (std::size_t volumeIndex = 0; volumeIndex < volumes.size(); ++volumeIndex) {
        const ApvGpuVolume& volume = volumes[volumeIndex];
        LayoutVolume& layout = m_layout[volumeIndex];
        if (layout.brickSlots.size() != volume.bricks.size()) {
            return setError(error, "APV GPU layout is inconsistent");
        }
        for (std::size_t cellIndex = 0; cellIndex < volume.cells.size(); ++cellIndex) {
            const ApvGpuCell& cell = volume.cells[cellIndex];
            const bool resident = volume.cellResident.empty() ||
                                  volume.cellResident[cellIndex] != 0;
            for (std::uint32_t local = 0; local < cell.brickCount; ++local) {
                const std::uint32_t brickIndex = cell.brickStart + local;
                if (brickIndex >= layout.brickSlots.size()) {
                    return setError(error, "APV GPU resident brick is out of range");
                }
                if (!resident && layout.brickSlots[brickIndex] != kApvInvalidSlot) {
                    freeSlot(layout.brickSlots[brickIndex]);
                    layout.brickSlots[brickIndex] = kApvInvalidSlot;
                }
            }
        }
    }
    for (std::size_t volumeIndex = 0; volumeIndex < volumes.size(); ++volumeIndex) {
        const ApvGpuVolume& volume = volumes[volumeIndex];
        LayoutVolume& layout = m_layout[volumeIndex];
        for (std::size_t cellIndex = 0; cellIndex < volume.cells.size(); ++cellIndex) {
            const ApvGpuCell& cell = volume.cells[cellIndex];
            const bool resident = volume.cellResident.empty() ||
                                  volume.cellResident[cellIndex] != 0;
            if (!resident) {
                continue;
            }
            for (std::uint32_t local = 0; local < cell.brickCount; ++local) {
                const std::uint32_t brickIndex = cell.brickStart + local;
                if (layout.brickSlots[brickIndex] != kApvInvalidSlot) {
                    continue;
                }
                std::uint32_t slot = 0;
                if (!allocateSlot(slot)) {
                    return setError(error, "APV GPU has no free brick slot");
                }
                layout.brickSlots[brickIndex] = slot;
            }
        }
    }
    if (!uploadResidentCells(volumes, error)) {
        return false;
    }
    return updateForwardBuffer(volumes, error);
}

bool ApvGpu::uploadResidentCells(const std::vector<ApvGpuVolume>& volumes,
                                  std::string* error) {
    if (!m_active || !m_indexBuffer.valid() || !m_poolSH.valid() ||
        !m_poolAux.valid() || m_rootEntries.empty()) {
        return setError(error, "APV GPU pool is not active");
    }
    if (m_layout.size() != volumes.size()) {
        return setError(error, "APV GPU layout is inconsistent");
    }
    const std::uint32_t slotsX = m_stats.poolSlotsX;
    const std::uint32_t slotsY = m_stats.poolSlotsY;
    const std::uint32_t slotsZ = m_stats.poolSlotsZ;
    const std::uint32_t poolDepth = m_stats.poolDepth;
    if (slotsX == 0 || slotsY == 0 || slotsZ == 0 || poolDepth == 0) {
        return setError(error, "APV GPU pool slot dimensions are invalid");
    }

    std::fill(m_rootEntries.begin(), m_rootEntries.end(), 0u);
    std::vector<float> shR(kApvProbesPerBrick * 4u, 0.0f);
    std::vector<float> shG(shR.size(), 0.0f);
    std::vector<float> shB(shR.size(), 0.0f);
    std::vector<float> l2R(shR.size(), 0.0f);
    std::vector<float> l2G(shR.size(), 0.0f);
    std::vector<float> l2B(shR.size(), 0.0f);
    std::vector<float> l2C(shR.size(), 0.0f);
    std::vector<float> sky(shR.size(), 0.0f);
    std::vector<float> weight(shR.size(), 0.0f);
    std::uint32_t residentCells = 0;
    std::uint32_t residentBricks = 0;
    for (std::size_t volumeIndex = 0; volumeIndex < volumes.size(); ++volumeIndex) {
        const ApvGpuVolume& volume = volumes[volumeIndex];
        const LayoutVolume& layout = m_layout[volumeIndex];
        const std::uint64_t rootAxis = powerOfThree(volume.simplificationLevels);
        for (std::size_t cellIndex = 0; cellIndex < volume.cells.size(); ++cellIndex) {
            const ApvGpuCell& cell = volume.cells[cellIndex];
            const bool resident = volume.cellResident.empty() ||
                                  volume.cellResident[cellIndex] != 0;
            if (resident) {
                ++residentCells;
                residentBricks += cell.brickCount;
            }
            for (std::uint32_t local = 0; local < cell.brickCount; ++local) {
                const std::uint32_t brickIndex = cell.brickStart + local;
                if (brickIndex >= volume.bricks.size() ||
                    brickIndex >= layout.brickSlots.size() ||
                    brickIndex >= volume.probes.size() / kApvProbesPerBrick) {
                    return setError(error, "APV GPU resident brick is out of range");
                }
                const ApvGpuBrick& brick = volume.bricks[brickIndex];
                const std::uint32_t level =
                    std::min(brick.subdivisionLevel, volume.simplificationLevels);
                const std::uint64_t span = powerOfThree(level);
                if (brick.position[0] < 0 || brick.position[1] < 0 ||
                    brick.position[2] < 0 ||
                    static_cast<std::uint64_t>(brick.position[0]) + span > rootAxis ||
                    static_cast<std::uint64_t>(brick.position[1]) + span > rootAxis ||
                    static_cast<std::uint64_t>(brick.position[2]) + span > rootAxis) {
                    return setError(error, "APV GPU resident brick is outside its cell");
                }
                if (!resident) {
                    continue;
                }

                const std::uint32_t slot = layout.brickSlots[brickIndex];
                if (slot == kApvInvalidSlot || slot >= slotsX * slotsY * slotsZ) {
                    return setError(error, "APV GPU resident slot is out of range");
                }
                const std::uint32_t slotX = slot % slotsX;
                const std::uint32_t slotY = (slot / slotsX) % slotsY;
                const std::uint32_t slotZ = slot / (slotsX * slotsY);
                const std::uint32_t entry = packedIndex(slot, level);

                std::fill(shR.begin(), shR.end(), 0.0f);
                std::fill(shG.begin(), shG.end(), 0.0f);
                std::fill(shB.begin(), shB.end(), 0.0f);
                std::fill(l2R.begin(), l2R.end(), 0.0f);
                std::fill(l2G.begin(), l2G.end(), 0.0f);
                std::fill(l2B.begin(), l2B.end(), 0.0f);
                std::fill(l2C.begin(), l2C.end(), 0.0f);
                std::fill(sky.begin(), sky.end(), 0.0f);
                std::fill(weight.begin(), weight.end(), 0.0f);
                for (std::uint32_t localZ = 0; localZ < kApvProbesPerBrickAxis; ++localZ) {
                    for (std::uint32_t localY = 0; localY < kApvProbesPerBrickAxis; ++localY) {
                        for (std::uint32_t localX = 0; localX < kApvProbesPerBrickAxis;
                             ++localX) {
                            const std::uint32_t localIndex =
                                localX + kApvProbesPerBrickAxis *
                                             (localY + kApvProbesPerBrickAxis * localZ);
                            const std::size_t probeIndex =
                                static_cast<std::size_t>(brickIndex) * kApvProbesPerBrick +
                                localIndex;
                            const float probeWeight =
                                static_cast<float>(volume.validity[probeIndex]) / 255.0f;
                            const std::array<Vec4, 7>& source = volume.probes[probeIndex];
                            const std::size_t offset = static_cast<std::size_t>(localIndex) * 4u;
                            shR[offset + 0] = source[0].x * probeWeight;
                            shR[offset + 1] = source[0].y * probeWeight;
                            shR[offset + 2] = source[0].z * probeWeight;
                            shR[offset + 3] = source[0].w * probeWeight;
                            shG[offset + 0] = source[1].x * probeWeight;
                            shG[offset + 1] = source[1].y * probeWeight;
                            shG[offset + 2] = source[1].z * probeWeight;
                            shG[offset + 3] = source[1].w * probeWeight;
                            shB[offset + 0] = source[2].x * probeWeight;
                            shB[offset + 1] = source[2].y * probeWeight;
                            shB[offset + 2] = source[2].z * probeWeight;
                            shB[offset + 3] = source[2].w * probeWeight;
                            if (volume.shBands > 1) {
                                l2R[offset + 0] = source[3].x * probeWeight;
                                l2R[offset + 1] = source[3].y * probeWeight;
                                l2R[offset + 2] = source[3].z * probeWeight;
                                l2R[offset + 3] = source[3].w * probeWeight;
                                l2G[offset + 0] = source[4].x * probeWeight;
                                l2G[offset + 1] = source[4].y * probeWeight;
                                l2G[offset + 2] = source[4].z * probeWeight;
                                l2G[offset + 3] = source[4].w * probeWeight;
                                l2B[offset + 0] = source[5].x * probeWeight;
                                l2B[offset + 1] = source[5].y * probeWeight;
                                l2B[offset + 2] = source[5].z * probeWeight;
                                l2B[offset + 3] = source[5].w * probeWeight;
                                l2C[offset + 0] = source[6].x * probeWeight;
                                l2C[offset + 1] = source[6].y * probeWeight;
                                l2C[offset + 2] = source[6].z * probeWeight;
                            }
                            if (volume.skyOcclusion) {
                                const Vec4& value = volume.skyOcclusionValues[probeIndex];
                                sky[offset + 0] = value.x * probeWeight;
                                sky[offset + 1] = value.y * probeWeight;
                                sky[offset + 2] = value.z * probeWeight;
                                sky[offset + 3] = value.w * probeWeight;
                            }
                            weight[offset] = probeWeight;
                        }
                    }
                }

                const std::uint16_t x = static_cast<std::uint16_t>(slotX * 4u);
                const std::uint16_t y = static_cast<std::uint16_t>(slotY * 4u);
                const std::uint16_t z = static_cast<std::uint16_t>(slotZ * 4u);
                const std::uint32_t channelBytes =
                    static_cast<std::uint32_t>(shR.size() * sizeof(float));
                if (!m_resources->updateTexture3D(m_poolSH, shR.data(), channelBytes, 4, 4, 4,
                                                  0, x, y, z) ||
                    !m_resources->updateTexture3D(m_poolSH, shG.data(), channelBytes, 4, 4, 4,
                                                  0, x, y,
                                                  static_cast<std::uint16_t>(z + poolDepth)) ||
                    !m_resources->updateTexture3D(m_poolSH, shB.data(), channelBytes, 4, 4, 4,
                                                  0, x, y,
                                                  static_cast<std::uint16_t>(z + poolDepth * 2u)) ||
                    !m_resources->updateTexture3D(m_poolAux, sky.data(), channelBytes, 4, 4,
                                                  4, 0, x, y, z) ||
                    !m_resources->updateTexture3D(
                        m_poolAux, weight.data(),
                        static_cast<std::uint32_t>(weight.size() * sizeof(float)), 4, 4, 4, 0,
                        x, y, static_cast<std::uint16_t>(z + poolDepth))) {
                    return setError(error, "failed to update APV GPU cell textures");
                }
                if (m_poolL2.valid() && volume.shBands > 1) {
                    if (!m_resources->updateTexture3D(
                            m_poolL2, l2R.data(), channelBytes, 4, 4, 4, 0, x, y, z) ||
                        !m_resources->updateTexture3D(
                            m_poolL2, l2G.data(), channelBytes, 4, 4, 4, 0, x, y,
                            static_cast<std::uint16_t>(z + poolDepth)) ||
                        !m_resources->updateTexture3D(
                            m_poolL2, l2B.data(), channelBytes, 4, 4, 4, 0, x, y,
                            static_cast<std::uint16_t>(z + poolDepth * 2u)) ||
                        !m_resources->updateTexture3D(
                            m_poolL2, l2C.data(), channelBytes, 4, 4, 4, 0, x, y,
                            static_cast<std::uint16_t>(z + poolDepth * 3u))) {
                        return setError(error, "failed to update APV GPU L2 textures");
                    }
                }

                for (std::uint64_t zIndex = 0; zIndex < span; ++zIndex) {
                    for (std::uint64_t yIndex = 0; yIndex < span; ++yIndex) {
                        for (std::uint64_t xIndex = 0; xIndex < span; ++xIndex) {
                            const std::uint32_t rootX =
                                static_cast<std::uint32_t>(
                                    static_cast<std::uint64_t>(cell.coord[0]) * rootAxis +
                                    static_cast<std::uint64_t>(brick.position[0]) + xIndex);
                            const std::uint32_t rootY =
                                static_cast<std::uint32_t>(
                                    static_cast<std::uint64_t>(cell.coord[1]) * rootAxis +
                                    static_cast<std::uint64_t>(brick.position[1]) + yIndex);
                            const std::uint32_t rootZ =
                                static_cast<std::uint32_t>(
                                    static_cast<std::uint64_t>(cell.coord[2]) * rootAxis +
                                    static_cast<std::uint64_t>(brick.position[2]) + zIndex);
                            if (rootX >= layout.rootDims[0] ||
                                rootY >= layout.rootDims[1] ||
                                rootZ >= layout.rootDims[2]) {
                                return setError(error, "APV GPU resident root is out of range");
                            }
                            const std::size_t rootIndex =
                                static_cast<std::size_t>(layout.rootOffset) +
                                (static_cast<std::size_t>(rootZ) * layout.rootDims[1] + rootY) *
                                    layout.rootDims[0] +
                                rootX;
                            if (rootIndex >= m_rootEntries.size()) {
                                return setError(error, "APV GPU resident root is out of bounds");
                            }
                            m_rootEntries[rootIndex] = entry;
                        }
                    }
                }
            }
        }
    }

    if (!m_resources->updateBuffer(m_indexBuffer, m_rootEntries.data(),
                                   static_cast<std::uint32_t>(m_rootEntries.size() *
                                                              sizeof(std::uint32_t)))) {
        return setError(error, "failed to update APV GPU root indirection");
    }
    m_stats.residentCells = residentCells;
    m_stats.residentBricks = residentBricks;
    m_stats.slotCapacity = m_slotCapacity;
    m_stats.slotReuses = m_slotReuses;
    m_stats.slotDefrags = m_slotDefrags;
    return true;
}
bool ApvGpu::updateForwardBuffer(const std::vector<ApvGpuVolume>& volumes,
                                 std::string* error) {
    if (!m_active || m_resources == nullptr || m_layout.size() != volumes.size() ||
        m_slotCapacity == 0) {
        return setError(error, "APV GPU pool is not active");
    }
    const std::uint64_t rootWords =
        (static_cast<std::uint64_t>(m_rootEntries.size()) + 3u) / 4u;
    const std::uint64_t dataWords =
        rootWords + static_cast<std::uint64_t>(m_slotCapacity) *
                        kApvProbesPerBrick * kApvForwardWordsPerProbe;
    if (dataWords > std::numeric_limits<std::uint32_t>::max() / 4u) {
        return setError(error, "APV GPU forward buffer exceeds the limit");
    }
    std::vector<float> data(static_cast<std::size_t>(dataWords) * 4u, 0.0f);
    const bool hasProbeOcclusion =
        std::any_of(volumes.begin(), volumes.end(),
                    [](const ApvGpuVolume& volume) { return volume.probeOcclusion; });
    for (std::size_t index = 0; index < m_rootEntries.size(); ++index) {
        const std::size_t word = index / 4u;
        const std::size_t lane = index % 4u;
        data[word * 4u + lane] = static_cast<float>(m_rootEntries[index]);
    }

    for (std::size_t volumeIndex = 0; volumeIndex < volumes.size(); ++volumeIndex) {
        const ApvGpuVolume& volume = volumes[volumeIndex];
        const LayoutVolume& layout = m_layout[volumeIndex];
        for (std::size_t cellIndex = 0; cellIndex < volume.cells.size(); ++cellIndex) {
            const ApvGpuCell& cell = volume.cells[cellIndex];
            const bool resident = volume.cellResident.empty() ||
                                  volume.cellResident[cellIndex] != 0;
            if (!resident) {
                continue;
            }
            for (std::uint32_t local = 0; local < cell.brickCount; ++local) {
                const std::uint32_t brickIndex = cell.brickStart + local;
                if (brickIndex >= volume.bricks.size() ||
                    brickIndex >= layout.brickSlots.size()) {
                    return setError(error, "APV GPU forward brick is out of range");
                }
                const std::uint32_t slot = layout.brickSlots[brickIndex];
                if (slot == kApvInvalidSlot || slot >= m_slotCapacity) {
                    return setError(error, "APV GPU forward slot is out of range");
                }
                for (std::uint32_t localProbe = 0; localProbe < kApvProbesPerBrick;
                     ++localProbe) {
                    const std::size_t probeIndex =
                        static_cast<std::size_t>(brickIndex) * kApvProbesPerBrick +
                        localProbe;
                    const float probeWeight =
                        static_cast<float>(volume.validity[probeIndex]) / 255.0f;
                    const std::array<Vec4, 7>& source = volume.probes[probeIndex];
                    const std::uint64_t baseWord =
                        rootWords +
                        static_cast<std::uint64_t>(slot) * kApvProbesPerBrick *
                            kApvForwardWordsPerProbe +
                        static_cast<std::uint64_t>(localProbe) *
                            kApvForwardWordsPerProbe;
                    const std::size_t base = static_cast<std::size_t>(baseWord) * 4u;
                    data[base + 0] = source[0].x * probeWeight;
                    data[base + 1] = source[0].y * probeWeight;
                    data[base + 2] = source[0].z * probeWeight;
                    data[base + 3] = source[0].w * probeWeight;
                    data[base + 4] = source[1].x * probeWeight;
                    data[base + 5] = source[1].y * probeWeight;
                    data[base + 6] = source[1].z * probeWeight;
                    data[base + 7] = source[1].w * probeWeight;
                    data[base + 8] = source[2].x * probeWeight;
                    data[base + 9] = source[2].y * probeWeight;
                    data[base + 10] = source[2].z * probeWeight;
                    data[base + 11] = source[2].w * probeWeight;
                    if (volume.shBands > 1) {
                        data[base + 12] = source[3].x * probeWeight;
                        data[base + 13] = source[3].y * probeWeight;
                        data[base + 14] = source[3].z * probeWeight;
                        data[base + 15] = source[3].w * probeWeight;
                        data[base + 16] = source[4].x * probeWeight;
                        data[base + 17] = source[4].y * probeWeight;
                        data[base + 18] = source[4].z * probeWeight;
                        data[base + 19] = source[4].w * probeWeight;
                        data[base + 20] = source[5].x * probeWeight;
                        data[base + 21] = source[5].y * probeWeight;
                        data[base + 22] = source[5].z * probeWeight;
                        data[base + 23] = source[5].w * probeWeight;
                        data[base + 24] = source[6].x * probeWeight;
                        data[base + 25] = source[6].y * probeWeight;
                        data[base + 26] = source[6].z * probeWeight;
                    }
                    if (volume.skyOcclusion) {
                        const Vec4& sky = volume.skyOcclusionValues[probeIndex];
                        data[base + 28] = sky.x * probeWeight;
                        data[base + 29] = sky.y * probeWeight;
                        data[base + 30] = sky.z * probeWeight;
                        data[base + 31] = sky.w * probeWeight;
                    }
                    if (hasProbeOcclusion) {
                        const Vec4& occlusion =
                            volume.probeOcclusion
                                ? volume.probeOcclusionValues[probeIndex]
                                : Vec4(1.0f, 1.0f, 1.0f, 1.0f);
                        data[base + 33] = occlusion.x * probeWeight;
                        data[base + 34] = occlusion.y * probeWeight;
                        data[base + 35] = occlusion.z * probeWeight;
                        data[base + 36] = occlusion.w * probeWeight;
                    }
                    data[base + 32] = probeWeight;
                }
            }
        }
    }

    const std::uint32_t bytes =
        static_cast<std::uint32_t>(data.size() * sizeof(float));
    const gfx::Buffer* existing = m_resources->buffer(m_forwardBuffer);
    if (!m_forwardBuffer.valid() || existing == nullptr || existing->size() != bytes) {
        if (m_forwardBuffer.valid()) {
            m_resources->destroyBuffer(m_forwardBuffer);
            m_forwardBuffer = {};
        }
        gfx::BufferDesc desc;
        desc.type = gfx::BufferType::Storage;
        desc.data = data.data();
        desc.size = bytes;
        desc.count = static_cast<std::uint32_t>(data.size());
        desc.name = "apv.forward";
        m_forwardBuffer = m_resources->createBuffer(desc);
        if (!m_forwardBuffer.valid()) {
            return setError(error, "failed to create APV GPU forward buffer");
        }
        return true;
    }
    if (!m_resources->updateBuffer(m_forwardBuffer, data.data(), bytes)) {
        return setError(error, "failed to update APV GPU forward buffer");
    }
    return true;
}

bool ApvGpu::update(const std::vector<ApvGpuVolume>& volumes, std::string* error) {
    if (!m_initialized || m_resources == nullptr) {
        return setError(error, "APV GPU is not initialized");
    }
    if (m_budgetDirty) {
        release();
        m_budgetDirty = false;
    }
    if (sameLayout(volumes)) {
        for (const ApvGpuVolume& volume : volumes) {
            if (!validVolume(volume, error)) {
                return false;
            }
        }
        const std::uint32_t desiredBricks = residentBrickCount(volumes);
        if (desiredBricks == 0) {
            ++m_slotDefrags;
            release();
            return true;
        }
        if (desiredBricks > m_slotCapacity ||
            (m_slotCapacity > 1 &&
             static_cast<std::uint64_t>(desiredBricks) * 4u <= m_slotCapacity)) {
            ++m_slotDefrags;
        } else {
            return syncResidentSlots(volumes, error);
        }
    }
    release();
    if (volumes.empty()) {
        return true;
    }
    if (volumes.size() > m_budget.maxVolumes) {
        return setError(error, "APV GPU volume count exceeds the budget");
    }

    std::uint32_t totalBricks = 0;
    std::uint64_t totalRootEntries = 0;
    bool hasL2 = false;
    bool hasProbeOcclusion = false;
    for (const ApvGpuVolume& volume : volumes) {
        if (!validVolume(volume, error)) {
            return false;
        }
        hasL2 = hasL2 || volume.shBands > 1;
        hasProbeOcclusion = hasProbeOcclusion || volume.probeOcclusion;
        const std::uint64_t rootAxis = powerOfThree(volume.simplificationLevels);
        const std::uint64_t rootX = static_cast<std::uint64_t>(volume.cellCounts[0]) * rootAxis;
        const std::uint64_t rootY = static_cast<std::uint64_t>(volume.cellCounts[1]) * rootAxis;
        const std::uint64_t rootZ = static_cast<std::uint64_t>(volume.cellCounts[2]) * rootAxis;
        const std::uint64_t rootEntries = rootX * rootY * rootZ;
        if (rootEntries > m_budget.maxRootEntries ||
            totalRootEntries + rootEntries > m_budget.maxRootEntries) {
            return setError(error, "APV GPU root indirection exceeds the budget");
        }
        totalRootEntries += rootEntries;
        if (volume.bricks.size() > m_budget.maxBricks ||
            totalBricks + volume.bricks.size() > m_budget.maxBricks) {
            return setError(error, "APV GPU brick count exceeds the budget");
        }
        totalBricks += static_cast<std::uint32_t>(volume.bricks.size());
    }

    const std::uint32_t residentBricks = residentBrickCount(volumes);
    const std::uint32_t slotDemand = std::max(residentBricks, 1u);
    const std::uint32_t slotsX = ceilCubeRoot(slotDemand);
    const std::uint32_t slotsY = slotsX;
    const std::uint32_t slotsZ =
        (slotDemand + slotsX * slotsY - 1u) / (slotsX * slotsY);
    const std::uint64_t poolWidth = static_cast<std::uint64_t>(slotsX) * 4u;
    const std::uint64_t poolHeight = static_cast<std::uint64_t>(slotsY) * 4u;
    const std::uint64_t poolDepth = static_cast<std::uint64_t>(slotsZ) * 4u;
    const std::uint64_t poolTexels = poolWidth * poolHeight * poolDepth;
    const std::uint32_t maxTextureSize =
        bgfx::getCaps() != nullptr ? bgfx::getCaps()->limits.maxTextureSize : 16384u;
    const std::uint64_t shTextureDepth = static_cast<std::uint64_t>(poolDepth) * 3u;
    const std::uint64_t auxTextureDepth = static_cast<std::uint64_t>(poolDepth) * 2u;
    const std::uint64_t l2TextureDepth =
        hasL2 ? static_cast<std::uint64_t>(poolDepth) * 4u : 0u;
    const std::uint64_t poolBytes =
        poolTexels * ((hasL2 ? 9ull : 5ull) * 16ull);
    if (poolBytes > m_budget.maxPoolBytes) {
        return setError(error, "APV GPU pool exceeds the byte budget");
    }
    if (poolWidth > maxTextureSize || poolHeight > maxTextureSize ||
        poolDepth > maxTextureSize || shTextureDepth > maxTextureSize ||
        auxTextureDepth > maxTextureSize ||
        (hasL2 && l2TextureDepth > maxTextureSize) || shTextureDepth > 0xffffu ||
        auxTextureDepth > 0xffffu || (hasL2 && l2TextureDepth > 0xffffu) ||
        poolTexels > kApvMaxPoolTexels) {
        return setError(error, "APV GPU brick pool exceeds texture limits");
    }

    m_slotCapacity = slotsX * slotsY * slotsZ;
    m_slotUsed.assign(m_slotCapacity, 0);
    m_slotEverUsed.assign(m_slotCapacity, 0);
    m_freeSlots.clear();
    m_freeSlots.reserve(m_slotCapacity);
    for (std::uint32_t slot = m_slotCapacity; slot > 0; --slot) {
        m_freeSlots.push_back(slot - 1u);
    }

    std::vector<Vec4> volumeEntries;
    volumeEntries.reserve(volumes.size() * 4);
    std::vector<std::uint32_t> indexEntries(static_cast<std::size_t>(totalRootEntries), 0);
    std::vector<float> poolSH(static_cast<std::size_t>(poolTexels) * 3u * 4u, 0.0f);
    std::vector<float> poolAux(static_cast<std::size_t>(poolTexels) * 2u * 4u, 0.0f);
    std::vector<float> poolL2(
        hasL2 ? static_cast<std::size_t>(poolTexels) * 4u * 4u : 0u, 0.0f);

    std::vector<LayoutVolume> layout;
    layout.reserve(volumes.size());
    std::uint32_t rootOffset = 0;
    for (const ApvGpuVolume& volume : volumes) {
        const std::uint64_t rootAxis = powerOfThree(volume.simplificationLevels);
        const std::uint32_t rootDims[3] = {
            static_cast<std::uint32_t>(static_cast<std::uint64_t>(volume.cellCounts[0]) * rootAxis),
            static_cast<std::uint32_t>(static_cast<std::uint64_t>(volume.cellCounts[1]) * rootAxis),
            static_cast<std::uint32_t>(static_cast<std::uint64_t>(volume.cellCounts[2]) * rootAxis)};
        const float brickSize = std::max(volume.minDistanceBetweenProbes, 1.0e-4f) * 3.0f;
        const float cellSize = brickSize * static_cast<float>(rootAxis);
        LayoutVolume layoutVolume;
        layoutVolume.min = volume.min;
        layoutVolume.cellCounts[0] = volume.cellCounts[0];
        layoutVolume.cellCounts[1] = volume.cellCounts[1];
        layoutVolume.cellCounts[2] = volume.cellCounts[2];
        layoutVolume.simplificationLevels = volume.simplificationLevels;
        layoutVolume.shBands = volume.shBands;
        layoutVolume.minDistanceBetweenProbes = volume.minDistanceBetweenProbes;
        layoutVolume.skyOcclusion = volume.skyOcclusion;
        layoutVolume.probeOcclusion = volume.probeOcclusion;
        layoutVolume.cells = volume.cells;
        layoutVolume.bricks = volume.bricks;
        layoutVolume.brickSlots.assign(volume.bricks.size(), kApvInvalidSlot);
        layoutVolume.rootOffset = rootOffset;
        layoutVolume.rootDims[0] = rootDims[0];
        layoutVolume.rootDims[1] = rootDims[1];
        layoutVolume.rootDims[2] = rootDims[2];

        volumeEntries.push_back(Vec4(volume.min.x, volume.min.y, volume.min.z,
                                     volume.minDistanceBetweenProbes));
        volumeEntries.push_back(Vec4(static_cast<float>(volume.cellCounts[0]),
                                     static_cast<float>(volume.cellCounts[1]),
                                     static_cast<float>(volume.cellCounts[2]),
                                     static_cast<float>(volume.simplificationLevels)));
        volumeEntries.push_back(Vec4(static_cast<float>(rootDims[0]), static_cast<float>(rootDims[1]),
                                     static_cast<float>(rootDims[2]),
                                     static_cast<float>(rootOffset)));
        volumeEntries.push_back(Vec4(cellSize, volume.skyOcclusion ? 1.0f : 0.0f,
                                     static_cast<float>(volume.shBands), 0.0f));

        for (std::size_t cellIndex = 0; cellIndex < volume.cells.size(); ++cellIndex) {
            const ApvGpuCell& cell = volume.cells[cellIndex];
            const bool resident = volume.cellResident.empty() ||
                                  volume.cellResident[cellIndex] != 0;
            for (std::uint32_t local = 0; local < cell.brickCount; ++local) {
                const std::uint32_t brickIndex = cell.brickStart + local;
                if (brickIndex >= volume.bricks.size()) {
                    release();
                    return setError(error, "APV GPU cell references an invalid brick");
                }
                const ApvGpuBrick& brick = volume.bricks[brickIndex];
                const std::uint32_t level = std::min(brick.subdivisionLevel,
                                                     volume.simplificationLevels);
                const std::uint64_t span = powerOfThree(level);
                if (brick.position[0] < 0 || brick.position[1] < 0 || brick.position[2] < 0 ||
                    static_cast<std::uint64_t>(brick.position[0]) + span > rootAxis ||
                    static_cast<std::uint64_t>(brick.position[1]) + span > rootAxis ||
                    static_cast<std::uint64_t>(brick.position[2]) + span > rootAxis) {
                    release();
                    return setError(error, "APV GPU brick is outside its cell");
                }

                if (!resident) {
                    continue;
                }
                std::uint32_t slot = 0;
                if (!allocateSlot(slot)) {
                    release();
                    return setError(error, "APV GPU has no free brick slot");
                }
                layoutVolume.brickSlots[brickIndex] = slot;
                const std::uint32_t slotX = slot % slotsX;
                const std::uint32_t slotY = (slot / slotsX) % slotsY;
                const std::uint32_t slotZ = slot / (slotsX * slotsY);
                const std::uint32_t entry = packedIndex(slot, level);
                for (std::uint64_t z = 0; z < span; ++z) {
                    for (std::uint64_t y = 0; y < span; ++y) {
                        for (std::uint64_t x = 0; x < span; ++x) {
                            const std::uint32_t rootX =
                                static_cast<std::uint32_t>(cell.coord[0]) * static_cast<std::uint32_t>(rootAxis) +
                                static_cast<std::uint32_t>(brick.position[0]) + static_cast<std::uint32_t>(x);
                            const std::uint32_t rootY =
                                static_cast<std::uint32_t>(cell.coord[1]) * static_cast<std::uint32_t>(rootAxis) +
                                static_cast<std::uint32_t>(brick.position[1]) + static_cast<std::uint32_t>(y);
                            const std::uint32_t rootZ =
                                static_cast<std::uint32_t>(cell.coord[2]) * static_cast<std::uint32_t>(rootAxis) +
                                static_cast<std::uint32_t>(brick.position[2]) + static_cast<std::uint32_t>(z);
                            if (rootX >= rootDims[0] || rootY >= rootDims[1] || rootZ >= rootDims[2]) {
                                release();
                                return setError(error, "APV GPU root indirection is out of range");
                            }
                            const std::uint64_t rootIndex =
                                (static_cast<std::uint64_t>(rootZ) * rootDims[1] + rootY) * rootDims[0] +
                                rootX;
                            indexEntries[static_cast<std::size_t>(rootOffset + rootIndex)] = entry;
                        }
                    }
                }

                for (std::uint32_t localZ = 0; localZ < kApvProbesPerBrickAxis; ++localZ) {
                    for (std::uint32_t localY = 0; localY < kApvProbesPerBrickAxis; ++localY) {
                        for (std::uint32_t localX = 0; localX < kApvProbesPerBrickAxis; ++localX) {
                            const std::uint32_t localIndex =
                                localX + kApvProbesPerBrickAxis *
                                             (localY + kApvProbesPerBrickAxis * localZ);
                            const std::size_t probeIndex =
                                static_cast<std::size_t>(brickIndex) * kApvProbesPerBrick + localIndex;
                            const float weight =
                                static_cast<float>(volume.validity[probeIndex]) / 255.0f;
                            const std::uint32_t poolX = slotX * 4u + localX;
                            const std::uint32_t poolY = slotY * 4u + localY;
                            const std::uint32_t poolZ = slotZ * 4u + localZ;
                            const std::array<Vec4, 7>& source = volume.probes[probeIndex];
                            const Vec4 r(source[0].x * weight, source[0].y * weight,
                                         source[0].z * weight, source[0].w * weight);
                            const Vec4 g(source[1].x * weight, source[1].y * weight,
                                         source[1].z * weight, source[1].w * weight);
                            const Vec4 b(source[2].x * weight, source[2].y * weight,
                                         source[2].z * weight, source[2].w * weight);
                            const Vec4 sky = volume.skyOcclusion
                                                 ? Vec4(volume.skyOcclusionValues[probeIndex].x * weight,
                                                        volume.skyOcclusionValues[probeIndex].y * weight,
                                                        volume.skyOcclusionValues[probeIndex].z * weight,
                                                        volume.skyOcclusionValues[probeIndex].w * weight)
                                                 : Vec4(0.0f, 0.0f, 0.0f, 0.0f);
                            const std::uint32_t zOffset = static_cast<std::uint32_t>(poolDepth);
                            const std::uint32_t shRZ = poolZ;
                            const std::uint32_t shGZ = poolZ + zOffset;
                            const std::uint32_t shBZ = poolZ + zOffset * 2u;
                            const std::uint32_t auxSkyZ = poolZ;
                            const std::uint32_t auxWeightZ = poolZ + zOffset;
                            if (!writePoolProbe(poolSH, static_cast<std::uint32_t>(poolWidth),
                                                static_cast<std::uint32_t>(poolHeight), poolX, poolY,
                                                shRZ, r) ||
                                !writePoolProbe(poolSH, static_cast<std::uint32_t>(poolWidth),
                                                static_cast<std::uint32_t>(poolHeight), poolX, poolY,
                                                shGZ, g) ||
                                !writePoolProbe(poolSH, static_cast<std::uint32_t>(poolWidth),
                                                static_cast<std::uint32_t>(poolHeight), poolX, poolY,
                                                shBZ, b) ||
                                !writePoolProbe(poolAux, static_cast<std::uint32_t>(poolWidth),
                                                static_cast<std::uint32_t>(poolHeight), poolX, poolY,
                                                auxSkyZ, sky) ||
                                !writePoolProbe(poolAux, static_cast<std::uint32_t>(poolWidth),
                                                static_cast<std::uint32_t>(poolHeight), poolX, poolY,
                                                auxWeightZ, Vec4(weight, 0.0f, 0.0f, 0.0f))) {
                                release();
                                return setError(error, "APV GPU pool write is out of range");
                            }
                            if (hasL2 && volume.shBands > 1) {
                                const Vec4 l2r(source[3].x * weight, source[3].y * weight,
                                               source[3].z * weight, source[3].w * weight);
                                const Vec4 l2g(source[4].x * weight, source[4].y * weight,
                                               source[4].z * weight, source[4].w * weight);
                                const Vec4 l2b(source[5].x * weight, source[5].y * weight,
                                               source[5].z * weight, source[5].w * weight);
                                const Vec4 l2c(source[6].x * weight, source[6].y * weight,
                                               source[6].z * weight, 0.0f);
                                if (!writePoolProbe(poolL2, static_cast<std::uint32_t>(poolWidth),
                                                    static_cast<std::uint32_t>(poolHeight), poolX,
                                                    poolY, poolZ, l2r) ||
                                    !writePoolProbe(poolL2, static_cast<std::uint32_t>(poolWidth),
                                                    static_cast<std::uint32_t>(poolHeight), poolX,
                                                    poolY, poolZ + zOffset, l2g) ||
                                    !writePoolProbe(poolL2, static_cast<std::uint32_t>(poolWidth),
                                                    static_cast<std::uint32_t>(poolHeight), poolX,
                                                    poolY, poolZ + zOffset * 2u, l2b) ||
                                    !writePoolProbe(poolL2, static_cast<std::uint32_t>(poolWidth),
                                                    static_cast<std::uint32_t>(poolHeight), poolX,
                                                    poolY, poolZ + zOffset * 3u, l2c)) {
                                    release();
                                    return setError(error, "APV GPU L2 pool write is out of range");
                                }
                            }
                        }
                    }
                }
            }
        }

        rootOffset += static_cast<std::uint32_t>(rootDims[0]) * rootDims[1] * rootDims[2];
        layout.push_back(std::move(layoutVolume));
    }

    if (m_freeSlots.size() != m_slotCapacity - residentBricks) {
        release();
        return setError(error, "APV GPU brick slot allocation is inconsistent");
    }

    const auto createPoolTexture = [&](const std::vector<float>& data, gfx::TextureFormat format,
                                       const char* name, gfx::TextureHandle& handle,
                                       std::uint64_t depth) {
        gfx::TextureDesc desc;
        desc.width = static_cast<std::uint16_t>(poolWidth);
        desc.height = static_cast<std::uint16_t>(poolHeight);
        desc.depth = static_cast<std::uint16_t>(depth);
        desc.is3D = true;
        desc.format = format;
        desc.flags = BGFX_SAMPLER_UVW_CLAMP;
        desc.data = data.data();
        desc.dataSize = static_cast<std::uint32_t>(data.size() * sizeof(float));
        desc.name = name;
        handle = m_resources->createTexture(desc);
        return handle.valid();
    };

    if (!createPoolTexture(poolSH, gfx::TextureFormat::RGBA32F, "apv.poolSH", m_poolSH,
                           shTextureDepth) ||
        !createPoolTexture(poolAux, gfx::TextureFormat::RGBA32F, "apv.poolAux", m_poolAux,
                           auxTextureDepth)) {
        release();
        return setError(error, "failed to create APV GPU pool textures");
    }
    if (hasL2 &&
        !createPoolTexture(poolL2, gfx::TextureFormat::RGBA32F, "apv.poolL2", m_poolL2,
                           l2TextureDepth)) {
        release();
        return setError(error, "failed to create APV GPU L2 pool texture");
    }

    gfx::BufferDesc indexDesc;
    indexDesc.type = gfx::BufferType::Storage;
    indexDesc.count = static_cast<std::uint32_t>(indexEntries.size());
    indexDesc.name = "apv.indices";
    m_indexBuffer = m_resources->createBuffer(indexDesc);
    if (!m_indexBuffer.valid() ||
        !m_resources->updateBuffer(m_indexBuffer, indexEntries.data(),
                                   static_cast<std::uint32_t>(indexEntries.size() * sizeof(std::uint32_t)))) {
        release();
        return setError(error, "failed to create APV GPU index buffer");
    }

    m_uniforms.params = Vec4(1.0f, static_cast<float>(volumes.size()),
                             static_cast<float>(slotsX), static_cast<float>(slotsY));
    m_uniforms.params2 = Vec4(static_cast<float>(slotsZ), static_cast<float>(poolWidth),
                              static_cast<float>(poolHeight), static_cast<float>(poolDepth));
    m_uniforms.occlusion = Vec4(hasProbeOcclusion ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
    for (std::size_t index = 0; index < volumes.size() && index < m_uniforms.volumeMin.size();
         ++index) {
        m_uniforms.volumeMin[index] = volumeEntries[index * 4 + 0];
        m_uniforms.cellCounts[index] = volumeEntries[index * 4 + 1];
        m_uniforms.rootDims[index] = volumeEntries[index * 4 + 2];
        m_uniforms.volumeParams[index] = volumeEntries[index * 4 + 3];
    }
    m_stats = {};
    m_stats.active = true;
    m_stats.volumes = static_cast<std::uint32_t>(volumes.size());
    for (const ApvGpuVolume& volume : volumes) {
        m_stats.cells += static_cast<std::uint32_t>(volume.cells.size());
        m_stats.residentCells += static_cast<std::uint32_t>(
            volume.cellResident.empty()
                ? volume.cells.size()
                : std::count_if(volume.cellResident.begin(), volume.cellResident.end(),
                                [](std::uint8_t value) { return value != 0; }));
        m_stats.bricks += static_cast<std::uint32_t>(volume.bricks.size());
        m_stats.probes += static_cast<std::uint32_t>(volume.probes.size());
    }
    m_stats.residentBricks = residentBricks;
    m_stats.poolSlotsX = slotsX;
    m_stats.poolSlotsY = slotsY;
    m_stats.poolSlotsZ = slotsZ;
    m_stats.slotCapacity = m_slotCapacity;
    m_stats.poolWidth = static_cast<std::uint32_t>(poolWidth);
    m_stats.poolHeight = static_cast<std::uint32_t>(poolHeight);
    m_stats.poolDepth = static_cast<std::uint32_t>(poolDepth);
    m_stats.poolBytes = poolBytes;
    m_stats.poolBudgetBytes = m_budget.maxPoolBytes;
    m_stats.brickBudget = m_budget.maxBricks;
    m_stats.probeOcclusion = hasProbeOcclusion;
    m_stats.rootEntries = static_cast<std::uint32_t>(totalRootEntries);
    m_stats.slotReuses = m_slotReuses;
    m_stats.slotDefrags = m_slotDefrags;
    m_layout = std::move(layout);
    m_rootEntries = std::move(indexEntries);
    m_active = true;
    if (!updateForwardBuffer(volumes, error)) {
        release();
        return false;
    }
    return true;
}

void ApvGpu::bind(gfx::Encoder& encoder) const {
    if (!m_initialized) {
        return;
    }
    const gfx::TextureHandle poolSH = m_active ? m_poolSH : m_fallbackPoolSH;
    const gfx::TextureHandle poolAux = m_active ? m_poolAux : m_fallbackPoolAux;
    const gfx::TextureHandle poolL2 =
        m_active && m_poolL2.valid() ? m_poolL2 : m_fallbackPoolL2;
    const gfx::BufferHandle indices = m_active ? m_indexBuffer : m_fallbackIndexBuffer;
    constexpr std::uint32_t flags = BGFX_SAMPLER_UVW_CLAMP;
    encoder.setTexture(static_cast<std::uint8_t>(kApvPoolStage + 0), m_poolSHSampler, poolSH,
                       flags);
    encoder.setTexture(static_cast<std::uint8_t>(kApvPoolStage + 1), m_poolAuxSampler, poolAux,
                       flags);
    encoder.setTexture(static_cast<std::uint8_t>(kApvPoolL2Stage), m_poolL2Sampler, poolL2,
                       flags);
    encoder.setStorageBuffer(static_cast<std::uint8_t>(kApvIndexStage), indices, bgfx::Access::Read);
}

void ApvGpu::bindForward(gfx::Encoder& encoder) const {
    if (!m_initialized) {
        return;
    }
    const gfx::BufferHandle data =
        m_active && m_forwardBuffer.valid() ? m_forwardBuffer : m_fallbackForwardBuffer;
    encoder.setStorageBuffer(static_cast<std::uint8_t>(kApvForwardIndexStage), data,
                             bgfx::Access::Read);
}

} // namespace hbg::render
