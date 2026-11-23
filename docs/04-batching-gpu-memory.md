# 04 批处理与 GPU 内存

## 1. 批处理模型

### 1.1 BatchKey

```cpp
struct BatchKey {
    uint32_t meshId;
    uint32_t materialId;
    uint16_t submesh;
    uint16_t filterIndex;      // RenderFilterSettings 表索引
    uint8_t  lodIndex;         // 0..7；无 LOD 为 0
    uint32_t propertyLayoutId; // 由材质变体 + 属性集决定
    uint32_t pipelineState;    // pass/queue/深度排序等
    bool operator==(const BatchKey&) const = default;
};
```

对应 Entities Graphics 的 `BatchCreateInfo`（`$EG/Unity.Entities.Graphics/EntitiesGraphicsSystem.cs:107-136`）与 `GraphicsArchetype`（`GraphicsArchetype.cs:40-115`）。

与 EG 的差异：

- EG 用 `EntityArchetype` 去重 `GraphicsArchetype`；C++ 侧用 `propertyLayoutId`（属性类型集合 + GPU 大小）去重。
- EG 的 `BatchCreateInfo` 包含 chunk；本项目包含 batch 成员（slot 范围）。

### 1.2 BatchTable

```cpp
struct RenderBatch {
    BatchKey key;
    uint32_t graphicsArchetypeId;
    GpuAllocation instanceAllocation;   // 实例数据区
    uint32_t firstSlot;                 // 逻辑 slot 范围
    uint32_t capacity;                  // 最大实例数
    uint32_t liveCount;
    uint32_t version;
    AABB bounds;
    std::vector<uint32_t> slots;        // 可选：紧凑 slot 列表
};

class BatchTable {
public:
    RenderBatch* findOrCreate(const BatchKey&);
    void destroyEmpty();
    void grow(RenderBatch&, uint32_t newCapacity);
    void onSlotMoved(uint32_t slot, uint32_t oldBatch, uint32_t newBatch);
};
```

当前实现（M2/M3）：

- `batch_table.*`：按 `BatchKey` 分组，同 key 超过 `maxEntitiesPerBatch` 自动拆成多个 batch；batch 内 slot 用 free-list 复用；空 batch 经过 `emptyGraceFrames` 后 GC；逻辑 instance range 使用 best-fit 分配并在 GC 后合并复用。
- `batch_filter.h`：`BatchFilterSettings` 为 layer/renderingLayerMask/motionMode/shadowCastingMode/receiveShadows/staticShadowCaster/allDepthSorted 的 POD；`BatchTable::internFilter` 去重并为每个 batch key 提供稳定 `filterIndex`。
- `EcsBatchBuilder` 从 `RenderWorld::filterSettings()` 构造 filter 并在 dirty filter 变化时迁移 slot；`EcsBatchDrawSource` 与 reference `DrawList` 将 filter 字段写入 `DrawItem`，据此裁剪 ShadowCaster/MotionVectors pass mask。
- `graphics_archetype.*`：属性按 `nameId/typeId` 排序，`layoutId` 为稳定 FNV 哈希；`maxEntitiesPerBatch = (maxBytes - fixedBytes) / max(1, propertyBytes)`；`GraphicsArchetypeRegistry` 做布局去重。
- 当前 `RenderBatch::firstInstance` 是逻辑实例索引；下一阶段接入 `GpuAllocator/InstanceStore` 后映射为持久 buffer 的物理 offset。
- 与 EG 的差异：EG 以 chunk 为单位合批；本项目以 RenderWorld slot 为单位获取/释放 batch slot，后续由 extraction 写入 `slotToBatch/slotInBatch`。

容量规则：

- 单 batch 最大字节 = `min(16 MiB, 可用常量缓冲/SSBO 限制)`；对应 EG 的 `kMaxBytesPerBatchRawBuffer = 16 MiB`（`EntitiesGraphicsSystem.cs:1022`）。
- 单 DrawCommand 最多 4096 实例，单 DrawRange 最多 512 条 DrawCommand（`EntitiesGraphicsSystem.cs:97-102`）。
- 当 batch 超过容量：拆成多个 `RenderBatch`（相同 key，不同 allocation），或增长 allocation；默认拆分，避免单 buffer 过大。

