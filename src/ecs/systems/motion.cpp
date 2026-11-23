#include "ecs/systems/motion.h"

#include "ecs/components.h"

namespace hbg::ecs {
namespace {

bool isZeroMatrix(const Mat4& matrix) {
    for (const float value : matrix.values) {
        if (value != 0.0f) {
            return false;
        }
    }
    return true;
}

} // namespace

void initializeMatrixPrevious(entt::registry& registry) {
    auto view = registry.view<LocalToWorld, BuiltinMaterialPropertyUnity_MatrixPreviousM>(
        entt::exclude<DontUpdateBuiltinMaterialPropertyUnity_MatrixPreviousMTag,
                      FrozenRenderSceneTag>);
    view.each([](const entt::entity, const LocalToWorld& localToWorld,
                 BuiltinMaterialPropertyUnity_MatrixPreviousM& previous) {
        if (isZeroMatrix(previous.value)) {
            previous.value = localToWorld.value;
        }
    });
}

void updateMatrixPrevious(entt::registry& registry) {
    auto view = registry.view<LocalToWorld, BuiltinMaterialPropertyUnity_MatrixPreviousM>(
        entt::exclude<DontUpdateBuiltinMaterialPropertyUnity_MatrixPreviousMTag,
                      FrozenRenderSceneTag>);
    view.each([](const entt::entity, const LocalToWorld& localToWorld,
                 BuiltinMaterialPropertyUnity_MatrixPreviousM& previous) {
        previous.value = localToWorld.value;
    });
}

} // namespace hbg::ecs
