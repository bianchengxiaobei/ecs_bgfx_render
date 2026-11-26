# 03 ECS 数据模型与脏标记

## 0. 当前实现（M1 第一片，2026-11-18）

| 内容 | 文件 |
|---|---|
| entt registry 封装、create/destroy/clear/size | `src/ecs/world.h/.cpp` |
| 核心 POD 组件（变换/包围盒/MaterialMeshInfo/RenderFilterSettings/LOD/变形/光照/tag） | `src/ecs/components.h` |
| WorldRenderBounds 更新 | `src/ecs/systems/bounds.h/.cpp` |
| LODRange / GroupWorldReferencePoint | `src/ecs/systems/lod.h/.cpp` |
| MatrixPrevious 初始化/更新 | `src/ecs/systems/motion.h/.cpp` |
| SoA RenderWorld + slot/free-list + entity 映射 | `src/ecs_render/render_world.h/.cpp` |
| 全量提取 + stale slot 清理 | `src/ecs_render/extraction.h/.cpp` |
| mesh/material 资产句柄与名称查找 | `src/ecs_asset/asset_registry.h/.cpp` |
| `ecs` sidecar（instanceGroups/lodGroups/filter） | `src/ecs_asset/sidecar.h/.cpp` |
| `ECSI` 实例二进制（count/stride/flags/prev） | `src/ecs_asset/instance_blob.h/.cpp` |
| glTF `RenderScene` 资产表 + sidecar instanceGroup + `.ecsinst` → entt 实体 | `src/ecs_asset/scene_importer.h/.cpp` |
| RenderWorld → `RenderScene.objects` 旧路径桥 | `src/ecs_asset/ecs_render_scene.h/.cpp` |
| BatchKey / BatchTable / 容量拆分与 GC | `src/ecs_render/batch_key.h`、`batch_table.h/.cpp` |
| 属性布局 / layoutId / maxEntitiesPerBatch | `src/ecs_render/graphics_archetype.h/.cpp` |
| GPU 持久实例区 best-fit 分配/合并 | `src/ecs_render/gpu_allocator.h/.cpp` |
| 测试 | `tests/ecs/*`、`tests/ecs_asset/*`、`tests/ecs_render/*`（86 cases / 1084 assertions） |

当前已完成脏增量、1M CPU 侧导入/提取基准（`tools/bench_static_scene.cpp`）和 1M static source 基准（`ecs_render_smoke --ecs-bench`）；旧 RenderScene 桥用 3 实例 smoke 验证，M2 已增加 source-only bridge 路径。

## 1. entt 基础约定

- 版本：entt 3.13.0（本地 `E:\Learn\entt`）。
- 使用 `entt::registry` 作为唯一实体容器；组件均为 trivially copyable POD（除显式的资产句柄）。
- 渲染热路径不直接遍历多个 entt storage；先提取到 `RenderWorld` 的 SoA 数组。
- 需要多组件连续访问的地方使用 `entt::group`（owned）或专用 `RenderData` 组件；避免 `view.each` 时对其他 storage 的随机访问。
- 不依赖 entt 的自动变更检测；所有写入通过 helper 标脏（见 §4）。

## 2. 组件清单

### 2.1 变换与包围盒

```cpp
struct LocalToWorld { Mat4 value; };
struct PreviousLocalToWorld { Mat4 value; };   // 预留
struct BuiltinMaterialPropertyUnity_MatrixPreviousM { Mat4 value; }; // extraction 读取；当前所有 render slot 都写 GPU prevWorld
struct WorldToLocal { Mat4 value; };           // 可选，按需生成
struct RenderBounds { AABB local; };
struct WorldRenderBounds { AABB world; };      // 提取阶段写入
struct ChunkWorldRenderBounds { AABB world; }; // 本项目用 Batch 级 AABB 代替
```

- `LocalToWorld` 由用户/场景系统写入；写入后 `registry.patch<LocalToWorld>()` 或 `DirtyTracker::markEntity`，否则增量 extraction 看不到变化。
- `BuiltinMaterialPropertyUnity_MatrixPreviousM` 由 extraction 读取；缺失时回退当前 world，GPU 端仍保留 64B prevWorld。`PreviousLocalToWorld` 预留给 motion 系统。
- `WorldRenderBounds` 由 bounds 系统计算：`WorldRenderBounds = transformBounds(LocalToWorld, RenderBounds)`。
- 批级 AABB 由 `RenderWorld` 聚合，不需要 chunk component。