### 1.3 GraphicsArchetype（属性布局）

```cpp
struct PropertyBinding {
    uint32_t nameId;       // Shader.PropertyToID 等价
    uint16_t gpuSize;      // 每实例 GPU 字节
    uint16_t cpuSize;      // ECS 侧字节
    uint32_t typeId;       // 组件类型
};

struct GraphicsArchetype {
    std::vector<PropertyBinding> properties; // 按 nameId 排序
    uint32_t maxEntitiesPerBatch;
    uint32_t propertyLayoutId;
};
```

- 属性按 `nameId` 排序，保证批次 key 稳定（对应 `ArchetypePropertyOverride` 排序，`GraphicsArchetype.cs:13-37, 187-192`）。
- `maxEntitiesPerBatch = (MaxBytesPerBatch - fixedBytes) / bytesPerEntity`（参考 `GraphicsArchetype.cs:57-72`）。
- 属性流布局：每个属性一段连续 SoA，用于 batch 容量/元数据；实例 attribute 布局见 §2。C++ 侧 `GraphicsArchetype::propertyStreams` 使用 `align16(gpuSize * numInstances)`，`InstancePropertyLayout` 负责固定 attribute 块的打包校验。当前 batch allocation = `capacity * instanceStride + propertyBytes`，属性流从 `propertyOffset` 开始。
- M5 的 HDRP 五属性（`_BaseColor`/`_EmissiveColor`/`_AlphaCutoff`/`_Metallic`/`_Smoothness`）打包成 **16B/实例**，写入实例 stride 的 `byte 64`（`i_data4`）；属性模式下 `InstanceStore` stride 仍为 256B。transform 上传带完整属性块，property-only 更新写 `instanceOffset + 64` 的 16B raw 区间，`InstanceStore::writeBytes` 按 stride RMW 后向 bgfx 提交整块 update。
- 该 16B 块占用原 prevWorld 起点，因此**属性 batch 不写 prevWorld，也不参与 MotionVectors pass**；非属性 batch 仍保留 `i_data4..7` 的 prevWorld。GBuffer/deferred 已接入 `GBufferPropertyInstanced`/`GBufferPropertyAlphaClipInstanced`（含 light-layer 变体）；属性 alpha clip 已接入 `PrepassPropertyInstanced` 与 `ShadowPropertyInstanced`。

## 2. 实例数据布局

### 2.1 bgfx 约束（必须先读）

- 图形阶段没有 storage buffer：`bgfx::setBuffer` 只用于 compute（`$HBG/src/gfx/encoder.cpp:241-268`）。
- 每实例最多 16 个 vec4 attribute：`BGFX_CONFIG_MAX_INSTANCE_DATA_COUNT = 16`（bgfx `config.h:604-606`）。
- transient instance buffer 每帧 6 MiB（`config.h:533-537`），1M 不可用。
- 结论：**实例数据走持久 vertex buffer（StorageVertex / DynamicVertex），通过 attribute 传给 shader；超出属性预算的部分走纹理 fallback。**

### 2.2 布局

```cpp
struct InstanceLayout {
    // 固定部分
    Vec4 world0, world1, world2, world3;      // 4 vec4 = 64B
    Vec4 prevWorld0..prevWorld3;              // 4 vec4 = 64B（当前所有 pass 共用）
    // 属性部分（最多 8 vec4 = 128B）
    Vec4 props[8];
};
```

总预算 256B/实例（16 vec4）。当前 M2/M3 非属性路径使用固定 128B 布局；M5 属性路径使用 256B stride、16B 属性块：

