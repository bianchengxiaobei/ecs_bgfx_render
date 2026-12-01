# 05 剔除、LOD 与绘制命令

## 1. 视图与 CullingView

每帧要为多个 view 生成可见列表：

| View 类型 | 来源 | 说明 |
|---|---|---|
| Camera | 主相机 | 视锥 + LOD |
| Light（Cascade） | 主方向光级联 | 视锥 + 接收者平面/球测试 |
| Light（Punctual） | point/spot | 每个 face/spot 一个 view |
| Probe | 反射探针（T2） | 可选 |
| Picking | 拾取 pass | include/exclude（T2 已接 slot 级） |
| SelectionOutline | 选中轮廓 | T2 |

```cpp
enum class CullingViewType { Camera, Light, Probe, Picking, SelectionOutline };

struct CullingSplit {
    float nearPlane;
    float farPlane;
    std::span<Plane> cullingPlanes;
    std::span<Plane> receiverPlanes;
    float3 sphereCenter;
    float sphereRadius;
    uint8_t mask;
};

struct CullingView {
    CullingViewType type;
    Mat4 view;
    Mat4 proj;
    std::span<Plane> cullingPlanes;
    std::span<CullingSplit> splits;
    bool isOrtho;
    uint32_t cullingLayerMask;
};
```

参考：`$EG/Unity.Entities.Graphics/EntitiesGraphicsCulling.cs:267-514`（`CullingSplits`、`ReceiverSphereCuller`）、`BatchCullingContext` 的字段使用（`EntitiesGraphicsSystem.cs:1470-1490`）。

实现：`src/ecs_render/culling_views.*` 提供 `makeCullingView` / `makeCullingViewFromPlanes` 和 `cullViews`。后者对主相机、方向光 cascade、point/spot face、probe cube face 共用同一份 `RenderWorld`/`BatchTable`，由单个 `CullingPipeline` 复用 LOD 状态并输出每 view 独立的 `ViewVisibility`；对应 EG 每个 `BatchCullingContext` 独立剔除、但 LOD 选择按相机维护的语义。`--multi-view` smoke 验证 1 主相机 + 4 cascade + 6 point face + 6 probe face 共 17 个 view，且不改变主视图截图。

## 2. LOD 选择

### 2.1 LODParams

```cpp
struct LODParams {
    float distanceScale;
    float3 cameraPos;
    bool isOrtho;
    float orthoSize;
};
```

计算：

- 透视：`distanceScale = 2 * tan(fov * 0.5) / lodBias`
- 正交：`distanceScale = 2 * orthoSize / lodBias`
- 参考：`$EG/Unity.Entities.Graphics/LODGroupExtensions.cs:66-129`。

### 2.2 选择算法

对每个 batch（或 chunk/批次）：

1. 若 batch 无 LOD 数据：所有实例的 LOD 位图置 1（参考 `EntitiesGraphicsCulling.cs:122-137`）。
2. 否则：
   - 相机未移动超过 grace 且 distanceScale 未变且 forceLowLOD 未变：复用上一帧的 LOD 位图。
   - 否则逐实例计算 root/instance 距离，设置 64-bit mask；同时计算 grace 距离。
3. `forceLowLOD`：远程/强制低 LOD 时只用最低级。
4. LOD 位图保存在 `Visibility`/`LodMask` 中，供剔除和绘制使用。

数据结构：

```cpp
struct LodMask {
    uint64_t enabled[2]; // 最多 128 个实例/批
};

struct BatchCullingState {
    LodMask lodEnabled;
    uint16_t movementGraceFixed16;
    uint8_t forceLowLODPrevious;
};
```

参考：`EntitiesGraphicsCulling.cs:63-234`。注意：

- EG 用 `Fixed16CamDistance` 把相机移动量量化；本项目用同样的 16.16 定点或 float + epsilon，保证 grace 判断稳定。
- grace 距离是所有实例到 LOD 边界的最近距离；相机移动小于它时 LOD 不会变化。

### 2.3 LOD 组件/更新

