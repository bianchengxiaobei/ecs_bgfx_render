# 02 目标架构

## 1. 总体结构

```text
┌──────────────────────────────────────────────────────────────────┐
│ app (hbg_ecs_app)                                                │
│  CLI / Window / DebugUI / Application::frame                     │
└───────────────┬──────────────────────────────────────────────────┘
                │ 每帧
┌───────────────▼──────────────────────────────────────────────────┐
│ ecs (hbg_ecs)                                                    │
│  entt::registry + 组件 + 系统（变换/bounds/LOD/蒙皮/探针/...）    │
└───────────────┬──────────────────────────────────────────────────┘
                │ RenderExtraction（脏增量）
┌───────────────▼──────────────────────────────────────────────────┐
│ ecs_render (hbg_ecs_render)                                      │
│  RenderWorld（SoA） / BatchTable / GpuAllocator / Upload          │
│  Culling / LOD / Visibility / DrawCommand / IndirectArgs          │
└───────────────┬──────────────────────────────────────────────────┘
                │ EcsDrawSource（可见批次/实例）
┌───────────────▼──────────────────────────────────────────────────┐
│ renderer（hdrp-bgfx fork）                                        │
│  ForwardRenderer / RenderGraph / Shadow / LightList / Post        │
└───────────────┬──────────────────────────────────────────────────┘
                │ bgfx encoder
┌───────────────▼──────────────────────────────────────────────────┐
│ bgfx（D3D11 / Vulkan）                                            │
└──────────────────────────────────────────────────────────────────┘
```

辅助模块：

- `ecs_asset`：glTF + sidecar → 资产表 + entt 实体；1M 实例二进制。
- `ecs_deform`：GPU 蒙皮/BlendShape 的 buffer + compute + 绘制接口。
- `ecs_occlusion`：Hi-Z 遮挡。
- `ecs_lighting`：Lightmap / SH 探针。
- `ecs_debug`：Stats、Picking、Inspector、Debug 视图。
- `renderer`：hdrp-bgfx fork；只保留本项目需要的渲染器代码，改动集中、可回归。

## 2. 项目目录（M0 创建）

```text
ecs-graphics/
  CMakeLists.txt
  CMakePresets.json
  cmake/
    Dependencies.cmake          # bgfx/glfw/cgltf/json/doctest/entt
  renderer/                     # hdrp-bgfx fork（基线 + 本项目改动）
  src/
    core/
      log.h/.cpp
      math.h                    # Mat4/Vec3/AABB/Plane 等
      profiler.h/.cpp
      thread_allocator.h/.cpp   # 线程本地 Rewindable allocator
    ecs/
      world.h/.cpp              # entt::registry 封装、系统调度
      components.h              # 所有 ECS 组件（POD）
      tags.h
      systems/
        transform.cpp
        bounds.cpp
        motion.cpp
        lod.cpp
        frozen.cpp
        probe.cpp
        deformation_push.cpp
        extraction.cpp          # ECS -> RenderWorld
    ecs_asset/
      asset_registry.h/.cpp     # mesh/material/texture/RenderMeshArray
      scene_importer.h/.cpp     # glTF + sidecar -> entities/assets
      sidecar.h/.cpp            # schema 解析
      instance_blob.h/.cpp      # 1M 实例二进制
      render_mesh_array.h/.cpp
    ecs_render/
      render_world.h/.cpp       # SoA 打包、stable slot
      batch_key.h
      batch_table.h/.cpp
      graphics_archetype.h/.cpp
      gpu_allocator.h/.cpp      # HeapAllocator 移植
      instance_store.h/.cpp     # 持久实例 buffer
      upload.h/.cpp             # 脏上传
      dirty_tracker.h/.cpp
      culling_splits.h/.cpp
      frustum_planes.h/.cpp     # AVX2
      lod.h/.cpp
      visibility.h
      culling.h/.cpp
      culling_views.h/.cpp     # camera/cascade/punctual/probe 多 view
      sort.h/.cpp               # 基数排序
      draw_command.h/.cpp
      material_properties.h/.cpp
      stats.h/.cpp
      frame.h/.cpp              # 每帧调度
    ecs_deform/
      skinning.h/.cpp
      blendshape.h/.cpp
      buffers.h/.cpp
    ecs_occlusion/
      hi_z.h/.cpp
    ecs_lighting/
      lightmap.h/.cpp
      probes.h/.cpp
    ecs_debug/
      picking.h/.cpp
      inspector.h/.cpp
      debug_ui.cpp
    app/
      main.cpp
      application.h/.cpp
      cli.h/.cpp
  shaders/                      # renderer/shaders 的 fork + 新 shader
  tests/
    unit/
    golden/
    perf/
  docs/
```