| Pass | 布局 | 说明 |
|---|---|---|
| Shadow | world (4 vec4) / world (4) + property words (1) | 非属性 batch 共用 128B layout；属性 batch 的 alpha-clip caster 读取 packed 属性块 |
| Prepass/GBuffer | world (4) / world (4) + property words (1) | 属性 batch 的 alpha-clip 走 property variant；GBuffer property 按 normal/mask/double 选择 8 个 compact variant |
| Forward/Deferred | world (4) + property words (1) | 属性模式 stride 256；`i_data4` 为 16B packed HDRP 属性块；normal/mask/double 材质使用 property variant |
| MotionVectors | world (4) + prevWorld (4) | 仅非属性 batch；属性 batch 已从 pass mask 清除 |
| Transparent | world (4) + property words (1) | 逐 item 透明；属性 batch 同样不参与 MV |

- 非属性 `InstanceStore` 使用 `i_data0..3` 当前 world、`i_data4..7` 上一帧 world；静态实体也写 prevWorld，保证 source motion pass 能产生相机运动矢量。
- 属性 shader 只声明 `i_data0..4`，避免触及本机 Vulkan 在更多 instance attribute 上的绑定问题；属性块必须用 `flat` varying 传入片元，避免插值破坏 packed bits。
- 16B 属性块编码（little-endian word）：
  - `word0`：`half(BaseColor.r) | half(BaseColor.g) << 16`；
  - `word1`：低 16 位 `half(BaseColor.b)`，byte 2 为 BaseColor alpha（UNORM8）；
  - `word2`：Emissive RGBE（RGB 8-bit + shared exponent 8-bit）；
  - `word3`：byte 0 metallic、byte 1 smoothness、byte 2 alpha cutoff（均 UNORM8）、byte 3 property mask。
- mask bit：0 BaseColor、1 Emissive、2 AlphaCutoff、3 Metallic、4 Smoothness。shader 按 mask 逐项覆盖，缺失项仍用材质 uniform。

- 属性 GBuffer 使用独立 property pass；非属性 GBuffer 仍使用 `forward_instanced.vs.sc` + `i_data0..3`。每个材质变体只打包它实际使用的属性（类似 EG 的 shader 声明属性集），避免浪费。
- `propertyLayoutId` 标识布局；shader 变体与布局一一对应。
- 属性超过 8 vec4 时：使用 `InstancePropertyTexture`（per-batch RGBA32F，width 2048，每实例 N texel，`i_data4.x` 为 slot，fragment `texelFetch`）作为 fallback；T2-01 Phase 1/2a/2b 支持 9–1,048,576 vec4（最大 16MiB layout，纹理 1,048,591 texels/instance，单页 512MiB），并按纹理高度限制 batch capacity；超过 16MiB layout/512MiB 页拒绝；单属性仍受 uint16 `gpuSize` 限制。纹理整块上传，stage 15 与 cookie 复用，fallback shader 关闭 cookie；forward fallback 暂用 variant 0。

### 2.3 属性布局生成

输入：材质变体的属性集（property name + gpu size）。
输出：

- `InstanceLayout` offsets；
- uniform block 中的 `propertyOffsets[16]`（或按 shader 变体硬编码）；
- 每实例 attribute 打包顺序（TEXCOORD31..16）。

参考：

- EG 用 `MetadataValue(NameID, gpuAddress | perInstanceBit)` 告诉 shader 每个属性的 GPU 地址（`EntitiesGraphicsSystem.cs:2139-2149`）。
- bgfx 没有 metadata；用“变体专用布局 + uniform offset”等价实现。差异必须在 `docs/14-risks-decisions.md` 记录。

## 3. GPU 分配器

### 3.1 移植 HeapAllocator

```cpp
class GpuAllocator {
public:
    explicit GpuAllocator(uint64_t size = 0, uint32_t minimumAlignment = 16);
    GpuAllocation allocate(uint64_t bytes, uint32_t alignment = 16);
    void release(GpuAllocation);
    bool resize(uint64_t newSize);
    void clear();
    uint64_t usedSpace() const;
    uint64_t freeSpace() const;
    uint64_t onePastHighestUsedAddress() const;
    bool validate() const;
};
```

