#pragma once

#include "ecs_render/batch_table.h"
#include "ecs_render/render_world.h"
#include "ecs_render/upload.h"

#include <cstdint>
#include <string>
#include <vector>

namespace hbg::ecs_render {

class InstanceStore;

class EcsBatchBuilder {
public:
    EcsBatchBuilder(BatchTable& table, InstanceStore& store,
                    std::uint32_t graphicsArchetypeId,
                    std::uint32_t maxEntitiesPerBatch = 0);

    bool rebuild(RenderWorld& renderWorld, std::string* error = nullptr);
    bool flush();
    void endFrame();

    const UploadQueue& uploads() const noexcept { return m_uploads; }
    std::uint64_t bytesWritten() const noexcept { return m_bytesWritten; }
    std::uint32_t slotsWritten() const noexcept { return m_slotsWritten; }

private:
    BatchTable* m_table = nullptr;
    InstanceStore* m_store = nullptr;
    UploadQueue m_uploads;
    std::vector<std::byte> m_instanceData;
    std::uint32_t m_graphicsArchetypeId = kInvalidBatch;
    std::uint32_t m_maxEntitiesPerBatch = 0;
    std::uint64_t m_bytesWritten = 0;
    std::uint32_t m_slotsWritten = 0;
};

} // namespace hbg::ecs_render