## 3. 帧序

每帧顺序（主线程 + Job）：

```text
1. Application::beginFrame
   - 输入、窗口、DebugUI 设置

2. ECS 逻辑系统（可在 Job 中）
   - 用户系统写 LocalToWorld / MaterialProperty / SkinMatrix / BlendWeight
   - 系统写数据时必须调用 MarkTransformDirty / MarkPropertyDirty（见 03）

3. Bounds / LOD 参考点 / prevWorld / probe 更新
   - RenderBoundsUpdateSystem 等价
   - LODRequirementsUpdateSystem 等价
   - MatrixPreviousSystem 等价

4. RenderExtraction（ecs_render）
   - 消费 dirty：entity/batch/slot/矩阵/属性
   - 处理结构性变化：新增/删除/批次迁移
   - 更新 RenderWorld SoA

5. BatchTable 维护
   - 新 batch：分配 GPU 内存、属性流、初始上传
   - 空 batch：回收
   - buffer 增长/替换

6. 每帧上传
   - 汇总脏区间 -> staging -> bgfx::update（持久 buffer）
   - 或 compute compaction 结果（可选）

7. 每个 view 剔除（可并行）
   - 主相机 + 每个 shadow cascade/spot/point face + probe（按需）
   - LOD 选择、视锥/接收者/球测试
   - 输出可见列表/位图

8. DrawCommand 构建
   - 可见列表 -> bin -> 基数排序 -> DrawCommand/DrawRange
   - 透明单独按深度排序

9. 实例准备
   - CPU：把可见实例数据压实到 per-view/per-batch 连续区间（或直接用持久 slot + 范围）
   - 可选：GPU compute compaction + indirect args（大规模/多 view 时）

10. ForwardRenderer::render
    - 复用 hdrp-bgfx 的 RenderGraph/pass/shadow/lightlist/post
    - 每个 pass 读取 ECS DrawCommand，按 batch 绑定材质，提交实例化/间接绘制

11. bgfx::frame
```

**硬性顺序约束（对齐 Entities Graphics 的 Presentation 语义）**：

- 所有结构性变更（新增/删除实体、增删属性、批次迁移）必须在本帧渲染数据构建前完成。
- 渲染数据构建之后不允许再修改 ECS 数据；否则下一帧 culling 与 GPU 数据不一致。
- 用户系统如果需要“帧末结构变更”，延迟到下一帧开头（对应 EG 的 `StructuralChangePresentationSystemGroup`）。

## 4. 线程模型

- **Job 系统**：使用 enkiTS 或 taskflow（M1 决定，默认 enkiTS，轻量、易集成）。
- **并行范围**：
  - RenderExtraction：按 batch/slot 分片。
  - 剔除：按 batch/chunk 分片；每个线程本地可见列表，最后合并。
  - 排序：并行分片 + 归并（参考 EG `DrawBinSort`）。
  - 属性打包/上传区间：按 batch 分片。
  - 蒙皮/BlendShape：compute dispatch（GPU），CPU 只做 buffer 管理。
- **bgfx 约束**：
  - bgfx 渲染线程已开启（`BGFX_CONFIG_MULTITHREADED ON`）。
  - 所有 `Encoder` 调用集中在主/渲染线程；Job 只产出数据，不直接调用 bgfx。
  - `ResourceManager::updateBuffer`/`createBuffer`/`destroyBuffer` 的调用时机必须与帧边界一致；延迟销毁沿用 hdrp-bgfx 的 `deferDestroy`。