- 直接移植 `$EG/Unity.Entities.Graphics/HeapAllocator.cs:71-686` 的 best-fit 算法：SizeBin、BlocksOfSize、free endpoint、coalescing。
- 对齐：16 字节（属性流）、256 字节（binding offset/常量缓冲对齐）。
- 与 EG 一致，`GpuAllocator` 管理 1GiB 虚拟地址空间；`InstanceStore` 的物理 buffer 初始 32MiB，按 `onePastHighestUsedAddress` 倍增到 1023MiB。
- 当前先使用单个物理 buffer；多 chunk 版本留到需要跨多个 1GiB 地址空间时再加入。

当前实现（M2）：

- `gpu_allocator.*` 已按 `HeapAllocator.cs` 移植：SizeBin、best-fit、free endpoints、左右 coalesce、`onePastHighestUsedAddress`、只增 `resize`、`clear`。
- `GpuAllocation` 为 `[begin, end)`，长度/空闲统计一致；`validate()` 用于测试内部 bins、blocks、endpoints、free list 不变量。
- 增加“release 区间与现有 free block 重叠则拒绝”的保护，避免 double release 破坏 heap；与 EG 的 debug assert 等价但生产路径也安全。
- 最小对齐在构造时归一化到 2 的幂；分配大小先按最小对齐向上取整，再做最佳适配。
- `InstanceStore` 已接入 `ResourceManager` 的持久 `StorageVertex` buffer；分配/释放、stride 对齐、物理增长与 CPU shadow 重传完成。

### 3.2 InstanceStore

```cpp
class InstanceStore {
public:
    bool initialize(gfx::ResourceManager*, const gfx::VertexLayout&, InstanceStoreConfig = {});
    void shutdown();

    GpuAllocation allocate(uint64_t bytes, uint32_t alignment = 0);
    void release(GpuAllocation);
    bool ensureCapacity(uint64_t requiredBytes);
    bool write(uint64_t offset, const void* data, uint64_t size);

    gfx::BufferHandle buffer() const;
    bgfx::BufferHandle nativeBuffer() const;
    uint32_t stride() const;
    uint32_t startVertex(GpuAllocation) const;
};
```

当前实现（M2）：

- 使用 `BufferType::StorageVertex`（DynamicVertex + vertex layout）；参考 `$HBG/src/gfx/buffer.cpp:176-183`。
- 需要 `bgfx::update` 写入的 buffer 不设置 `BGFX_BUFFER_COMPUTE_WRITE`（`buffer.cpp:227-230`）；当前默认 `StorageVertex` 的 compute-read flags 允许 CPU update，后续 compute 写入/压缩使用单独 buffer。
- 每个 `InstanceStore` 对应一个固定 stride 的 vertex layout。当前要求 stride 为 **16 的倍数且是 2 的幂**，因此布局按 64/128/256 字节填充；这与每实例最多 16 个 vec4 的预算一致。
- `allocate` 自动检查 `GpuAllocation.end`；超过物理容量时按 2 倍增长，默认从 32MiB 到 1023MiB 上限，虚拟 allocator 仍为 1GiB（参考 `EntitiesGraphicsSystem.cs:654-663, 838, 974-982, 2378-2414`）。
- 写入必须按 stride 对齐；`write` 确保 shadow 容量后调用 `ResourceManager::updateBuffer`（`bgfx::update`），并同步写入 CPU shadow。
- CPU shadow 用于物理 buffer 增长时重传旧内容；不在每帧全量上传。`cpuData()` 暴露 shadow 供测试和后续上传合并使用。
- `gpuBacked() == false` 时仍维护 allocator/shadow，便于无设备单元测试。

当前差异：

- EG 使用单个 1GiB allocator + `SparseUploader.ReplaceBuffer` 的 compute copy；本项目先用单物理 buffer + CPU shadow 重传，避免在 M2 引入额外 compute shader。增长只发生在加载期或首次出现高地址 batch 时。
- 多 chunk（`std::vector<BufferHandle> chunks`）尚未实现；当前单个物理 buffer 足够覆盖 1M × 64–256B 的 M2 数据。
- 尚未接入 `BatchTable` 和 draw 端；`RenderBatch::firstInstance` 仍是逻辑索引，后续由批分配结果映射到 `GpuAllocation.begin / stride`。

