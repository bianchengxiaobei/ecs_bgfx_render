#pragma once

#include "core/bounds.h"
#include "core/math.h"

#include <array>
#include <cstdint>
#include <vector>

#include <entt/entt.hpp>

namespace hbg::ecs {

struct LocalToWorld {
    Mat4 value = Mat4::identity();
};

struct PreviousLocalToWorld {
    Mat4 value = Mat4::identity();
};

struct RenderBounds {
    Bounds value{};
};

struct WorldRenderBounds {
    Bounds value{};
};

struct MaterialMeshInfo {
    std::int32_t material = -1;
    std::int32_t mesh = -1;
    std::int8_t submesh = 0;

    static constexpr std::int32_t arrayIndexToStaticIndex(std::int32_t index) {
        return index < 0 ? index : -index - 1;
    }

    static constexpr std::int32_t staticIndexToArrayIndex(std::int32_t staticIndex) {
        return staticIndex < 0 ? -staticIndex - 1 : -1;
    }

    static constexpr MaterialMeshInfo fromArrayIndices(std::int32_t materialIndex,
                                                       std::int32_t meshIndex,
                                                       std::int8_t submeshIndex = 0) {
        return MaterialMeshInfo{arrayIndexToStaticIndex(materialIndex),
                                arrayIndexToStaticIndex(meshIndex),
                                submeshIndex};
    }

    std::int32_t materialArrayIndex() const { return staticIndexToArrayIndex(material); }
    std::int32_t meshArrayIndex() const { return staticIndexToArrayIndex(mesh); }
};

enum class MotionVectorGenerationMode : std::int32_t {
    Camera = 0,
    Object = 1,
    ForceNoMotion = 2,
};

enum class ShadowCastingMode : std::int32_t {
    Off = 0,
    On = 1,
    TwoSided = 2,
    ShadowsOnly = 3,
};

struct RenderFilterSettings {
    std::int32_t layer = 0;
    std::uint32_t renderingLayerMask = 0xffffffffu;
    std::int32_t sortingLayer = 0;
    std::int32_t sortingOrder = 0;
    std::int32_t rendererPriority = 0;
    MotionVectorGenerationMode motionMode = MotionVectorGenerationMode::Object;
    ShadowCastingMode shadowCastingMode = ShadowCastingMode::On;
    bool receiveShadows = true;
    bool staticShadowCaster = false;

    bool isInMotionPass() const { return motionMode != MotionVectorGenerationMode::Camera; }
};

struct MeshLODGroupComponent {
    entt::entity parentGroup = entt::null;
    std::int32_t parentMask = 0;
    Vec4 lodDistances0{};
    Vec4 lodDistances1{};
    Vec3 localReferencePoint{};
};

struct LODGroupWorldReferencePoint {
    Vec3 value{};
};

struct MeshLODComponent {
    entt::entity group = entt::null;
    entt::entity parentGroup = entt::null;
    std::int32_t lodMask = 0;
};

struct LODRange {
    float minDist = 0.0f;
    float maxDist = 0.0f;
};

struct RootLODRange {
    LODRange lod{};
};

struct LODWorldReferencePoint {
    Vec3 value{};
};

struct RootLODWorldReferencePoint {
    Vec3 value{};
};

struct EntitiesGraphicsBatchPartition {
    std::uint64_t partitionValue = 0;
};

struct Hash128 {
    std::uint64_t high = 0;
    std::uint64_t low = 0;
};

struct FrozenRenderSceneTag {
    Hash128 sceneGuid{};
    std::int32_t sectionIndex = 0;
    std::int32_t hasStreamedLOD = 0;
};

struct BuiltinMaterialPropertyUnity_MatrixPreviousM {
    Mat4 value = Mat4::identity();
};

struct BuiltinMaterialPropertyUnity_LightmapST {
    Vec4 value = Vec4(1.0f, 1.0f, 0.0f, 0.0f);
};

struct BuiltinMaterialPropertyUnity_LightmapIndex {
    Vec4 value = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
};

struct BuiltinMaterialPropertyUnity_LODFade {
    Vec4 value = Vec4(1.0f, 1.0f, 0.0f, 0.0f);
};

struct SHCoefficients {
    std::array<Vec4, 8> sh{};

    bool operator==(const SHCoefficients&) const = default;
};

static_assert(sizeof(SHCoefficients) == 128);

struct BuiltinMaterialPropertyUnity_SHCoefficients {
    SHCoefficients value{};
};

struct MaterialOverridePropertyRecord {
    std::vector<std::uint32_t> propertyTypeIds;
};

struct CustomProbeTag {};
struct BlendProbeTag {};
struct AmbientProbeTag {};
struct ProxyVolumeProbeTag {
    std::uint32_t volumeIndex = 0;
};
struct ApvProbeTag {
    std::uint32_t volumeIndex = 0;
    Vec3 lastPosition{};
    bool hasLastPosition = false;
    std::uint64_t lastSkyRevision = 0;
    bool hasLastSkyRevision = false;
    std::uint32_t lastCellIndex = 0;
    std::uint64_t lastCellRevision = 0;
    bool hasLastCell = false;
};

struct DeformedEntity {
    entt::entity value = entt::null;
};

struct DeformedMeshIndex {
    std::uint32_t value = 0;
};

struct SkinMatrixBufferIndex {
    std::int32_t value = 0;
};

struct SkinAssetHandle {
    std::uint32_t value = UINT32_MAX;
};

struct BlendWeightBufferIndex {
    std::int32_t value = 0;
};

inline constexpr std::uint32_t kMaxBlendShapeWeights = 32;

struct BlendShapeWeights {
    std::array<float, kMaxBlendShapeWeights> values{};
    std::uint32_t count = 0;
};

struct BoneWeight {
    float weight = 0.0f;
    std::uint32_t index = 0;
};

struct MaterialColor {
    Vec4 value{};
};

struct HDRPMaterialPropertyBaseColor {
    Vec4 value{};
};

struct HDRPMaterialPropertyEmissiveColor {
    Vec3 value{};
};

struct HDRPMaterialPropertyAlphaCutoff {
    float value = 0.0f;
};

struct HDRPMaterialPropertyMetallic {
    float value = 0.0f;
};

struct HDRPMaterialPropertySmoothness {
    float value = 0.0f;
};

struct DisableRendering {};
struct DepthSortedTag {};
struct MotionVectorsTag {};
struct WorldToLocalTag {};
struct PerInstanceCullingTag {};
struct StaticTag {};

struct DontUpdateWorldRenderBoundsTag {};
struct DontUpdateLODRangeTag {};
struct DontUpdateLODWorldReferencePointTag {};
struct DontUpdateLODGroupWorldReferencePointTag {};
struct DontUpdateRootLODWorldReferencePointTag {};
struct DontUpdateBuiltinMaterialPropertyUnity_MatrixPreviousMTag {};

} // namespace hbg::ecs