### 2.2 渲染标识

```cpp
struct MaterialMeshInfo {
    int32_t material;   // 负数：RenderMeshArray 静态索引；正数：运行时 MaterialHandle
    int32_t mesh;       // 同上
    int8_t  submesh;
};

struct RenderMeshArray {
    // 资产页：去重后的 mesh/material 数组
    std::vector<MeshHandle> meshes;
    std::vector<MaterialHandle> materials;
    uint64_t hash;      // 内容哈希，用于版本化
};
```

对齐 Entities Graphics：

- `MaterialMeshInfo` 的静态索引编码：`-index - 1`；运行时句柄为正数。参考 `$EG/Unity.Entities.Graphics/RenderMeshArray.cs:22-135`。
- `RenderMeshArray` 用资产 ID 页去重；实体只存 `RenderMeshArrayHandle + MaterialMeshInfo`。参考 `RenderMeshArray.cs:137-465`。

### 2.3 过滤/渲染状态

```cpp
enum class MotionVectorMode : uint8_t { Camera, ForceNoMotion, ForceMotion };
enum class ShadowCastingMode : uint8_t { Off, On, TwoSided, ShadowsOnly };

struct RenderFilterSettings {
    uint8_t layer = 0;
    uint32_t renderingLayerMask = 0xffffffffu;
    MotionVectorMode motionMode = MotionVectorMode::Camera;
    ShadowCastingMode shadowCastingMode = ShadowCastingMode::On;
    bool receiveShadows = false;
    bool staticShadowCaster = false;
    int16_t renderQueue = 2000;   // 可选覆盖
};
```

对应 Entities Graphics 的 `RenderFilterSettings`（`$EG/Unity.Entities.Graphics/RenderFilterSettings.cs:14-141`）以及 `MakeFilterSettings`（`EntitiesGraphicsSystem.cs:1176-1188`）。

### 2.4 LOD

```cpp
struct MeshLODGroupComponent {
    entt::entity parentGroup;
    int32_t parentMask;
    float4 lodDistances[2];
    float3 localReferencePoint;
};

struct MeshLODComponent {
    entt::entity group;
    entt::entity parentGroup;
    int32_t lodMask;
};

struct RootLODRange { float minDist; float maxDist; };
struct LODRange { float minDist; float maxDist; };
struct RootLODWorldReferencePoint { float3 value; };
struct LODWorldReferencePoint { float3 value; };
struct LODGroupWorldReferencePoint { float3 value; };
```

参考：`$EG/Unity.Entities.Graphics/MeshLODComponent.cs:12-78`、`LODRequirementsUpdateSystem.cs:16-102, 184-410`。
第一年只支持单层 LOD 组（不支持 deep HLOD，EG 也抛 NotImplemented）。T2-05 Phase 2H 起，流式 chunk 的 `SceneChunk.lodGroups` 会创建 group 实体并把实例组按 LOD 级展开；每个子实体写 `MeshLODComponent`/`LODRange`/`LODWorldReferencePoint`，group 与子实体都归 chunk owner 销毁。

### 2.5 变形

```cpp
struct DeformedMeshIndex { uint32_t value; };
struct SkinMatrixBufferIndex { uint32_t value; };
struct BlendWeightBufferIndex { uint32_t value; };
struct SharedMeshTracker { MeshHandle mesh; };
struct DeformedEntity { entt::entity source; };
```

参考：`$EG/Unity.Entities.Graphics/Deformations/Components/*`。

### 2.6 光照/探针

```cpp
struct LightmapIndex { uint16_t value; };       // 0xffff = 无
struct LightmapST { float4 value; };
struct DynamicLightmapST { float4 value; };
struct SHCoefficients { float4 sh[8]; };        // L2 SH 7 vec4 + ProbesOcclusion
struct CustomProbeTag {};
struct BlendProbeTag {};
struct AmbientProbeTag {};                      // 可选
```