- **帧在飞**：持久实例 buffer 至少 3 帧在飞（D3D11/Vulkan，参考 `SparseUploader.NumFramesInFlight` 608-653）。上传缓冲使用 ring 或复用池。
- **原子/合并**：每个线程本地可见列表；合并阶段单线程或按 batch 分段并行；避免全局原子竞争。

## 5. 内存模型

### 5.1 CPU

- entt registry：1M 实体 × 约 100–200B（组件 + sparse set 开销）。
- RenderWorld：
  - 1M × (world 64B + prevWorld 64B + bounds 32B + ids 16B) ≈ 176MB
  - 属性流：按材质变体，仅存需要的属性
- 可见列表/命令：只与可见数相关（100k 级），不随 1M 线性增长。
- 资产：mesh/material/texture 由 `ecs_asset` 持有。

### 5.2 GPU

- 实例数据：1M × 128B（当前 + 上一帧 world）= 128MB；加入逐实例属性后上限 256B，分块（64MB/块）。
- 材质属性流：与实例数据合并或独立 SoA buffer。
- 可见压实缓冲：per-view 最大可见数 × 实例 stride；可复用。
- 阴影/RT/后处理：复用 hdrp-bgfx 现有预算。

### 5.3 预算与告警

- 任一 buffer 超过 1GiB 记录错误并尝试分块；不允许静默截断。
- 每帧统计 GPU/CPU 内存、上传字节、batch 数、可见数；DebugUI 展示。

## 6. 模块接口（计划中的头文件）

### 6.1 `ecs/world.h`

```cpp
namespace hbg::ecs {
class World {
public:
    entt::registry& registry();
    void update(float deltaSeconds);          // 调度系统
    void markTransformDirty(entt::entity e);
    void markPropertyDirty(entt::entity e, uint32_t propertyTypeId);
    void enqueueStructuralChange(StructuralChange change);
};
}
```

### 6.2 `ecs_render/render_world.h`

```cpp
namespace hbg::ecs_render {
struct RenderWorld {
    // SoA，按 stable slot 索引
    std::vector<Mat4> world;
    std::vector<Mat4> prevWorld;
    std::vector<AABB> worldBounds;
    std::vector<EntityRenderInfo> info;       // mesh/material/submesh/flags
    std::vector<BatchId> slotToBatch;
    std::vector<uint32_t> slotInBatch;

    bool setBatch(uint32_t slot, BatchId batch, uint32_t slotInBatch);
    void clearBatch(uint32_t slot);
    BatchId batchId(uint32_t slot) const;
    uint32_t slotInBatch(uint32_t slot) const;
    // ...
};

class RenderExtraction {
public:
    void extract(ecs::World&, RenderWorld&, DirtyTracker&);
};
}

void extractAll(entt::registry&, RenderWorld&, bool removeStale = true);
void extractDirty(entt::registry&, RenderWorld&, DirtyTracker&, bool removeStale = false);
```

### 6.2.1 `ecs_render/dirty_tracker.h`

```cpp
enum class DirtyFlags : uint8_t {
    None, Transform, Bounds, Property, Structural, All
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

class DirtyObserver {
public:
    DirtyObserver(entt::registry&, const RenderWorld&, DirtyTracker&);
};
```

- `DirtyObserver` 用 entt `on_construct/on_update/on_destroy` 把组件变化写入 tracker；added/removed 去重。
- 组件原地写入后调用 `registry.patch<T>(entity)` 才能触发 `on_update`；也可以直接调用 `markEntity`。
- `extractDirty` 先处理 removed/added，再只刷新 tracker 中的 slot；`ranges` 用于后续映射到 GPU batch offset。

### 6.3 `ecs_render/batch_table.h`