- `MeshLODGroupComponent` / `MeshLODComponent` / `RootLODRange` / `LODRange` / 参考点，参考 `$EG/Unity.Entities.Graphics/MeshLODComponent.cs`、`LODRequirementsUpdateSystem.cs:16-102, 184-410`。
- `LODRequirementsUpdateSystem` 等价系统在结构性变更后计算：
  - root/instance 的 min/max 距离；
  - 世界参考点；
  - LODGroup 的世界参考点。
- 第一年只支持单层 LOD（EG 也不支持 deep HLOD，会抛 `NotImplementedException`，`LODRequirementsUpdateSystem.cs:193-198`）。

## 3. 剔除

### 3.1 平面包

```cpp
struct PlanePacket4 {
    float4 nx, ny, nz, d;   // 4 个平面的 SOA
};

enum class IntersectResult { Out, Partial, In };

IntersectResult intersect2(std::span<PlanePacket4>, const AABB&);
IntersectResult intersect2NoPartial(std::span<PlanePacket4>, const AABB&);
```

- 移植 `$EG/Unity.Entities.Graphics/FrustumPlanes.cs:101-238`。
- 用 AVX2：一次 4 个平面；AABB 中心/半径或 min/max 测试。
- `intersect2` 返回 Partial/In/Out；`intersect2NoPartial` 只返回 In/Out（用于实例级快速测试）。
- 平面构建：`BuildSOAPlanePackets` 等价；阴影接收者平面来自 light 的 culling context。

### 3.2 两级剔除

```text
for each batch (parallel):
    if batch.bounds out -> skip
    if batch fully in -> visible = lodMask
    else -> per-instance test (only lodMask bits)
```

- 参考 `EntitiesGraphicsCulling.cs:707-784`（chunk 级 + 实例级）。
- batch 级 AABB 由 `RenderWorld` 聚合；每帧或结构性变更时更新。
- 实例级测试只对 `Partial` 的 batch；使用 `FrustumPlanes.Intersect2NoPartial`。
- 输出位图：`uint64 visible[2]`，最多 128 实例/批；更大 batch 拆成多个 128 的块或使用动态位图。

### 3.3 多 split（阴影）

- 对每个 split：先做 batch 级测试，再对 Partial 做实例级测试；同时维护 `splitMasks[entity]`。
- 参考 `EntitiesGraphicsCulling.cs:786-925`。
- 接收者平面：只对 shadow view 生效；backfacing receiver planes 与 split planes 组合成 combined packets。
- 接收者球：`CullingView` 提供 light 三轴，`CullingSplit` 提供 sphere center/radius/cascadeBlendCullingFactor；`CullingSplits::receiverSphereMask()` 做 light-space 圆相交 + behind 测试，并用 core capsule 提前终止更高 cascade。当前由 `--multi-view` 填方向光 sphere，实际 shadow pass 仍走 per-request `DrawList`。

### 3.4 输出

```cpp
struct ChunkVisibility {
    uint64_t visibleEntities[2];
    uint8_t splitMasks[128];
};

struct ViewVisibility {
    // 按 batch 索引
    std::vector<BatchVisibility> batches;
};

struct BatchVisibility {
    uint64_t visible[2];      // 128 实例/块
    uint8_t splitMask[128];
    uint32_t visibleCount;
};
```

- 可见列表只保留位图 + batch 索引；绘制时展开为实例索引（参考 EG 的 `ExpandVisibleInstancesJob`，`DrawCommandGeneration.cs:1578-1740`）。
- 所有 pass 共享同一 view 的可见位图；pass 通过 `RenderFilterSettings`/pass mask 过滤。

## 4. 排序与 DrawCommand

### 4.1 DrawCommandSettings

```cpp
struct DrawCommandSettings {
    uint16_t filterIndex;
    uint32_t flags;
    uint32_t materialId;   // BatchMaterialID 等价
    uint32_t meshId;       // BatchMeshID 等价
    uint16_t splitMask;
    uint16_t submesh;
    uint32_t batchId;
};
```

参考 `$EG/Unity.Entities.Graphics/DrawCommandGeneration.cs:24-117`：

- 打包为 `uint4` 比较/哈希，减少分支。
- `HasSortingPosition` 用于透明排序。
- 排序键 = (stateKey, batchId) 等；透明再加距离。

### 4.2 Bins

