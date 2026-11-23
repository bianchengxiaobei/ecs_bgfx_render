#pragma once

#include "core/bounds.h"
#include "core/math.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace hbg::ecs_occlusion {

enum class ProjectionType : std::uint8_t {
    Perspective,
    Orthographic,
};

enum class HiZResult : std::uint8_t {
    Visible,
    Occluded,
};

struct HiZView {
    Mat4 viewProjection = Mat4::identity();
    ProjectionType projection = ProjectionType::Perspective;
    float nearPlane = 0.1f;
    float depthBias = 1.0e-4f;
    bool homogeneousDepth = false;
    bool originBottomLeft = false;
};

struct HiZScreenBounds {
    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    float nearestDepth = 1.0f;
    bool valid = false;
};

struct HiZTestStats {
    std::uint64_t tests = 0;
    std::uint64_t occluded = 0;
    std::uint64_t mipSamples = 0;
};

class HiZBuffer {
public:
    bool build(std::span<const float> depth, std::uint16_t width, std::uint16_t height,
               std::string* error = nullptr);
    void clear() noexcept;

    bool valid() const noexcept { return !m_mipWidths.empty(); }
    std::uint16_t width() const noexcept { return m_width; }
    std::uint16_t height() const noexcept { return m_height; }
    std::uint8_t mipCount() const noexcept;
    std::uint16_t mipWidth(std::uint8_t mip) const noexcept;
    std::uint16_t mipHeight(std::uint8_t mip) const noexcept;
    std::span<const float> mip(std::uint8_t mip) const noexcept;

    HiZResult test(const Bounds& worldBounds, const HiZView& view,
                   HiZTestStats* stats = nullptr) const;

private:
    std::uint32_t mipOffset(std::uint8_t mip) const noexcept;

    std::uint16_t m_width = 0;
    std::uint16_t m_height = 0;
    std::vector<float> m_data;
    std::vector<std::uint32_t> m_offsets;
    std::vector<std::uint16_t> m_mipWidths;
    std::vector<std::uint16_t> m_mipHeights;
};

bool projectBounds(const Bounds& worldBounds, const HiZView& view, std::uint16_t width,
                   std::uint16_t height, HiZScreenBounds& bounds);

} // namespace hbg::ecs_occlusion