```cpp
struct BatchKey {
    uint32_t meshId;
    uint32_t materialId;
    uint16_t submesh;
    uint16_t filterIndex;
    uint8_t  lodIndex;
    uint32_t propertyLayoutId;
    uint32_t pipelineState;
    bool operator==(const BatchKey&) const = default;
};

struct RenderBatch {
    BatchKey key;
    uint32_t graphicsArchetypeId;
    uint64_t firstInstance;    // 逻辑 slot range
    uint32_t capacity;
    uint32_t liveCount;
    GpuAllocation gpuAllocation;
    uint32_t gpuStride;
    Bounds bounds;
    VisibilityList visible;    // per-view
};

class BatchAllocationPolicy {
public:
    virtual BatchGpuAllocation allocate(uint32_t graphicsArchetypeId, uint32_t capacity) = 0;
    virtual uint32_t maxEntitiesPerBatch(uint32_t graphicsArchetypeId) const noexcept = 0;
    virtual void release(GpuAllocation) = 0;
};

class InstanceStoreBatchAllocator final : public BatchAllocationPolicy {
public:
    InstanceStoreBatchAllocator(InstanceStore&, const GraphicsArchetypeRegistry&);
};
```

`BatchTable` 只依赖 `BatchAllocationPolicy`；`InstanceStoreBatchAllocator` 在 `ecs_gpu` 中把 batch 映射到持久 buffer。`RenderWorld::slotToBatch/slotInBatch` 保存 slot 到 batch 的映射。

### 6.4 `ecs_render/instance_store.h`

```cpp
class InstanceStore {
public:
    bool initialize(gfx::ResourceManager*, const gfx::VertexLayout&, InstanceStoreConfig = {});
    void shutdown();
    GpuAllocation allocate(uint64_t bytes, uint32_t alignment = 0);
    void release(GpuAllocation);
    bool ensureCapacity(uint64_t bytes);
    bool write(uint64_t offset, const void* data, uint64_t size);
    gfx::BufferHandle buffer() const;
    bgfx::BufferHandle nativeBuffer() const;
    uint32_t stride() const;
};
```

实例数据 buffer 固定 stride；当前 stride 必须是 16 的倍数且为 2 的幂。`InstanceStore` 只负责持久分配、shadow 和 GPU 写入。

### 6.4.1 `ecs_render/upload.h`

```cpp
class UploadQueue {
public:
    explicit UploadQueue(InstanceStore& store, uint32_t framesInFlight = 3);
    bool enqueue(uint64_t offset, const void* data, uint64_t size);
    bool flush();
    void endFrame();
    void reset();
    UploadStats stats() const;
};
```

`UploadQueue` 负责本帧 CPU staging、相邻区间合并、重叠拒绝与 in-flight ring；`flush` 最终走 `InstanceStore::write` → `bgfx::update`。

### 6.5 `ecs_render/culling.h`

```cpp
struct CullingView {
    CullingViewType type;
    Mat4 view;
    Mat4 proj;
    std::span<Plane> cullingPlanes;
    std::span<CullingSplit> splits;
    std::span<Plane> receiverPlanes;
    bool isOrtho;
};

class CullingPipeline {
public:
    void cull(const RenderWorld&, const BatchTable&, std::span<CullingView>, VisibilityOutput&);
};
```

当前落地为 `culling_views.h/.cpp` 的 `cullViews`：主相机、shadow cascade/punctual、probe 共用同一 `RenderWorld`/`BatchTable`，每个 view 输出独立 `ViewVisibility`；`CullingPipeline` 的 LOD 状态跨 view 复用。

### 6.6 `ecs_render/draw_source.h`（与 renderer 的接口）

```cpp
namespace hbg::render {
class EcsDrawSource {
public:
    virtual ~EcsDrawSource() = default;
    virtual std::span<const DrawItem> items() const = 0;
    virtual gfx::BufferHandle instanceBuffer() const = 0;
};
}
```