参考：`$EG/Unity.Entities.Graphics/LightMaps.cs:13-114`、`BuiltinMaterialProperties/BuiltinMaterialPropertyUnity_SHCoefficientsAuthoring.cs`、`Probes/*`。
当前 `BuiltinMaterialPropertyUnity_SHCoefficients` 使用 8 vec4（`SHAr..SHC` + `ProbesOcclusion`），作为 `unity_SHCoefficients` 属性强制走 `InstancePropertyTexture`（texel 7–14）；custom/blend/ambient 由 sidecar 的 `instanceGroups[].probe` 选择。

### 2.7 控制/优化 tag

```cpp
struct StaticTag {};
struct FrozenRenderSceneTag {
    Hash128 sceneGuid;
    int32_t sectionIndex;
    int32_t hasStreamedLOD;
};
struct DisableRendering {};
struct DepthSortedTag {};
struct PerInstanceCullingTag {};
struct RemoveLocalBounds {};
```

参考：`RenderMeshUtility.cs:104-185`、`FrozenRenderSceneTagProxy.cs:11-50`、`DisableRenderingComponent.cs`。

### 2.8 材质属性组件

```cpp
template <typename T>
struct MaterialPropertyComponent { T value; };

struct BaseColor : MaterialPropertyComponent<float4> {};
struct EmissiveColor : MaterialPropertyComponent<float3> {};
struct AlphaCutoff : MaterialPropertyComponent<float> {};
struct Metallic : MaterialPropertyComponent<float> {};
struct Smoothness : MaterialPropertyComponent<float> {};
// ...
```

注册时绑定 `name` 与 GPU 大小：

```cpp
RegisterMaterialProperty<BaseColor>("_BaseColor", /*gpuSize=*/16);
```

参考：`$EG/Unity.Entities.Graphics/MaterialPropertyAttribute.cs:9-29`、`EntitiesGraphicsSystem.cs:1037-1115`、`HDRPMaterialProperties/**`。

## 3. RenderWorld（SoA）

### 3.1 设计目标

- 1M 实体时，剔除/属性打包只触碰连续数组。
- 实体在 entt 中移动/删除不会破坏 GPU 实例槽位（stable slot）。
- 每个实体有一个稳定的 `slot`（0..N-1），由 free-list 分配；删除时回收。
- slot 可以迁移到不同 batch（材质/网格变化时），但迁移必须走结构性变更队列。

### 3.2 数据结构

```cpp
struct EntityRenderInfo {
    uint32_t meshId;
    uint32_t materialId;
    uint32_t renderMeshArrayId;
    uint16_t submesh;
    uint16_t filterIndex;
    uint8_t  lodIndex;
    uint8_t  flags;          // static/dynamic, visible, depthSorted, ...
    uint32_t propertyLayoutId;
};

struct RenderWorld {
    // 按 slot 索引
    std::vector<Mat4> world;             // 64B
    std::vector<Mat4> prevWorld;         // 64B；缺失组件时回退 world
    std::vector<AABB> worldBounds;       // 32B
    std::vector<EntityRenderInfo> info;  // 24B
    std::vector<entt::entity> entities;  // 反查
    std::vector<BatchId> slotToBatch;
    std::vector<uint32_t> slotInBatch;
    std::vector<uint32_t> freeSlots;

    bool setBatch(uint32_t slot, BatchId batch, uint32_t indexInBatch);
    BatchId batchId(uint32_t slot) const;
    uint32_t slotInBatch(uint32_t slot) const;

    // 按 batch 索引
    std::vector<BatchMeta> batches;
    std::vector<AABB> batchBounds;
};
```

- `worldBounds` 由 bounds 系统写入；`batchBounds` 由提取/结构变化时聚合。
- `slotToBatch`/`slotInBatch` 用于绘制和上传定位；`EcsBatchBuilder` 在 batch 分配后写入，`remove`/slot 复用时自动清空。`EcsBatchDrawSource` 消费 BatchTable 的 GPU range。
- `remove` 在清空映射前把 `{batch, slotInBatch, renderSlot}` 记入 `retiredBatchSlots`；`EcsBatchBuilder::update` 消费它并释放旧 batch slot，因此 extraction 先移除 slot 也不会漏掉 GPU range。
- 当前所有 render slot 都保留 `prevWorld`（GPU stride 128B）；后续可按静态 batch 过滤 MV 以节省带宽和 draw。