```cpp
struct DrawCommandBin {
    uint32_t instanceCount;
    uint32_t instanceOffset;
    uint32_t drawCommandOffset;
    int32_t positionOffset; // -1 = 无排序位置
};
```

- 一个 bin 对应一批 (filter/material/mesh/submesh/flags)。
- 每 bin 最多 4096 实例/DrawCommand；超过拆成多个 command。
- 参考 `DrawCommandGeneration.cs:213-234`。

### 4.3 流程

```text
1. Emit：遍历 view 的可见位图 -> 每个 batch/instance -> bin（参考 :1011-1199）
2. BinCollector：并行收集 + 合并（:607-780）
3. Sort：64-bit key 基数排序（并行分片 + 归并，:1217-1389）
4. AllocateWorkItems：计算每个 bin 的实例/命令数（:1389-1537）
5. FlushWorkItems：写入 work item（:1481-1537）
6. AllocateInstances / AllocateDrawCommands：分配输出数组（:1493-1577）
7. ExpandVisibleInstances：展开可见实例索引（:1578-1740）
8. GenerateDrawCommands：生成 BatchDrawCommand 等价（:1741-1822）
9. GenerateDrawRanges：生成 BatchDrawRange 等价（:1823-1955）
```

C++ 实现建议：

- 使用 64-bit 排序键 + `std::sort`（先稳定正确），M4 再替换为并行基数排序；EG 的分片归并是参考。
- 输出数组预分配：可见数 × 1.1 + 固定余量；不足时扩容重跑该阶段。
- 每个 view 独立排序；透明排序键包含 `quantizedDistance`。

## 5. 与 hdrp-bgfx 的对接

### 5.1 DrawSource 接口

```cpp
namespace hbg::render {

struct InstanceRange {
    gfx::BufferHandle buffer;
    uint32_t startInstance;
    uint32_t instanceCount;
};

struct EcsDrawCommand {
    BatchKey key;
    uint32_t materialId;
    uint32_t meshId;
    uint16_t submesh;
    uint32_t indexOffset;
    uint32_t indexCount;
    uint32_t instanceStart; // 持久 buffer / 可见压缩 buffer
    uint32_t instanceCount;
    uint32_t flags;
    float sortingDistance;
};

class EcsDrawSource {
public:
    virtual ~EcsDrawSource() = default;
    virtual std::span<const EcsDrawCommand> commands(PassId pass, uint32_t viewIndex) const = 0;
    virtual InstanceRange instanceRange(const EcsDrawCommand&) const = 0;
};
}
```

- `ForwardRenderer::setDrawSource(EcsDrawSource*)`；有 source 时 pass 不再遍历 `RenderScene.objects`。
- 旧路径（`DrawList::build(scene, ...)`）保留，用于对照/非 ECS 场景。

### 5.2 全 pass 实例化

需要为以下 pass 增加 instanced 变体（当前只有 Forward/Shadow）：

| Pass | 当前 | 目标 |
|---|---|---|
| Forward | `ForwardInstanced`（仅 `!supportLightLayers`，`forward_renderer.cpp:4576`） | 属性布局 + 所有材质 |
| ForwardOnly/Unlit | 已实现 `ForwardUnlit`/`ForwardUnlitInstanced`（专用 `forward_unlit.fs`，复用 forward VS） | 保持并完善 filter/pass mask |
| Prepass | 逐 item（`:5232-5280`） | `PrepassInstanced` |
| GBuffer | 逐 item（`:5390-5453`） | `GBufferInstanced` |
| MotionVectors | 逐 item（`:5281-5389`） | `MotionVectorsInstanced`（prevWorld 属性） |
| Shadow | `ShadowInstanced`（`:4470-4511`） | 保持，扩展属性布局 |
| Transparent | 逐 item（`:5546-5561`） | 保持逐 item 排序；可选按 batch 实例化 |
| Wireframe/Debug | 逐 item | 保持 |

要求：

- pass 选择要感知 material 的 `ShaderPassMask`（`shader_pass.cpp:39-60`），不能所有 batch 都用 `ForwardInstanced`。
- 每个 instanced pass 有对应 VS 变体 + instance layout；材质/纹理绑定仍在 CPU per batch。
- `supportLightLayers` 时不能因为 per-object uniform 而禁用实例化；把 light layer 放入实例属性/批次 key（第一年可先按 layer 分批，保证实例化）。