### 3.3 增长/替换

- 插入新 batch 前检查 `GpuAllocation.end` 是否超过物理容量；超过则按 2 倍增长，上限 1023MiB。
- 新 buffer 创建后，从 CPU shadow 重传已写入的前缀；然后销毁旧 buffer，并继续使用新的 `BufferHandle`。
- 替换后，旧 handle 失效；`EcsBatchDrawSource::instanceBuffer()` 每次取 `InstanceStore::buffer()`，draw 使用最新 handle，allocation offset 不变。
- 超过 1GiB 虚拟地址空间时返回分配失败；日志由上层统计/提示。

## 4. 上传

### 4.1 脏区间

```cpp
struct UploadRange {
    uint32_t chunk;
    uint32_t offset;
    uint32_t size;
    const void* data;
};
```

- `RenderExtraction` 产出：每个脏 slot 的实例数据（按 stride）写入本帧 CPU staging。
- 合并相邻 slot 的区间，减少 `bgfx::update` 调用。
- 静态实体首次上传后不再产生区间。

当前实现（M2）：

- `DirtyTracker` 维护 `Transform / Bounds / Property / Structural` 位标记，按 kind 合并连续 slot 为 `DirtyRange`，并用去重队列处理 added/removed。
- `DirtyObserver` 监听 entt `on_construct/on_update/on_destroy`；组件原地修改后必须 `registry.patch<T>()`，或显式 `markEntity`。
- `extractDirty` 只刷新脏 slot；`slot → batch GPU offset` 映射在 M2 的 batch 接入中补齐。
- 当前 ranges 是 slot 范围；接入 `BatchTable` 后按 batch 的 `firstInstance` 加上 `slotInBatch` 转为 buffer offset。

### 4.2 上传路径

| 路径 | 用途 | 实现 |
|---|---|---|
| CPU update | 少量脏数据、动态实体 | `bgfx::update(DynamicVertexBuffer, startVertex, memory)`（`buffer.cpp:237-247`） |
| Staging ring | 每帧多批/大块 | 3 帧在飞 ring；每帧记录命令，帧末提交 |
| Compute copy | buffer 增长/压缩结果 | `StorageVertex + COMPUTE_READ_WRITE` + compute shader（参考 shadow GPU path） |

约束：

- `bgfx::update` 必须在 `bgfx::frame()` 前调用；数据内存由 `bgfx::copy` 复制，调用后 CPU 可复用。
- 避免每帧对 1M 静态实例做全量 update；只上传脏区间。
- 动态实体若每帧变化，按 batch 聚合后上传；如果整批变化，直接整批 update。

### 4.3 帧在飞

- D3D11/Vulkan 至少 3 帧在飞（参考 `SparseUploader.NumFramesInFlight` 608-653）。
- 上传 ring 的缓冲区在 N 帧后才可复用；实现 `UploadRing`，记录每帧使用的 buffer。
- 不能用“每帧新建 buffer”的方式，否则驱动/分配器压力大。

### 4.4 当前实现（M2）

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

- `enqueue` 把数据复制到本帧 CPU staging；要求 `offset/size` 按 stride 对齐且落在物理 buffer 内。
- `flush` 按 offset 排序并拒绝重叠区间；相邻且源 staging 也连续的区间合并，再逐段调用 `InstanceStore::write` → `ResourceManager::updateBuffer` → `bgfx::update`。
- `flush` 成功后把 staging/ranges 移入 in-flight ring；`endFrame` 在 N 帧后回收，默认 N=3。
- `stats` 提供 pending/in-flight/uploaded 字节、实际 update 次数和单帧峰值。
- 当前 ring 主要保护 CPU staging 生命周期，并为后续 compute/staging buffer 路径保留结构；`bgfx::update` 本身会复制数据（`buffer.cpp:237-247`）。
- 参考：`$EG/.../SparseUploader.cs:698-816`、`GpuUploadOperation.cs:12-100`、`EntitiesGraphicsChunkUpdate.cs:109-149`、`EntitiesGraphicsSystem.cs:1882-1905`。
- 差异：尚未实现多线程 `ThreadedSparseUploader`、compute shader 上传和矩阵 3x4/逆矩阵转换；这些留给 M3/M5 的属性更新。

