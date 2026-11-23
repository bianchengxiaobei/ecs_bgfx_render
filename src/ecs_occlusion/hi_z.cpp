#include "ecs_occlusion/hi_z.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace hbg::ecs_occlusion {
namespace {

Vec4 transformPoint4(const Mat4& matrix, const Vec3& point) {
    return Vec4(matrix.values[0] * point.x + matrix.values[4] * point.y +
                    matrix.values[8] * point.z + matrix.values[12],
                matrix.values[1] * point.x + matrix.values[5] * point.y +
                    matrix.values[9] * point.z + matrix.values[13],
                matrix.values[2] * point.x + matrix.values[6] * point.y +
                    matrix.values[10] * point.z + matrix.values[14],
                matrix.values[3] * point.x + matrix.values[7] * point.y +
                    matrix.values[11] * point.z + matrix.values[15]);
}

Vec4 lerpClip(const Vec4& a, const Vec4& b, float t) {
    return Vec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
                a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

} // namespace

void HiZBuffer::clear() noexcept {
    m_width = 0;
    m_height = 0;
    m_data.clear();
    m_offsets.clear();
    m_mipWidths.clear();
    m_mipHeights.clear();
}

bool HiZBuffer::build(const std::span<const float> depth, const std::uint16_t width,
                      const std::uint16_t height, std::string* error) {
    clear();
    if (error != nullptr) {
        error->clear();
    }
    if (width == 0 || height == 0) {
        if (error != nullptr) {
            *error = "Hi-Z dimensions must be non-zero";
        }
        return false;
    }

    const std::size_t required = static_cast<std::size_t>(width) * height;
    if (depth.size() < required) {
        if (error != nullptr) {
            *error = "Hi-Z depth buffer is smaller than width * height";
        }
        return false;
    }

    std::uint32_t mipW = width;
    std::uint32_t mipH = height;
    for (;;) {
        m_mipWidths.push_back(static_cast<std::uint16_t>(mipW));
        m_mipHeights.push_back(static_cast<std::uint16_t>(mipH));
        if (mipW == 1 && mipH == 1) {
            break;
        }
        mipW = std::max(1u, (mipW + 1u) / 2u);
        mipH = std::max(1u, (mipH + 1u) / 2u);
    }

    std::size_t total = 0;
    m_offsets.reserve(m_mipWidths.size());
    for (std::size_t mip = 0; mip < m_mipWidths.size(); ++mip) {
        m_offsets.push_back(static_cast<std::uint32_t>(total));
        total += static_cast<std::size_t>(m_mipWidths[mip]) * m_mipHeights[mip];
    }
    m_data.resize(total);

    for (std::size_t index = 0; index < required; ++index) {
        const float value = depth[index];
        m_data[index] = std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 1.0f;
    }

    for (std::size_t mip = 1; mip < m_mipWidths.size(); ++mip) {
        const std::uint32_t sourceWidth = m_mipWidths[mip - 1];
        const std::uint32_t sourceHeight = m_mipHeights[mip - 1];
        const std::uint32_t targetWidth = m_mipWidths[mip];
        const std::uint32_t targetHeight = m_mipHeights[mip];
        const float* source = m_data.data() + m_offsets[mip - 1];
        float* target = m_data.data() + m_offsets[mip];

        for (std::uint32_t y = 0; y < targetHeight; ++y) {
            const std::uint32_t y0 = std::min(y * 2u, sourceHeight - 1u);
            const std::uint32_t y1 = std::min(y0 + 1u, sourceHeight - 1u);
            for (std::uint32_t x = 0; x < targetWidth; ++x) {
                const std::uint32_t x0 = std::min(x * 2u, sourceWidth - 1u);
                const std::uint32_t x1 = std::min(x0 + 1u, sourceWidth - 1u);
                const float a = source[y0 * sourceWidth + x0];
                const float b = source[y0 * sourceWidth + x1];
                const float c = source[y1 * sourceWidth + x0];
                const float d = source[y1 * sourceWidth + x1];
                target[y * targetWidth + x] = std::max(std::max(a, b), std::max(c, d));
            }
        }
    }

    m_width = width;
    m_height = height;
    return true;
}

std::uint8_t HiZBuffer::mipCount() const noexcept {
    return static_cast<std::uint8_t>(m_mipWidths.size());
}

std::uint16_t HiZBuffer::mipWidth(const std::uint8_t mip) const noexcept {
    return mip < m_mipWidths.size() ? m_mipWidths[mip] : 0;
}

std::uint16_t HiZBuffer::mipHeight(const std::uint8_t mip) const noexcept {
    return mip < m_mipHeights.size() ? m_mipHeights[mip] : 0;
}

std::uint32_t HiZBuffer::mipOffset(const std::uint8_t mip) const noexcept {
    return mip < m_offsets.size() ? m_offsets[mip] : 0;
}

std::span<const float> HiZBuffer::mip(const std::uint8_t mip) const noexcept {
    if (mip >= m_mipWidths.size()) {
        return {};
    }
    return std::span<const float>(m_data.data() + mipOffset(mip),
                                  static_cast<std::size_t>(m_mipWidths[mip]) *
                                      m_mipHeights[mip]);
}

bool projectBounds(const Bounds& worldBounds, const HiZView& view, const std::uint16_t width,
                   const std::uint16_t height, HiZScreenBounds& bounds) {
    bounds = {};
    if (!worldBounds.valid() || width == 0 || height == 0) {
        return false;
    }

    const bool perspective = view.projection == ProjectionType::Perspective;
    const float nearPlane = perspective ? std::max(view.nearPlane, 1.0e-6f) : 0.0f;

    std::array<Vec4, 8> corners{};
    bool anyInFront = false;
    bool anyBehind = false;
    for (std::uint32_t corner = 0; corner < 8; ++corner) {
        const Vec3 point((corner & 1u) != 0 ? worldBounds.max.x : worldBounds.min.x,
                         (corner & 2u) != 0 ? worldBounds.max.y : worldBounds.min.y,
                         (corner & 4u) != 0 ? worldBounds.max.z : worldBounds.min.z);
        corners[corner] = transformPoint4(view.viewProjection, point);
        if (!perspective || corners[corner].w >= nearPlane) {
            anyInFront = true;
        } else {
            anyBehind = true;
        }
    }
    if (!anyInFront) {
        return false;
    }

    std::array<Vec3, 20> projected{};
    std::size_t projectedCount = 0;
    const auto addProjected = [&](const Vec4& clip) {
        if (perspective) {
            if (!(clip.w >= nearPlane)) {
                return;
            }
            const float inverseW = 1.0f / clip.w;
            projected[projectedCount++] =
                Vec3(clip.x * inverseW, clip.y * inverseW, clip.z * inverseW);
        } else {
            projected[projectedCount++] = Vec3(clip.x, clip.y, clip.z);
        }
    };

    for (const Vec4& corner : corners) {
        addProjected(corner);
    }

    if (perspective && anyBehind) {
        static constexpr std::array<std::array<std::uint8_t, 2>, 12> kEdges{{
            {{0, 1}}, {{1, 3}}, {{3, 2}}, {{2, 0}},
            {{4, 6}}, {{6, 7}}, {{7, 5}}, {{5, 4}},
            {{4, 0}}, {{2, 6}}, {{1, 5}}, {{7, 3}},
        }};
        for (const auto& edge : kEdges) {
            const Vec4& a = corners[edge[0]];
            const Vec4& b = corners[edge[1]];
            if ((a.w < nearPlane) != (b.w < nearPlane)) {
                const float t = (nearPlane - a.w) / (b.w - a.w);
                addProjected(lerpClip(a, b, t));
            }
        }
    }

    if (projectedCount == 0) {
        return false;
    }

    float minX = std::numeric_limits<float>::max();
    float minY = std::numeric_limits<float>::max();
    float minZ = std::numeric_limits<float>::max();
    float maxX = std::numeric_limits<float>::lowest();
    float maxY = std::numeric_limits<float>::lowest();
    for (std::size_t index = 0; index < projectedCount; ++index) {
        const Vec3& point = projected[index];
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
            return false;
        }
        const float depth =
            view.homogeneousDepth ? point.z * 0.5f + 0.5f : point.z;
        minX = std::min(minX, point.x);
        minY = std::min(minY, point.y);
        minZ = std::min(minZ, depth);
        maxX = std::max(maxX, point.x);
        maxY = std::max(maxY, point.y);
    }