### 5.3 可见实例的两种模式

**模式 A（默认，简单）**：CPU 展开可见实例到 per-view 的紧凑实例数组，上传到持久/临时 buffer，然后 `setInstanceDataBuffer(buffer, 0, count)`。

- 优点：实现简单，兼容现有 draw path。
- 缺点：每帧 CPU 拷贝 + 上传（100k × 64–256B = 6–25MB）。
- 适用：M4–M6，可见数 ≤100k。

**模式 B（大规模/多 view）**：持久实例 buffer 保留完整数据；compute compaction 把可见实例复制到 per-view 紧凑 buffer，并生成 indirect args；`submitIndirect` 绘制。

- 参考：`$HBG/src/render/passes/forward_renderer.cpp:1941-2000, 4513-4571`、`shaders/passes/shadow_cull.cs.sc:85`。
- 优点：CPU 不拷贝；多 view/多级联时扩展性好。
- 缺点：compute/indirect 复杂度；需要 `BGFX_CAPS_DRAW_INDIRECT` 支持与回退。
- 适用：M7+ 或可见数/多 view 压力大时。

第一年至少完成模式 A；模式 B 作为 M10/M11 的性能优化，不阻塞功能。

M11 多视图 CPU 收口：`ViewVisibility` 在 `CullingSplits::splitCount()==1` 时不再分配/清零/逐实例写 `splitMasks`，只保存 `BatchVisibility::uniformSplitMask`；`ViewVisibility::splitMask()` 和 `generateDrawCommands` 通过同一访问器读取。这样每个 cascade/point face/probe face view 只产出可见位图 + 一个 uniform mask，多 split 的主相机合成 view 仍写 per-instance mask。对应 EG `FrustumCull` 对非 light view 只写 `VisibleEntities`，`FrustumCullWithReceiverAndSphereCulling` 才写 `SplitMasks`。smoke `--multi-view-bench` 输出 `cull_ms/command_ms/draw_commands/ranges`；模式 B 的 GPU compaction/indirect 仍由 `EcsBatchDrawSource` 主视图执行。

## 6. 透明、深度排序与 pass 过滤

- 透明材质：按 `DrawItem.sortKey`（layer/queue/priority/order/distance）排序；参考 `$HBG/src/render/culling/sort_key.*`。
- 每个 `RenderFilterSettings` 生成 `BatchFilterSettings`（layer/renderingLayerMask/shadow/receive/motion/staticShadow）：
  - 参考 `$EG/.../EntitiesGraphicsSystem.cs:1176-1188`。
  - pass 过滤：shadow pass 只看 `ShadowCastingMode != Off` + `ShaderPassMask & ShadowCaster`；prepass/GBuffer 只看对应 pass mask。
- 第一年透明保持逐 item 绘制（数量通常较小）；如果透明实例数大，再按 batch 实例化 + per-instance depth key。

## 7. 统计与调试

- 每帧统计：view 数、batch 数、chunk/批 AABB 测试数、实例测试数、可见数、DrawCommand 数、DrawRange 数、排序耗时。
- 参考 EG `EntitiesGraphicsStats`（`EntitiesGraphicsStats.cs:7-236`）与 hdrp-bgfx `FrameDiagnostics`（`forward_renderer.h:41-118`）。
- Debug 视图：可见 batch/实例、LOD 级别、split mask、剔除结果。

## 8. 验收

- 1M 总量 + 4 级联 + 主相机：剔除正确（与参考暴力测试一致）；CPU 预算达标。
- LOD 切换在 grace 距离内不抖动；force low LOD 正确。
- DrawCommand 数量与 EG 同规模场景同量级；单 command ≤4096 实例，单 range ≤512 command。
- 全 pass 实例化后，prepass/GBuffer/MV/Shadow 的 draw call 数从 O(对象) 降到 O(batch)。
- 透明排序与 hdrp-bgfx 原路径一致；背景/不透明无排序错误。
- 单元/黄金测试覆盖：视锥、LOD、split、排序、命令生成、pass 过滤。
