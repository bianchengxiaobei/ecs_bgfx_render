#pragma once

namespace hbg::ecs_debug {

struct EntitiesGraphicsDebugSettings {
    bool recreateAllBatches = false;
    bool forceInstanceDataUpload = false;
};

inline EntitiesGraphicsDebugSettings& debugSettings() noexcept {
    static EntitiesGraphicsDebugSettings settings;
    return settings;
}

inline void requestRecreateAllBatches() noexcept {
    debugSettings().recreateAllBatches = true;
}

inline void requestForceInstanceDataUpload() noexcept {
    debugSettings().forceInstanceDataUpload = true;
}

inline void endFrame() noexcept {
    debugSettings() = {};
}

} // namespace hbg::ecs_debug