## 5. 批生命周期

### 5.1 创建

```text
new batch key
  -> GraphicsArchetype（属性布局）
  -> 计算 maxEntitiesPerBatch
  -> BatchAllocationPolicy.allocate(capacity)
  -> InstanceStore.allocate(capacity * stride)
  -> 初始化属性流/元数据
  -> 分配逻辑 slot 范围
  -> 初始上传
  -> 加入 BatchTable
```

参考 EG `AddNewBatch`（`EntitiesGraphicsSystem.cs:2151-2253`）：

- 每属性大小按 16 对齐；总 batch 字节累加。
- `bindOffset`/`bindWindowSize` 用于常量缓冲模式；SSBO 模式为 0。
- 每属性一个 `MetadataValue`（NameID + gpuAddress | perInstanceBit）。
- `ThreadedBatchContext.AddBatch(...)` 等价于本项目 `BatchTable` 注册 + draw 端绑定。

当前实现（M2）：

- `BatchTableConfig::allocationPolicy` 是可选的 `BatchAllocationPolicy`；为 `nullptr` 时只维护逻辑 range，测试/旧路径不受影响。
- `InstanceStoreBatchAllocator`（`ecs_gpu`）把 `graphicsArchetypeId + capacity` 转为 `capacity * InstanceStore::stride()` 字节的 GPU allocation；单批不超过 `kMaxBytesPerBatch`。
- `RenderBatch` 保存 `gpuAllocation` 和 `gpuStride`；`BatchTable::gpuInstanceIndex(BatchSlot)` 返回持久 buffer 中的实例索引。
- batch 创建失败（非法 archetype、stride 不兼容、分配失败）时 `acquire/findOrCreate` 返回无效 ID/空 slot。
- GC、`clear()` 和 `BatchTable` 析构都会通过 policy 释放 GPU range；policy/allocator 必须比 `BatchTable` 活得久。
- `RenderWorld::slotToBatch/slotInBatch` 已提供；`EcsBatchBuilder::rebuild` 初次写入全部映射，`EcsBatchBuilder::update(dirty)` 只处理脏 slot。
- `update` 对新增/迁移 slot 重新 `acquire`，对旧 slot 通过 `RenderWorld::retiredBatchSlots` 释放；transform 变化只上传对应 stride；`Bounds` 只重算受影响 batch 的 bounds，避免全表扫描。
- 移除/迁移留下的 batch slot 上传零矩阵（完整 stride）；`EcsBatchDrawSource` 对 partial/hole batch 用 `RenderWorld::slotsForBatch` 枚举有效实例，经逐实例裁剪后由 `EcsCompactInstances` compute shader 复制到 triple-buffered compact buffer；CPU 只上传 `ecs.compactionIndices`（count/stride header + source instance indices）。未启用 compact 的 fallback 路径仍按 `highWater` 绘制，空洞实例退化为零面积。
- 帧顺序：`extractDirty` → `builder.update`（内部 flush）→ `table.collectGarbage` → `EcsBatchDrawSource::rebuild` → culling/draw。builder 必须先 flush，避免 GC 释放仍有在飞 zero upload 的 batch。
- `EcsBatchDrawSource` 每个 opaque batch 生成一个 `DrawItem`，透明 batch 按 RenderWorld slot 展开为单实例 `DrawItem`，带 `persistentInstances/firstInstance/instanceCount`；`ForwardRenderer` 直接绑定 `InstanceStore` buffer，partial/hole batch 的 command item 改用 `commandInstanceBuffer()`。当前接管 forward opaque、prepass、GBuffer/deferred、motion vectors、shadow caster 与逐实例透明；`m_gbufferDrawList` 非空时启用 deferred，否则回退 forward。forward opaque command path 现在通过 `EcsIndirectArgs` compute pass 将 `ecs.commands` 转为 `ecs.indirectArgs`，并用 `submitIndirect` 绘制；partial compact 由 `EcsCompactInstances` compute pass 填充。Vulkan 的 forward/prepass/GBuffer/motion 通过 compute 生成 `ecs.indirectArgs` 并使用 `submitIndirect`；D3D11 的 compute 写 indirect buffer 会输出空 draw（unlit 回归验证），因此改用 CPU args buffer + `bgfx::blit` 写入 indirect buffer 后提交。Vulkan/D3D11 的 ECS shadow 使用 `shadow_cull`/`EcsShadowCull` GPU culling + indirect（D3D11 的 shadow indirect args 由 compute 直接写入；主视图 indirect 仍用 CPU args + blit）；ECS shadow 按 request 复用单个 request 的 output instance buffer（1M caster 约 64MB），单 request 超过 128MB 时才回退 CPU culling + persistent `ShadowInstanced`。
- prepass/GBuffer 复用 `forward_instanced.vs`（varyings 与 forward 一致），只新增 `PrepassInstanced`/`GBufferInstanced` program 选择，避免新增 VS 二进制。
- 参考：`$EG/.../EntitiesGraphicsChunkUpdate.cs:79-153`（changed component upload）、`EntitiesGraphicsSystem.cs:1969-2030`（batch 移除/GPU 释放）、`DrawCommandGeneration.cs:1110`（`ChunkOffsetInBatch`）。