`DrawItem` 增加 `persistentInstances/firstInstance/instanceCount`；`DrawList::buildFromSource` 过滤、排序并分组。`ForwardRenderer` 增加 `setDrawSource(EcsDrawSource*)`，source 模式下不再遍历 `RenderScene.objects`；forward opaque、prepass、GBuffer/deferred、motion vectors、shadow caster 与逐实例透明已使用持久 range，`m_gbufferDrawList` 非空时启用 deferred，否则回退 forward。旧路径保留用于编辑器/对照场景。`EcsBatchDrawSource` 在 `ecs_draw` 库中把 opaque batch 转成带完整 pass mask 的 `DrawItem`，并把透明 batch 按 RenderWorld slot 展开为单实例 `DrawItem`。

`EcsBatchBuilder` 的帧序为：`extractDirty` 更新 `RenderWorld`，`builder.update(dirty)` 处理新增/迁移/脏 slot 并 flush 上传，`BatchTable::collectGarbage` 回收空批，最后 `EcsBatchDrawSource::rebuild` 刷新 batch 列表。移除 slot 在 `RenderWorld` 中记录到 `retiredBatchSlots`，builder 释放旧 batch slot 并写零矩阵，避免 batch `highWater` 中留下旧实例。

## 7. 与 hdrp-bgfx 的集成策略

**选择：fork hdrp-bgfx 到 `renderer/`，而不是打补丁或只做外挂适配层。**

原因：

- 需要修改 `ForwardRenderer` 的所有 pass（实例化/indirect/属性布局），外挂适配无法覆盖。
- 需要修改 shader/variant/IDL/材质系统。
- 单人开发，fork 比维护 patch 简单；保留 `docs/11-hdrp-bgfx-changes.md` 记录差异，便于上游同步。

约束：

- 所有改动集中在 `renderer/`；新逻辑优先放在 `src/ecs*`，renderer 只加“数据源 + instanced pass + 属性 fetch”接口。
- 每次 renderer 改动必须能通过 hdrp-bgfx 原有 `ctest` 和截图回归；旧 `RenderScene` 路径保持可用。
- hdrp-bgfx 的 `CMakeLists.txt` 目标拆分为库，供新 app 链接。

## 8. 失败/降级策略

- 无 compute shader / 无 Vulkan/D3D11：禁用项目，不尝试渲染。
- GPU 实例 buffer 分配失败：缩小 batch 或退回逐对象绘制（记录警告）。
- 属性超出 attribute 预算：走纹理 fallback；如果纹理也失败，禁用该 batch 并报错。
- 变形 compute 不可用：该实体退回 bind pose + 警告。
- 遮挡数据无效：跳过 Hi-Z，仅视锥剔除。
- 所有降级都要在 DebugUI/日志中可见。

## 9. 构建与运行（计划）

```powershell
cmake --preset vs2022
cmake --build --preset vs2022-relwithdebinfo
ctest --preset vs2022-debug
py -3 tools/idl_gen.py --check
```

应用名：`ecs_graphics.exe`（或 `hbg_ecs.exe`）。CLI 复用 hdrp-bgfx 的 `--backend/--scene/--render-test/--frames/--screenshot` 等，新增 `--ecs`、`--ecs-bench`、`--ecs-visible-target`。

## 10. 与 Entities Graphics 的语义对应

| Entities Graphics | 本项目 |
|---|---|
| World/SystemBase | `ecs::World` + 系统函数/调度 |
| Baker/SubScene | glTF + sidecar 导入器 |
| IComponentData | entt component（POD） |
| ISharedComponentData | 资产 ID/句柄 + 资产表 |
| Chunk component | `RenderBatch` / `RenderWorld` 元数据 |
| BRG batch | `RenderBatch` + `InstanceStore` range |
| SparseUploader | `ecs_render::Upload`（bgfx update / compute） |
| OnPerformCulling | `CullingPipeline`（每 view） |
| DrawCommandGeneration | `DrawCommandBuilder` + radix sort |
| Deformation systems | `ecs_deform` |
| Occlusion | `ecs_occlusion`（Hi-Z） |
| Stats/Editor | `ecs_debug` |
