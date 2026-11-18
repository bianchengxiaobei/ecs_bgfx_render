#pragma once

#include "ecs_render/batch_table.h"
#include "render/culling/draw_source.h"

#include <cstdint>
#include <span>
#include <vector>

namespace hbg::ecs_asset {
class EcsRenderSceneBridge;
}

namespace hbg::render {
struct RenderScene;
}

namespace hbg::ecs_render {

class InstanceStore;
class RenderWorld;

class EcsBatchDrawSource final : public render::EcsDrawSource {
public:
    EcsBatchDrawSource(const BatchTable& table, const InstanceStore& store,
                       const RenderWorld& renderWorld,
                       const ecs_asset::EcsRenderSceneBridge& bridge,
                       const render::RenderScene& scene);

    void rebuild();

    std::span<const render::DrawItem> items() const override {
        return m_items;
    }
    gfx::BufferHandle instanceBuffer() const override;

private:
    const BatchTable* m_table = nullptr;
    const InstanceStore* m_store = nullptr;
    const RenderWorld* m_renderWorld = nullptr;
    const ecs_asset::EcsRenderSceneBridge* m_bridge = nullptr;
    const render::RenderScene* m_scene = nullptr;
    std::vector<render::DrawItem> m_items;
};

} // namespace hbg::ecs_render
