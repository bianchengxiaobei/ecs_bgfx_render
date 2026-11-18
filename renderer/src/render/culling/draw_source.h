#pragma once

#include "gfx/buffer.h"
#include "render/culling/draw_list.h"

#include <span>

namespace hbg::render {

class EcsDrawSource {
public:
    virtual ~EcsDrawSource() = default;

    virtual std::span<const DrawItem> items() const = 0;
    virtual gfx::BufferHandle instanceBuffer() const = 0;
};

} // namespace hbg::render
