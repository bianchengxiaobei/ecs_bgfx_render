#pragma once

#include <cstddef>
#include <cstdint>

namespace hbg::ecs_render {

enum class BatchMotionMode : std::uint8_t {
    Camera = 0,
    Object = 1,
    ForceNoMotion = 2,
};

enum class BatchShadowMode : std::uint8_t {
    Off = 0,
    On = 1,
    TwoSided = 2,
    ShadowsOnly = 3,
};

struct BatchFilterSettings {
    std::uint8_t layer = 0;
    std::uint32_t renderingLayerMask = 0xffffffffu;
    std::int32_t sortingLayer = 0;
    std::int32_t sortingOrder = 0;
    std::int32_t rendererPriority = 0;
    BatchMotionMode motionMode = BatchMotionMode::Object;
    BatchShadowMode shadowCastingMode = BatchShadowMode::On;
    bool receiveShadows = true;
    bool staticShadowCaster = false;
    bool allDepthSorted = false;

    bool operator==(const BatchFilterSettings&) const = default;
};

struct BatchFilterSettingsHash {
    std::size_t operator()(const BatchFilterSettings& settings) const noexcept {
        std::uint64_t hash = 1469598103934665603ull;
        const auto mix = [&hash](const std::uint64_t value) {
            hash ^= value;
            hash *= 1099511628211ull;
        };

        mix(settings.layer);
        mix(settings.renderingLayerMask);
        mix(static_cast<std::uint32_t>(settings.sortingLayer));
        mix(static_cast<std::uint32_t>(settings.sortingOrder));
        mix(static_cast<std::uint32_t>(settings.rendererPriority));
        mix(static_cast<std::uint8_t>(settings.motionMode));
        mix(static_cast<std::uint8_t>(settings.shadowCastingMode));
        mix(settings.receiveShadows ? 1u : 0u);
        mix(settings.staticShadowCaster ? 1u : 0u);
        mix(settings.allDepthSorted ? 1u : 0u);

        return static_cast<std::size_t>(hash ^ (hash >> 32));
    }
};

} // namespace hbg::ecs_render