### 5.2 销毁/回收

- 每帧统计未被引用的 batch（参考 EG 的 `unreferencedBatchIndices` 位图，`EntitiesGraphicsSystem.cs:1751-1763, 1969-1997`）。
- `liveCount == 0` 且连续 N 帧未引用：释放 GPU allocation、slot 范围、属性流；从 BatchTable 移除。
- 延迟销毁：避免本帧 culling/draw 仍引用；至少延迟 1 帧（或使用帧在飞计数）。

### 5.3 迁移

- 实体 mesh/material/filter/LOD 变化：从旧 batch 移除 slot，加入新 batch；旧 batch 标脏。
- 若旧 batch 为空，进入回收流程。
- 迁移可能在 extraction 内产生新的 batch；必须在 culling 前完成。

## 6. 与 hdrp-bgfx 的对接

- `InstanceStore` 的 buffer 通过 `Encoder::setInstanceDataBuffer(BufferHandle, startVertex, numInstances)` 绑定（`$HBG/src/gfx/encoder.cpp:228-260`）。
- 每个 batch 的 draw 使用 `setInstanceDataBuffer(buffer, firstSlot, count)`；partial batch 绑定 `EcsCompactInstances` 生成的 visible-only buffer range。
- 材质/纹理仍按 batch 在 CPU 绑定（`ForwardRenderer` 的 `m_materialBinder` / `setTexture`）。
- 不把 1M 实例放进 transient `InstanceData`；仅在逐对象/小批量回退时使用。

## 7. 验收

- 1M 静态实例：首次上传后，每帧上传字节接近 0；GPU buffer 无重复分配。
- 10k 动态实例：每帧上传区间合并正确，帧率稳定；无每帧全量拷贝。
- buffer 增长：从 32MB→64MB→…→1GiB 正确复制旧数据；所有 batch handle 更新。
- batch GC：删除实体后 GPU 内存回收；无泄漏（`ResourceManager::liveResourceCount` 稳定）。
- M12 smoke 在每个普通退出路径于 `Device::shutdown` 前 `flushPending(true)` 并输出 `resource-live live=0 leaked=0`；CI 对每个用例校验。D3D11 1M 320×180 `--multi-view-bench` 样本：`store_physical=512000000`、`batch_gpu_bytes=256256000`、`gpu_memory=722677760`、`rt_memory=56675752`，预算上限分别为 768MiB / 384MiB / 2GiB / 512MiB。参考原 `$HBG/src/gfx/resource_manager.*` 与 `gfx_test.cpp`/`render_test.cpp` 的 live-count 检查。
- 单元测试覆盖：分配/释放/合并/对齐/增长；batch 拆分/合并；1M render slot/BatchTable churn 与结构变更回收。