### 3.3 slot 生命周期

```text
create entity -> allocate slot (free-list or append)
set components -> bind slot (batch key)
structural change (mesh/material/filter/LOD) -> move slot to new batch
destroy entity -> free slot, mark batch dirty
```

关键规则：

- slot 分配后地址稳定；`RenderWorld` 数组扩容时用索引，不保存指针。
- batch 迁移必须在本帧 extraction 内完成；迁移后旧 range 标脏。
- 大批量生成（1M）使用预分配 + `reserve`；避免逐个 `push_back` 触发多次扩容。

## 4. 脏标记（Dirty Tracking）

### 4.1 为什么需要

Entities Graphics 用 `LastSystemVersion + DidChange/DidOrderChange` 检测脏 chunk（`$EG/.../EntitiesGraphicsChunkUpdate.cs:79-153`）。entt 没有自动版本；C++ 侧所有写入都由本项目系统控制，因此显式标脏更简单、更便宜。

### 4.2 标记（M2 已实现）

```cpp
enum class DirtyFlags : uint8_t {
    None = 0,
    Transform = 1u << 0,
    Bounds = 1u << 1,
    Property = 1u << 2,
    Structural = 1u << 3,
    All = Transform | Bounds | Property | Structural,
};

class DirtyTracker {
public:
    void mark(uint32_t slot, DirtyFlags flags);
    void markEntity(entt::entity, const RenderWorld&, DirtyFlags flags);
    void markAdded(entt::entity);
    void markRemoved(entt::entity);
    std::span<const DirtyRange> ranges(DirtyFlags kind) const;
    void consume(DirtyFlags flags);
};
```

- `DirtyTracker` 按 slot 存位标记；`ranges` 把连续 slot 合并为 `{firstSlot, count}`。
- `DirtyObserver` 注册 entt `on_construct/on_update/on_destroy`：`LocalToWorld` → Transform/Bounds/Property；bounds → Bounds；LOD/filter/MaterialMeshInfo → Property/Structural；added/removed 队列去重。
- entt 不会在普通字段赋值时触发 `on_update`；写入后必须 `registry.patch<T>(entity)`，或直接 `tracker.markEntity(...)`。
- 批量生成/加载时直接 `markAdded`，避免逐实体函数调用。

### 4.3 消费

`extractDirty` 每帧：

1. 处理 removed：释放 `RenderWorld` slot，并清掉 tracker 中对应 slot 的标记。
2. 处理 added：分配 slot、写完整 SoA，并标记 `All` 供上传端消费。
3. 对 dirty slot 读组件并刷新 `RenderWorld`；不再全量遍历 1M 实体。
4. 可选 stale 扫描（默认关闭）；正常情况下移除必须走 removed 队列。
5. `DirtyTracker::consume` 由上传/批处理端在处理完 ranges 后调用；`extractDirty` 只压缩空 slot，不擅自清标记。

### 4.4 静态优化

- `StaticTag` 实体：首次 `extractAll` 后改用 `extractDirty`；没有标记时静态实体零遍历。
- `FrozenRenderSceneTag`：`freezeStaticRenderScene` 给带 `StaticTag` 的可渲染实体加 tag，补建初始 `WorldRenderBounds`，并把 filter 改为 `MotionVectorGenerationMode::Camera`；`freezeStaticLODObjects` 移除静态实体的 `MeshLODComponent`/`MeshLODGroupComponent`/`LODGroupWorldReferencePoint`，对齐 EG `FreezeStaticLODObjects.cs`。`importInstanceGroup` 对 `group.isStatic` 也在导入时强制 Camera。
- 冻结后 bounds/LOD/motion 系统排除 `FrozenRenderSceneTag` 与对应 `DontUpdate*` tag；`RenderEntityFlag::Frozen` 让逐实例 draw source 清除 MotionVectors。运行时才冻结时，需重新 `extractAll` 刷新 `RenderWorld` 的 frozen flag。
- 1M 场景中静态实体应占绝大多数；动态实体只做必要的每帧提取。