    const float clampedMinZ =
        (perspective && anyBehind) || (!perspective && minZ < 0.0f && !view.homogeneousDepth)
            ? 0.0f
            : std::clamp(minZ, 0.0f, 1.0f);

    bounds.minX = (minX * 0.5f + 0.5f) * static_cast<float>(width);
    bounds.maxX = (maxX * 0.5f + 0.5f) * static_cast<float>(width);
    if (view.originBottomLeft) {
        bounds.minY = (minY * 0.5f + 0.5f) * static_cast<float>(height);
        bounds.maxY = (maxY * 0.5f + 0.5f) * static_cast<float>(height);
    } else {
        bounds.minY = (0.5f - maxY * 0.5f) * static_cast<float>(height);
        bounds.maxY = (0.5f - minY * 0.5f) * static_cast<float>(height);
    }
    bounds.nearestDepth = clampedMinZ;
    bounds.valid = bounds.maxX > 0.0f && bounds.minX < static_cast<float>(width) &&
                   bounds.maxY > 0.0f && bounds.minY < static_cast<float>(height);
    return true;
}

HiZResult HiZBuffer::test(const Bounds& worldBounds, const HiZView& view,
                          HiZTestStats* stats) const {
    if (!valid()) {
        return HiZResult::Visible;
    }

    HiZScreenBounds screen;
    if (!projectBounds(worldBounds, view, m_width, m_height, screen)) {
        return HiZResult::Visible;
    }
    if (stats != nullptr) {
        ++stats->tests;
    }
    if (!screen.valid || screen.nearestDepth >= 1.0f) {
        return HiZResult::Visible;
    }

    const int pixelMinX = static_cast<int>(
        std::floor(std::clamp(screen.minX, 0.0f, static_cast<float>(m_width))));
    const int pixelMaxX = static_cast<int>(
        std::ceil(std::clamp(screen.maxX, 0.0f, static_cast<float>(m_width)))) - 1;
    const int pixelMinY = static_cast<int>(
        std::floor(std::clamp(screen.minY, 0.0f, static_cast<float>(m_height))));
    const int pixelMaxY = static_cast<int>(
        std::ceil(std::clamp(screen.maxY, 0.0f, static_cast<float>(m_height)))) - 1;
    if (pixelMaxX < pixelMinX || pixelMaxY < pixelMinY) {
        return HiZResult::Visible;
    }

    std::uint8_t selectedMip = 0;
    const std::uint8_t count = mipCount();
    for (; selectedMip < count; ++selectedMip) {
        const std::uint32_t scale = 1u << selectedMip;
        const int x0 = pixelMinX / static_cast<int>(scale);
        const int x1 = pixelMaxX / static_cast<int>(scale);
        const int y0 = pixelMinY / static_cast<int>(scale);
        const int y1 = pixelMaxY / static_cast<int>(scale);
        if (x1 - x0 + 1 <= 2 && y1 - y0 + 1 <= 2) {
            break;
        }
    }
    if (selectedMip >= count) {
        selectedMip = static_cast<std::uint8_t>(count - 1);
    }

    const std::uint32_t scale = 1u << selectedMip;
    const int mipW = mipWidth(selectedMip);
    const int mipH = mipHeight(selectedMip);
    const int sampleMinX = std::min(pixelMinX / static_cast<int>(scale), mipW - 1);
    const int sampleMaxX = std::min(pixelMaxX / static_cast<int>(scale), mipW - 1);
    const int sampleMinY = std::min(pixelMinY / static_cast<int>(scale), mipH - 1);
    const int sampleMaxY = std::min(pixelMaxY / static_cast<int>(scale), mipH - 1);

    const std::span<const float> data = mip(selectedMip);
    float maxDepth = 0.0f;
    std::uint32_t samples = 0;
    for (int y = sampleMinY; y <= sampleMaxY; ++y) {
        for (int x = sampleMinX; x <= sampleMaxX; ++x) {
            maxDepth = std::max(maxDepth, data[static_cast<std::size_t>(y) * mipW + x]);
            ++samples;
        }
    }
    if (stats != nullptr) {
        stats->mipSamples += samples;
    }

    const float bias = std::max(view.depthBias, 0.0f);
    if (screen.nearestDepth > maxDepth + bias) {
        if (stats != nullptr) {
            ++stats->occluded;
        }
        return HiZResult::Occluded;
    }
    return HiZResult::Visible;
}

} // namespace hbg::ecs_occlusion