## 5. 与 Entities Graphics 的组件映射

| EG 组件 | 本项目 | 备注 |
|---|---|---|
| `LocalToWorld` | `LocalToWorld` | 相同语义 |
| `WorldToLocal_Tag` | `WorldToLocal` | 按需生成 |
| `RenderBounds` / `WorldRenderBounds` | 同名 | 同上 |
| `ChunkWorldRenderBounds` | `BatchMeta.bounds` | batch 级聚合 |
| `MaterialMeshInfo` | 同名 | 静态索引/运行时句柄 |
| `RenderMeshArray` | `RenderMeshArray` 资产页 | 共享资产 |
| `RenderFilterSettings` | 同名 + `BatchFilterSettings` | `BatchTable::internFilter` 去重；`BatchKey.filterIndex` |
| `EntitiesGraphicsChunkInfo` | `BatchMeta` + `EntityRenderInfo` | 无 chunk 概念 |
| `MeshLODGroupComponent/MeshLODComponent` | 同名 | 单层 LOD |
| `RootLODRange/LODRange/...` | 同名 | 系统生成 |
| `DeformedMeshIndex/SkinMatrixBufferIndex/BlendWeightBufferIndex` | 同名 | 变形 |
| `LightMaps` | `LightmapIndex/LightmapST` + 资产 | 纹理数组 |
| `BuiltinMaterialPropertyUnity_SHCoefficients` | `SHCoefficients` | 探针 |
| `FrozenRenderSceneTag` | 同名 | 静态优化 |
| `DisableRendering` | 同名 | 跳过 |
| `DepthSorted_Tag` | 同名 | 透明排序 |
| `PerInstanceCullingTag` | 同名 | 剔除策略 |

## 6. 运行时 API（给用户系统）

### 6.1 添加渲染组件

```cpp
namespace hbg::ecs {
struct RenderMeshDescription {
    RenderFilterSettings filter;
    LightProbeUsage lightProbeUsage = LightProbeUsage::Off;
};

void addRenderComponents(World&, entt::entity,
                         const RenderMeshDescription&,
                         RenderMeshArrayHandle,
                         MaterialMeshInfo);
}
```

对应 `$EG/Unity.Entities.Graphics/RenderMeshUtility.cs:209-241`。
要求：一次性添加组件集合（参考 `RenderMeshUtility.cs:136-184`），避免多次结构变更；批量创建时使用 `registry.create(count)` + 批量 `emplace`。

### 6.2 属性注册

```cpp
template <typename T>
void registerMaterialProperty(std::string_view name, uint16_t gpuSize);
```

对应 `EntitiesGraphicsSystem.cs:1037-1115`。
约束：

- 一个类型只能绑定一个属性名；多个类型可绑定同一属性名（后续覆盖）。
- `gpuSize` 与 CPU size 可不同（如矩阵 3x4/4x4）。
- 注册在 M5 完成；未注册的属性组件不参与 GPU 数据。

### 6.3 变换/属性写入 helper

```cpp
void setLocalToWorld(World&, entt::entity, const Mat4&);
void setMaterialProperty(World&, entt::entity, const BaseColor&);
```

必须内部标脏；禁止直接 `registry.get<LocalToWorld>(e).value = ...` 后在渲染层“猜”是否变化。

## 7. 测试

- `tests/unit/test_render_world.cpp`：slot 分配/回收/迁移；1M 预分配；无重复/泄漏。
- `tests/ecs_render/test_dirty_tracker.cpp`：按 kind 区间合并、consume/clear、added/removed 去重、observer + 增量 extraction。
- `tests/unit/test_component_sizes.cpp`：POD 大小/对齐；避免隐式填充。
- `tests/unit/test_render_mesh_utility.cpp`：组件集合与 EG 最小集一致。

## 8. 验收

- 1M 实体创建/销毁无 slot 泄漏；`RenderWorld` 总内存符合预算。
- 静态 1M 场景，每帧 extraction 只处理动态子集；静态实体零拷贝。
- 材质/网格变化后，旧 batch range 被正确回收，新 batch 正确绑定。
- 结构性变更后一帧内可见结果正确（截图/单元测试）。










