# 13 里程碑与任务清单

> 使用方法：按月份顺序执行；每完成一项勾选。每项都带代码引用；未引用代码的任务视为未准备好。
> Gate 未通过不得进入下个月（可并行准备下一月的纯设计/测试，但不得合入主路径）。
> 当前状态（2026-11-26）：M0–M12 任务完成，Gate G 通过；T2 backlog 已建立，manifest 876/876；M13 A04 Phase 1/2/3/4A/4B/4C/4D/4E/5A/5B/5C/5D/5E/6A 已接反射探针 `importance`/HDRP volume-importance 优先级、`weight`/`fadeDistance`/`multiplier`/`roughReflections`、DebugUI 探针参数/开关、realtime mode/render-step 调度、GPU 六面捕获/异步 readback + CPU equirect/GGX 转换、per-face DrawList/light 选择、capture shadow/cookie binding 复用、per-face capture shadow atlas、realtime octahedral probe atlas、HDRP octahedral texel/mip padding、GPU octahedral atlas convolve 与 GPU source face mip chain、Phase 5E GPU direct realtime capture（不再 readback/CPU prefilter）、Phase 6A 4 active probe/6 层 packed oct atlas（每层 2 个 region，shader 混合 4 个 probe）。A10 的 clean 全量 O3 与 1080p perf 中位数仍作为 opt-in 收口，不在常规 CI 中执行。

---

## M0：项目建立与基线（3–5 天）

**目标**：新项目能构建、能运行 hdrp-bgfx 原场景、能跑原测试；记录基线。

- [x] 创建 `E:\Learn\ecs-graphics` 项目目录（文档 + 代码骨架）。
- [x] 将 `E:\Learn\hdrp-bgfx` 复制为 `renderer/`；写入 `renderer/BASELINE.md`：
  - commit `5e74621fb6bbfa5ad56fd1785569a192a85dfad6`
  - 工作区 55 modified / 7 untracked；完整 patch 在 `renderer/baseline/git-diff.patch`
  - 参考：`docs/11-hdrp-bgfx-changes.md` §1
- [x] 顶层 `CMakeLists.txt`：`add_subdirectory(renderer)` + `src/` + `tests/`；`hbg` 可构建。
- [x] `cmake/Dependencies.cmake` 增加 entt：`ECS_GRAPHICS_ENTT_DIR=E:\Learn\entt`，否则 FetchContent 3.13.0。
- [x] Debug 构建：`cmake --preset vs2022-local`、`cmake --build --preset vs2022-local-debug`。
- [x] 运行 `ctest --preset vs2022-local-debug`：3/3 通过（`hbg_tests` 232 cases / 29,317 assertions、`hbg_idl_check`、`ecs_graphics_tests`）。
- [x] D3D11/Vulkan `--gfx-test` 通过；BoxTextured `--render-test` 通过且两后端截图 0 diff。
- [x] 建立 `src/ecs/world.*`、`src/ecs_render/render_world.*` + `ecs_graphics_tests` target。
- [x] 写 `docs/11-hdrp-bgfx-changes.md` §1.1（`HBG_ROOT_DIR`、`HBG_BUILD_SHADERS`、tests root）。

**验收结果**：原 hdrp-bgfx 测试/渲染在新项目内可复现；entt 可用；目录结构确定。
**M0 备注**：
- 本机不使用 `HBG_BUILD_SHADERS=ON` 作为默认构建：DXBC `forward.fs -O 3` 单变体约 8 分钟，使用基线 `renderer/shaders/build`。
- `renderer/BASELINE.md` 记录基线 232/29,317（上游 README 写 231/29,299，以实际工作区为准）。
- `vs2022` 为联网 FetchContent 路径；`vs2022-local` 为本机缓存依赖路径。

---

## M1：ECS 数据模型 + 场景导入 + 1M 静态（第 1 个月）

**目标**：1M 实例可从 sidecar 加载成 entt 实体，生成 RenderWorld；先走旧渲染路径验证数据。

> 当前进度（2026-11-18）：数据模型第一片已完成——核心组件、World、SoA RenderWorld、bounds/LOD/motion 系统、全量 extraction、AssetRegistry、sidecar、ecsinst、对应测试。剩余：glTF importer、旧 RenderScene 桥、1M 静态场景。

### 任务

- [x] `src/ecs/world.h/.cpp`：entt registry 封装、create/destroy/clear/size（系统调度/dirty helper 留到 M2）。
  - 参考：`$EG/Unity.Entities.Graphics/EntitiesGraphicsSystem.cs:614-1016`（系统生命周期/查询）
  - 参考：`docs/03-ecs-data-model.md` §1–4
- [x] `src/ecs/components.h`：核心 POD 组件（LocalToWorld/RenderBounds/WorldRenderBounds/MaterialMeshInfo/RenderFilterSettings/LOD/变形/光照/tag）已落；材质属性组件在 M5 补全。
  - 参考：`$EG/.../RenderMeshArray.cs:22-135`、`RenderFilterSettings.cs:14-141`、`MeshLODComponent.cs`、`Deformations/Components/*`
- [x] `src/ecs_asset/asset_registry.*`：mesh/material/texture 句柄与名称查找；glTF 资产表导入与 texture 索引重映射已接入。
  - 参考：`$EG/.../RenderMeshArray.cs:137-465`；`$HBG/src/render/material/material_system.cpp:82-188`
- [x] `src/ecs_asset/sidecar.*` + `instance_blob.*`：解析 `ecs` 节点（instanceGroups/lodGroups/filter）与 `ECSI` 二进制（count/stride/flags/prev）。
  - 参考：`$HBG/src/asset/scene_loader.cpp:1124-1290`；`docs/07-asset-pipeline.md` §3
- [x] `src/ecs_asset/scene_importer.*`：glTF `RenderScene`/sidecar instanceGroup + `.ecsinst` → entt 实体/资产；按 submesh 创建实体并设置 bounds/filter/motion/tag。
  - 参考：`$HBG/src/asset/gltf_loader.cpp:459-526`
  - 参考：`$EG/.../MeshRendererBaking.cs:20-155`、`RenderMeshUtility.cs:136-241`
- [x] `src/ecs_render/render_world.*`：SoA 数组、slot 分配/free-list、预分配、与 `entt::entity` 的 O(1) 映射。
  - 参考：`docs/03` §3
- [x] `src/ecs/systems/bounds.*`：WorldRenderBounds/RenderBounds 更新（`transformBounds`）。
  - 参考：`$EG/.../RenderBoundsUpdateSystem.cs:17-215`
- [x] `src/ecs/systems/lod.*`：LODRange/GroupWorldReferencePoint（LOD 选择/grace 在 M4）。
  - 参考：`$EG/.../LODRequirementsUpdateSystem.cs:16-102, 184-410`
- [x] `src/ecs_render/extraction.*`：全量提取到 RenderWorld（脏增量在 M2）；stale slot 清理。
  - 参考：`$EG/.../EntitiesGraphicsChunkUpdate.cs:63-219`（理解提取内容）
- [x] 临时“ECS → RenderScene”桥：`src/ecs_asset/ecs_render_scene.*` 把 RenderWorld 写回 `RenderScene.objects`；按 `(mesh, material, submesh)` 生成单 submesh view，旧 ForwardRenderer 可直接渲染。
  - 参考：`$HBG/src/render/scene/render_object.h:11-21`、`forward_renderer.cpp:2808-2880`、`draw_list.cpp:59-150`
- [x] 单元测试：World、组件大小/index、LODRange、bounds/motion、RenderWorld slot、extraction、AssetRegistry、sidecar、ecsinst、glTF 资产/实体导入、ECS→RenderScene 桥（当前 86 cases / 1084 assertions，含 M2 batch/archetype/allocator/instance-store/upload/dirty-tracker/batch-gpu/batch-builder/draw-source/prevWorld/透明展开/source-only bridge 测试）。
- [x] 1M 静态实例导入/提取基准：`tools/bench_static_scene.cpp`，RelWithDebInfo import **725–758 ms** / extraction **854–978 ms**；Debug 13.9 s / 21.1 s。
- [x] 旧 ForwardRenderer 小场景渲染 smoke：`tools/ecs_render_smoke.cpp`，3 实例；M1 bridge 路径 D3D11/Vulkan 与直接 `RenderScene` 参考路径截图 **byte_diff=0**。当前 `--mode=ecs` 已切换到 M2 persistent instance source。

**验收**：
- [x] 1M 实例加载成功；实体数/内存符合预算；无 slot 泄漏。
- [x] 旧路径渲染 1M 静态场景正确（可先不追求 60fps）——bridge 已完成，但 1M 仍留给 M2 的批处理/实例化路径；M1 只验证小场景等价。
- [x] `ctest` 通过。

---

## M2：批处理 + 持久 GPU 实例 + Forward/Shadow 实例化（第 2 个月）

**目标**：脱离旧 RenderScene 路径，1M 静态/100k 可见 1080p60。

### 任务

- [x] `src/ecs_render/batch_key.h` + `batch_table.*`：BatchKey、BatchTable、容量拆分/GC。
  - 参考：`$EG/.../EntitiesGraphicsSystem.cs:107-136, 2028-2132, 2151-2253`
  - 实现：按 BatchKey 分组；同 key 超过 `maxEntitiesPerBatch` 自动拆批；slot 释放复用；空批按 grace frames 延迟 GC；逻辑 instance range 用 best-fit 合并复用。测试覆盖去重、拆分、复用、不同 key、GC、bounds、clear。
- [x] `src/ecs_render/graphics_archetype.*`：属性集合、布局、maxEntitiesPerBatch。
  - 参考：`$EG/.../GraphicsArchetype.cs:13-115, 117-212`
  - 实现：属性按 `nameId/typeId` 排序；`fixedBytes + propertyBytes` 计算容量；`layoutId` 稳定哈希；registry 去重。测试覆盖排序、布局等价、容量、registry。
- [x] `src/ecs_render/gpu_allocator.*`：移植 HeapAllocator。
  - 参考：`$EG/.../HeapAllocator.cs:15-686`
  - 实现：SizeBin best-fit、16 字节对齐、release 两侧合并、free endpoint 表、`OnePastHighestUsedAddress`、只增 `resize`、`clear`、内部状态 `validate`。
  - 差异：C++ `std::vector/unordered_map` 替代 NativeList；增加重叠 free block 检查，避免 double-release 破坏 heap。
- [x] `src/ecs_render/instance_store.*`：持久 `StorageVertex` buffer、stride、增长/替换。
  - 参考：`$EG/.../EntitiesGraphicsSystem.cs:654-663, 838, 974-982, 2378-2414`；`$HBG/src/gfx/buffer.cpp:165-197, 217-252`；`$HBG/.../forward_renderer.cpp:1982-2000`
  - 实现：单物理 buffer + 1GiB 虚拟 `GpuAllocator`；32MiB 初始、倍增到 1023MiB；`StorageVertex` + `ResourceManager::updateBuffer`；CPU shadow 在增长时重传旧前缀；stride 必须为 16 的倍数且为 2 的幂。测试覆盖对齐分配、复用、增长保数据、非法范围/配置；D3D11/Vulkan smoke 覆盖真实 buffer 创建与 64KiB→128KiB 增长。
  - 差异：暂未实现多 chunk 和 compute `ReplaceBuffer`；`BatchTable` GPU allocation 与 draw 端已接入。
- [x] `src/ecs_render/instance_batch_allocator.*`：`BatchTable` ↔ `InstanceStore` GPU range 分配。
  - 参考：`$EG/.../EntitiesGraphicsSystem.cs:2151-2253`
  - 实现：`BatchAllocationPolicy` 解耦 `ecs_core` 与 GPU；`InstanceStoreBatchAllocator` 按 `capacity * stride` 分配、按 `kMaxBytesPerBatch` 限制单批、兼容 archetype stride；GC/clear/析构释放。
  - 实现：`RenderBatch::gpuAllocation/gpuStride`、`BatchTable::gpuInstanceIndex`、`RenderWorld::slotToBatch/slotInBatch`。测试覆盖分配、GC 复用、失败路径和释放。
- [x] `src/ecs_render/batch_builder.*`：RenderWorld slot → BatchTable/InstanceStore 初始写入与增量更新。
  - 参考：`$EG/.../EntitiesGraphicsChunkUpdate.cs:79-153`、`EntitiesGraphicsSystem.cs:1969-2030, 2151-2253`、`DrawCommandGeneration.cs:1110`
  - 实现：`rebuild` 按 `MaterialMeshInfo` 生成 BatchKey 并全量建批；`update(dirty)` 只处理新增/迁移/脏 slot，写 `LocalToWorld`/`previousLocalToWorld` 到 128B 持久 buffer，通过 `retiredBatchSlots` 释放旧 slot，聚合/重算受影响 batch bounds，经 `UploadQueue` 合并上传并消费脏标记。
  - 差异：移除/迁移留下的 batch hole 用零矩阵填充，`EcsBatchDrawSource` 仍按 `highWater` 绘制；还没有 slot compaction。batch 结构变化后调用方需 `EcsBatchDrawSource::rebuild()`。
- [x] `src/ecs_render/upload.*`：脏区间、staging ring、3 帧在飞、`bgfx::update`。
  - 参考：`$EG/.../SparseUploader.cs:698-816`、`GpuUploadOperation.cs:12-100`、`EntitiesGraphicsChunkUpdate.cs:109-149`；`$HBG/src/gfx/buffer.cpp:217-252`
  - 实现：`UploadQueue` 复制到 CPU staging，按 offset 合并相邻区间、拒绝重叠；`InstanceStore::write` → `bgfx::update`；in-flight ring 默认 3 帧；统计 pending/in-flight/uploaded/峰值。测试覆盖合并、重叠拒绝、stride/范围校验、帧回收和空 flush。
  - 差异：暂未实现多线程稀疏上传/compute shader 上传/矩阵转换。
- [x] `src/ecs_render/dirty_tracker.*`：transform/bounds/property/structural 脏标记。
  - 参考：`$EG/.../EntitiesGraphicsChunkUpdate.cs:79-153`
  - 实现：每 slot 位标记、按 kind 合并连续 slot 范围、added/removed 队列去重；`DirtyObserver` 用 entt `on_construct/on_update/on_destroy` 监听 `LocalToWorld`/bounds/LOD/filter/MaterialMeshInfo；`extractDirty` 只更新脏 slot。
  - 差异：entt 没有 ECS chunk version，组件可写后需 `registry.patch<T>()` 或显式 `markEntity`；chunk 级版本/跨 slot 合并仍在 M3 细化。
- [x] `EcsDrawSource` + ForwardRenderer 接入：
  - `renderer/src/render/culling/draw_list.*`：`buildFromSource`
  - `renderer/src/render/passes/forward_renderer.*`：`setDrawSource`
  - 参考：`docs/05` §5、`docs/11` §3.2–3.3
  - 实现：`EcsBatchDrawSource` 的 opaque batch 生成一个 persistent `DrawItem`；透明 batch 按 live RenderWorld slot 展开为单实例 `DrawItem`；`DrawList::buildFromSource` 做 pass/queue/frustum 过滤和排序；`ForwardRenderer` 用 `setInstanceDataBuffer(persistent, firstInstance, count)`。
  - 差异：当前 source 接管 forward opaque、prepass、GBuffer/deferred、motion vectors、shadow caster、透明与 ForwardOnly/Unlit；deferred 在 `m_gbufferDrawList` 非空时启用，否则回退 forward；shadow 暂用 CPU culling，关闭 source 模式的 GPU shadow culling/indirect。
- [x] Forward instanced 使用持久实例 buffer + 每批 offset。
  - 参考：`$HBG/.../forward_renderer.cpp:4470-4511, 4573-4661`
- [x] Shadow instanced 使用持久实例 buffer + 每批 offset。
  - 参考：`$HBG/.../forward_renderer.cpp:4470-4511, 4573-4661`
  - 实现：source 分支用 `ShadowCaster` pass mask 建 `m_shadowDrawList`；`drawShadowBatch` 对 persistent item 绑定 `InstanceStore` buffer + `firstInstance/instanceCount`；source 模式跳过 GPU shadow culling/indirect，保留 CPU per-request 剔除。
  - 验证：`ecs_render_smoke --shadows` 加地面接收 shadow，D3D11/Vulkan 的 reference/ECS 像素逐字节一致。
- [x] 1M 基准场景/脚本；`--ecs-bench` 初版。
  - 实现：`ecs_render_smoke --ecs-bench`（等价 `--static=1000000 --visible=100000`）；静态 400×250 可见网格 + 远平面外实例；`EcsRenderSceneBridge::sync(..., includeObjects=false)` 避免 1M `RenderObject`/参考 draw item；`EcsBatchBuilder::update` 每帧空 dirty，验证零上传。
  - 参考：`$EG/.../EntitiesGraphicsSystem.cs:107-136, 1740-1846`；`$EG/.../EntitiesGraphicsStats.cs`；`$HBG/.../forward_renderer.cpp:5232-5562`。
  - 验证：Vulkan forward steady 2.3–3.6 ms、D3D11 deferred 2.8–4.0 ms（1920×1080，100k visible，source 100 visible batches / 227–230 draws）；batch/store 均 128 MB，1M 初始上传 128 MB，后续每帧 0 字节。
- [x] 测试：batch/allocator/upload/slot/增量 builder；截图 static。

**Gate A（M2 初测）**：
- [x] 1M 总量/100k 可见，1080p60：Vulkan forward 278–427 fps；D3D11 deferred 249–360 fps。M12 复核 D3D11 lit forward 已可用（默认/透明/组合/double-sided 与 reference 一致）；全部 forward/buffer 与 debug shader 变体已齐全（manifest 814/814）。
- [x] 静态场景每帧上传 0；空 dirty `EcsBatchBuilder::update` 输出 0 slots/0 bytes。
- [x] batch/GPU 内存统计可复现：1000 active batches、1M capacity、128 MB `BatchTable` GPU bytes / `InstanceStore` physical bytes。

---

## M3：动态实体 + 全 pass 实例化 + 过滤状态（第 3 个月）

**目标**：动态 10k + 静态 990k 稳定；prepass/GBuffer/MV/透明/ForwardOnly 全部实例化。

### 任务

- [x] prevWorld/MatrixPrevious 更新（`extraction` + `EcsBatchBuilder`）。
  - 参考：`$EG/.../MatrixPreviousSystem.cs:14-72`
  - 实现：提取 `BuiltinMaterialPropertyUnity_MatrixPreviousM` 到 `RenderWorld::previousLocalToWorld`；`EcsBatchBuilder` 在 128B layout 的 `i_data4..7` 写入上一帧 world；缺失组件时回退当前 world。
- [x] `src/ecs_render/dirty_tracker.*`：结构性变更队列（新增/删除/迁移，M2 已按 slot 实现）。
  - 参考：`$EG/.../EntitiesGraphicsSystem.cs:1740-1846`（新 chunk/旧 chunk/GC）
- [x] `RenderFilterSettings` → `BatchFilterSettings`；filter 表/索引。
  - 参考：`$EG/.../EntitiesGraphicsSystem.cs:1154-1188`
  - 实现：`BatchTable` 维护去重的 `BatchFilterSettings` 表，`EcsBatchBuilder` 写入 `BatchKey.filterIndex`；source 与 reference `DrawList` 将 light layer、shadow casting、motion mode、receive/static shadow 写入 `DrawItem`，并据此裁剪 pass mask。
  - 验证：不同 filter 拆成独立 batch；filter 更新触发 slot 迁移；D3D11/Vulkan 默认截图哈希不变，新增 builder/draw source/draw list 测试。
- [x] 全 pass instanced VS：
  - [x] prepass/gbuffer 复用 `forward_instanced.vs.sc`；`motion_vectors_instanced.vs.sc` 已新增并复用 `motion_vectors.fs.sc`；新增 `forward_unlit.fs.sc`，ForwardUnlit 复用 `forward.vs.sc`/`forward_instanced.vs.sc`
  - 参考：`$HBG/shaders/passes/forward_instanced.vs.sc`、`varying_instanced.def.sc`；`$EG/.../MatrixPreviousSystem.cs:14-72`
- [x] Prepass/GBuffer instanced + source deferred：
  - `PassId::PrepassInstanced`、`GBufferInstanced`；复用 `forward_instanced.vs.bin`，因为 prepass/gbuffer 片元输入与 forward 完全一致；manifest 只新增 pass 条目，不新增 VS 变体。
  - source 分支构建 `m_prepassDrawList`/`m_gbufferDrawList`，`renderPrepass`/`renderGBufferPass` 对 persistent item 绑定 `InstanceStore` range；`m_gbufferDrawList` 非空时允许 source deferred，否则回退 forward。
  - 验证：`ecs_render_smoke --deferred` 的 reference/ECS 在 D3D11/Vulkan 均逐字节一致；`--deferred --shadows` 亦一致。
  - 差异：透明已按逐实例 source 接入；ForwardOnly/Unlit 已使用独立 unlit FS；decal 与 source 组合暂不支持。
- [x] `ForwardRenderer` 改造：pass-aware program 选择、实例 buffer range、透明排序。
  - 已完成：persistent instance buffer range、透明逐 item 排序，以及按 `material.type` 选择 `ForwardUnlit`/`ForwardUnlitInstanced`。
  - 参考：`$HBG/.../forward_renderer.cpp:5232-5562`
- [x] 修复 `drawForwardBatch` 对 ForwardOnly/Unlit 使用 `ForwardInstanced` 的问题。
  - 参考：`$HBG/.../forward_renderer.cpp:4573-4661, 5546-5561`
- [x] 透明 pass：逐 item 排序保持；确保深度正确。
  - 实现：`EcsBatchDrawSource` 将透明 batch 展开成每实例 `DrawItem`，`DrawList::buildFromSource` 用 `kTransparentSortingCriteria` 按距离排序；`renderForwardPass` 对 persistent 透明项选择 `ForwardInstanced`、绑定单个 `InstanceStore` range，并使用 `transparentDepth` 作为 submit 深度。
  - 验证：`ecs_render_smoke --transparent`（3 个重叠 cube，Vulkan）reference/ECS 均 `draws=8`、`passes=8`、`ecs_transparent=3`，SHA256 均为 `677667...`。
- [x] ForwardOnly/Unlit instanced source：
  - 新增 `forward_unlit.fs.sc`（baseColor/alpha + alpha clip），`forwardUnlit`/`forwardUnlitInstanced` 复用 `forward.vs`/`forward_instanced.vs`。
  - `forwardProgramPass` 按 `material.type` 选择 `ForwardUnlit`/`ForwardUnlitInstanced`；`drawForwardBatch` 与 `drawItem` 同时覆盖 reference/ECS、forward/deferred、透明 unlit。
  - 验证：`--unlit` 在 D3D11/Vulkan 的 forward 与 deferred reference/ECS 均逐字节一致（SHA256 `220AC8...`）；`--unlit --transparent` 均为 `13223C...`。
- [x] Motion vectors instanced source：
  - 128B 实例布局（`i_data0..3` 当前 world、`i_data4..7` 上一帧 world）+ `PassId::MotionVectorsInstanced`。
  - `renderObjectsMotionVectors` 对 persistent item 绑定 `InstanceStore` range，复用 `motion_vectors.fs`；source 分支按 `kMotionVectorsPassMask` 构建列表。
  - 验证：`--motion` debug 视图在 Vulkan forward/forward+shadow/deferred 与 D3D11 deferred 下 reference/ECS SHA256 均为 `C007F2...`，非零运动像素约 48.5k。
- [x] 测试：动态场景截图、阴影开关、动态跨帧 MV。
  - 参考：`$EG/.../MatrixPreviousSystem.cs:14-72`、`$EG/.../EntitiesGraphicsSystem.cs:1740-1846`。
  - 实现：`ecs_render_smoke` 新增 `--dynamic[=N]`、`--toggle-filter`、`--toggle-shadows`；10k 动态实例每帧更新 transform/previous world/bounds/filter，走 `extractDirty` → `EcsBatchBuilder::update` → `EcsBatchDrawSource::rebuild`；reference 路径同步 `RenderObject`。组合 benchmark 使用显式 `DirtyTracker::mark`，独立 dynamic smoke 保留 observer/patch 路径。
  - 验证：Vulkan forward+shadow+filter/shadow toggle、Vulkan motion、D3D11 deferred 的 reference/ECS 截图均逐字节一致；仅 transform 帧上传 10,000 slots / 1,280,000 bytes，filter 迁移帧 10,313 slots / 1,320,064 bytes。
  - 细节：过滤状态变化会迁移 batch 并清零旧 slot，额外上传量受 2× 上限校验；动态 source `ecs_batches=10`，draw call 保持 O(batch)。

**Gate A2（完成）**：
- [x] 10k 动态独立 smoke：每帧仅写脏 slot，source `ecs_batches=10`，reference/ECS 截图一致。
- [x] 10k 动态 + 990k 静态组合场景：`ecs_render_smoke --ecs-bench --dynamic=10000`（合计 1M）；static/dynamic 各 90k/10k 可见，`ecs_batches=100`、`batch_active=1000`、`visible_instances=100000`；no-shadow Vulkan steady **7.7–9.9 ms**、D3D11 deferred **7.9 ms**。
- [x] 组合阴影/过滤：Vulkan shadow 10.5 ms、D3D11 deferred shadow 14.2 ms；filter/shadow toggle 16.5 ms（60.6 fps），末帧迁移 `10,002 slots / 1,280,256 bytes`。
- [x] 组合路径 `sync(..., includeObjects=false)` 跳过 990k `RenderObject`，显式 `DirtyTracker::mark` 写 10k 动态 slot；opaque-only `EcsBatchDrawSource::rebuild` 跳过 transparent slot 扫描，source 初始化 0.1–0.3 ms。
- [x] Prepass/GBuffer/MV/Shadow 的 source draw call 为 O(batch)：10k dynamic 10 batches；1M static/combined 100 visible batches。
- [x] 透明排序/阴影过滤正确（独立 smoke + filter pass mask 测试）。

---

## M4：剔除、LOD、排序、DrawCommand（第 4 个月）

**目标**：1M + 4 级联；共享可见列表；CPU 预算达标。

### 任务

- [x] `src/ecs_render/frustum_planes.*`：AVX2 Intersect2/NoPartial。
  - 参考：`$EG/.../FrustumPlanes.cs:101-238`
- [x] `src/ecs_render/culling_splits.*`：view/split/receiver planes。
  - 参考：`$EG/.../EntitiesGraphicsCulling.cs:267-514`
- [x] `src/ecs_render/lod.*`：LODParams/选择/grace/force low LOD。
  - 参考：`$EG/.../EntitiesGraphicsCulling.cs:63-234`；`LODGroupExtensions.cs:66-129`
- [x] `src/ecs_render/visibility.*` + `culling.*`：batch/chunk AABB + 实例级；输出位图/splitMasks。
  - 参考：`$EG/.../EntitiesGraphicsCulling.cs:621-925`
- [x] 并行化：Job 系统（enkiTS/taskflow）+ 线程本地可见列表 + 合并。
  - 参考：`$EG/.../DrawCommandGeneration.cs:119-204`（线程本地 allocator 思路）
- [x] `src/ecs_render/sort.*`：64-bit key 排序；先 std::sort，再并行基数排序。
  - 参考：`$EG/.../DrawCommandGeneration.cs:1217-1389`
- [x] `src/ecs_render/draw_command.*`：bin/命令/range、4096/512 限制、可见实例展开。
  - 参考：`$EG/.../DrawCommandGeneration.cs:206-234, 1011-1199, 1493-1955`
- [x] `ForwardRenderer`：从 ECS DrawCommand 构建 per-pass 命令；移除每 pass 的 DrawItem 复制。
  - 参考：`$HBG/.../forward_renderer.cpp:2808-2880`
- [x] 统计：culling/排序/命令耗时、可见/剔除数。
- [x] 测试：视锥/LOD/split/排序/命令生成；1M + 4 级联基准。

**Gate B**：
- 1M + 4 级联；共享可见列表；CPU 预算达标。
- 无每 pass DrawItem 复制；内存/耗时统计可复现。

---

## M5：逐实例材质属性 + Shader（第 5 个月）

**目标**：颜色/自发光/裁剪/金属度/光滑度等逐实例属性在全 pass 正确。

### 任务

- [x] `src/ecs_render/material_property_registry.*`：注册/布局/内置属性。
  - 参考：`$EG/.../EntitiesGraphicsSystem.cs:1037-1115`；`MaterialPropertyAttribute.cs`
- [x] 属性组件（HDRP 常用）+ `MaterialOverride` 资产。
  - 参考：`$EG/.../HDRPMaterialProperties/**`、`MaterialOverride.cs`、`MaterialOverrideAsset.cs`
- [x] `InstanceLayout` 生成 + C++/Shader offset 表（IDL/代码生成）。
  - 参考：`$EG/.../GraphicsArchetype.cs`；`$HBG/config/uniforms/material.idl`
- [x] Shader：
  - `instance_properties.sc` 生成/读取；
  - `forward_instanced.vs.sc` + `varying_instanced.def.sc` 扩展；
  - `forward.fs.sc`/`lighting/*.sc` 属性优先/材质回退；
  - prepass/GBuffer/shadow 的 alpha clip 属性。
- [x] 属性脏更新/上传；属性流与实例 stride 整合。
  - 参考：`$EG/.../EntitiesGraphicsChunkUpdate.cs:96-153`
- [x] 材质覆盖 JSON 导入/生成。
- [x] 测试：逐实例属性截图、offset 单元测试、属性更新。

**Gate B2**：
- 逐实例颜色/自发光/裁剪在 forward/deferred/prepass/shadow 正确。
- 属性更新只上传脏区间；shader offset 与 C++ 一致。

---

## M6：T0 收口（第 6 个月）

**目标**：T0 功能完整；1M/100k 可见 1080p60；统计/调试可用。

### 任务

- [x] 阴影：方向光级联/punctual/alpha clip；确保 ECS 批次参与 shadow GPU culling（可选）。
  - 参考：`$HBG/.../forward_renderer.cpp:1941-2200, 4470-4571, 4663-4718`
- [x] 透明/ForwardOnly/Unlit 的过滤/pass mask/filter 完整；基础实例化路径已在 M3 完成。
- [x] `ecs_debug/stats.*` + DebugUI 面板。
  - 参考：`$EG/.../EntitiesGraphicsStats.cs`；`$HBG/src/app/debug_ui.*`
- [x] `ecs_debug/debug_settings.*`：ForceInstanceDataUpload 等等价开关。
  - 参考：`$EG/.../EntitiesGraphicsEditorTools.cs`
- [x] 1M 性能调优：extraction/culling/sort/upload/draw。
- [x] 回归：旧 hdrp-bgfx 场景 + 新 ECS 场景。
- [x] 测试：T0 功能矩阵截图。

**Gate C**：T0 完整；1M/100k 可见 1080p60；统计/调试可用。

---

## M7：GPU 蒙皮（第 7 个月）

**目标**：glTF skin + dense 4-bone，Forward/Deferred/Prepass/Shadow/MV 正确。

### 任务

- [x] `asset::Mesh` 扩展 skin 数据；glTF skin 导入。
  - 参考：`$EG/.../SkinnedMeshRendererBaking.cs:16-98`
- [x] `src/ecs/components.h` 变形组件；`ecs/systems/deformation_push.*`。
  - 参考：`$EG/.../Deformations/Components/*`、`PushMeshDataSystem.cs`
- [x] `src/ecs_deform/buffers.*`：deformed mesh/skin matrix/blend weight buffer（双缓冲）。
  - 参考：`$EG/.../BufferManagers/ComputeBufferWrapper.cs:8-109`
- [x] `src/ecs_deform/skinning.*`：compute dispatch（Dense1/2/4）。
  - 参考：`$EG/.../SkinningDeformationSystem.cs:10-121`
- [x] Shader：变形顶点读取；prepass/GBuffer/shadow/MV 支持。
- [x] Bounds：第一年沿用静态 bounds；记录限制。
  - 参考：`$EG/Documentation~/mesh_deformations.md:60-69`
- [x] 测试：skin 场景截图；buffer 分配/回收。

---

## M8：BlendShape + 变形收口（第 8 个月）

**目标**：BlendShape 目标/权重正确；变形性能达标。

### 任务

- [x] glTF morph target 导入；数据上限检查。
- [x] `src/ecs_deform/blendshape.*`：compute morph（限制 ≤32 target，D98）。
  - 参考：`$EG/.../BlendShapeDeformationSystem.cs:11-105`
- [x] `InstantiateDeformationSystem` 等价：bind pose → 变形缓冲。
  - 参考：`$EG/.../InstantiateDeformationSystem.cs:9-64`
- [x] 顺序：Instantiate → BlendShape → Skinning（按 EG 组顺序）。
  - 参考：`$EG/.../DeformationSystemGroup.cs:9-53`
- [x] 变形 + 运动矢量（至少相机 MV）。
- [x] 性能：1000 变形实例基准。
- [x] 测试：skin + morph 组合截图。

**Gate D**：蒙皮 + BlendShape 正确；性能达标。

---

## M9：Lightmap + SH 探针（第 9 个月）

**目标**：预烘焙 lightmap + per-instance SH 正确。

### 任务

- [x] `src/ecs_lighting/lightmap.*`：Texture2DArray、索引/ST、shadowmask。
  - 参考：`$EG/.../LightMaps.cs:13-114`；`BuiltinMaterialPropertyUnity_Lightmap*.cs`
- [x] sidecar `lightmaps` 导入/资产；每实例 ST/index。
- [x] Shader：lit pass 采样 lightmap；无 lightmap 回退。
- [x] `src/ecs_lighting/probes.*`：SH 数据/最近邻或四面体插值、custom/blend/ambient。
  - 参考：`$EG/.../Probes/LightProbeUpdateSystem.cs:16-142`、`ManageSHPropertiesSystem.cs:14-96`
- [x] Shader：SH 环境项与 hdrp-bgfx 现有 ambient/IBL 合并。
- [x] 测试：lightmap/probe 场景截图。

**Gate E**：Lightmap/SH 视觉正确；sidecar/材质路径可用。

---

## M10：Hi-Z 遮挡 + 拾取/选中/Inspector（第 10 个月）

**目标**：遮挡剔除与拾取/编辑器可用。

### 任务

- [x] `src/ecs_occlusion/hi_z.*`：Hi-Z compute、AABB 投影、保守测试。
  - 参考：`$EG/.../Occlusion/UnityOcclusion.cs:21-481`（行为）、`$HBG` depth pyramid
- [x] 遮挡组件/标记（occluder/occludee）；与视锥可见位图合并。
- [x] 调试视图：遮挡结果/Hi-Z mip。
- [x] `src/ecs_debug/picking.*`：entity ID pass、readback、选中。
  - 参考：`$EG/.../EntitiesGraphicsSystem.cs:1343-1392`（拾取过滤语义）
- [x] 选中轮廓（wireframe/描边）。
  - 参考：`$HBG/.../forward_renderer.cpp:5564-5603`
- [x] `src/ecs_debug/inspector.*` + DebugUI。
- [x] 测试：遮挡/拾取/Inspector。

**Gate F**：Hi-Z + 拾取/轮廓/Inspector 可用。

---

## M11：冻结静态、材质覆盖编辑、多视图与性能（第 11 个月）

**目标**：T1 剩余功能收口；多 view/性能。

### 任务

- [x] 冻结静态：`StaticTag`/`FrozenRenderSceneTag`，跳过 LOD 重算/MV/bounds。
  - 参考：`$EG/.../FrozenStaticRendererSystem.cs:8-36`、`FrozenRenderSceneTagProxy.cs`
- [x] 材质覆盖编辑：JSON + DebugUI；重建材质变体/属性布局。
- [x] 多视图：主相机 + 4 级联 + point/spot + probe；可见列表复用。
- [x] Shadow GPU path 接入 ECS 批次（可选但推荐）。
  - 参考：`$HBG/.../forward_renderer.cpp:1941-2000, 4513-4571`
- [x] 性能：可见压缩（模式 B）/indirect；CPU/GPU 优化。
- [x] 统计/调试完善。
- [x] 测试：冻结/材质覆盖/多视图/性能。

---

> M11 进展（2026-11-22）：冻结静态、材质覆盖编辑、多视图/级联/probe face 剔除、single-split uniform mask、模式 B/indirect、统计与 `--multi-view-bench` 已完成；冻结/材质/多视图/command 回归见 `docs/12`。

## M12：硬化、CI、文档（第 12 个月）

**目标**：功能矩阵 ≥90%；1M 稳定；CI 回归；release candidate。

### 任务

- [x] CI：ctest + idl check + shader build + 截图回归 + 1M 基准。
  - 进展（2026-11-22）：新增 `tools/ci_regression.ps1`，串行执行 ctest、IDL check、shader manifest 校验、M11/M12 截图哈希、command/fallback、`resource-live live=0`、1M 内存预算与 `--multi-view-bench`/`--cull-bench` 字段检查；D3D11+Vulkan 全量（含 1M benchmark）PASS，Vulkan transient failure 由重试处理。`-ShaderBuild` 仍为可选全量 O3 重建（A10 非目标：不在 CI 跑 1 小时构建）；`shader_build.py --check` 已接入常规 CI，当前 manifest 814/814。
- [x] 稳定性：1M 生成/销毁、buffer 增长、结构变更压力。
  - 进展：`tests/ecs_render/test_stability.cpp` 覆盖 1M `RenderWorld` slot churn、1M `BatchTable` acquire/release/range 复用、32×4 结构变更回收；`test_instance_store` 覆盖 256B→≥64KiB、1024×64B chunk 数据保持。当前 `ecs_graphics_tests` 254/16605，Debug/RWDI `ctest` 均 3/3。
- [x] 内存/VRAM 预算检查；泄漏检查（ResourceManager）。
  - 参考：`$HBG/src/gfx/resource_manager.h/.cpp` 的 `liveResourceCount()`/`hadLeaksAtShutdown()`/deferred destroy/`reportLeaks()`。
  - 进展：smoke 在 `Device::shutdown` 前 `flushPending(true)` 并输出 `resource-live live=0 leaked=0`；CI 对每个用例断言。1M D3D11 320×180 `--multi-view-bench`：`store_physical=512,000,000`、`batch_gpu_bytes=256,256,000`、`gpu_memory=722,677,760`、`rt_memory=56,675,752`；CI 上限 768MiB/384MiB/2GiB/512MiB。Vulkan 同样验证 live=0。
- [x] 文档：架构/任务/API/已知限制；更新 `docs/`。
  - 进展：README 新增“已知限制”汇总；`docs/04/12/13/16` 同步 M12 稳定性、内存预算、CI、性能报告与 T2 清单。
- [x] 性能报告：D3D11/Vulkan、1M/100k。
  - 参考：`$EG/.../DrawCommandGeneration.cs`（4096 visible range）、`$HBG/shaders/passes/shadow_cull.cs.sc`、`$HBG/src/render/passes/forward_renderer.cpp`（source/compaction/indirect）。
  - 进展（1280×720，RelWithDebInfo，60 帧）：1M/100k 可见 D3D11 steady 1.996/1.713ms，Vulkan 1.567/1.868ms；1M `batch_active=1000`、`batch/store=128MB`、`gpu_memory=1,089,847,296/564,768,768B`；100k `batch_active=100`、`batch/store=12.8MB`；全部 `resource-live=0`。宿主负载会显著影响帧时。
- [x] 修复 Gate/回归问题。
  - 进展：D3D11 lit forward/透明/normal-mask-alpha/double-sided 截图已恢复并纳入 CI，reference/ECS 逐字节一致；默认 hash `49E969…`、透明 `677667…`、组合 `EB1646…`、double-sided `5B8474…`。补齐全部 forward/buffer 与 debug shader seed，manifest 814/814；全量 D3D11+Vulkan CI（含 1M benchmark）通过，Vulkan 偶发 transient failure 由重试处理。
- [x] T2 backlog 清单。
  - 进展：新增 `docs/16-t2-backlog.md`，按 T2-01…T2-08 列出超大属性集、APV/LPPV、picking include/exclude、sparse/8-bone、流式加载、完整 Inspector、变形 bounds 与 EG 场景视图边界；冻结项单列，不写成 TODO。T2-02 LPPV Phase 1 与 APV Phase A/B/C/D/E 及 Phase F 核心（自有格式/placement/光照/sky occlusion/动态/fallback/CPU cell streaming/Texture3D/GPU pool/deferred per-pixel/resident-only GPU cell residency/slot 复用与 defrag）、T2-03 Phase 6/7/8 alpha-clip picking、可选 GPU ID instancing 与 picking/selection-outline 空 include 语义（base map alpha + 有效 `_BaseColor`/`_AlphaCutoff`，含实例属性覆盖、框选与蒙皮 fallback）、T2-05 Phase 2A/2B/2C/2D/2E/2F/2G/2H/2I/2J/2K/2L/2M（句柄 lease、chunk-owned glTF assetPacks、运行时资产追加、最后引用自动归还 pack owner、稳定 asset/view ID 增量 GPU 同步、asset-pack source/signature（含外部依赖）缓存失效、dormant cache 重载与 GPU 回收 smoke、chunk-owned lodGroups、chunk-owned per-`LightMaps` 多数组、内容 hash 去重、D114 per-set layout、D115 per-array 分组、D116 GPU set cache、D117 deferred 空组裁剪、D118 内容 hash 预计算、D119 changed set 原位更新、D121 asset-side CPU 预打包、D122 动态驻留、D123 LRU 驻留、D124 驻留感知上传、D125 驻留恢复分帧与 D126 恢复预算/LRU 顺序与 D127 恢复字节预算、D128 fit 场景分帧恢复、D129 恢复增量上传、D130 恢复无进展退避、D131 驻留字节统计、D132 驻留总字节上限、D133 LRU 滞回窗口、D134 滞回超时驱逐、D135 重排内容迁移、D136 重复内容 GPU alias、D137 alias 感知驻留预算、D138 dormant GPU texture cache、D139 默认 8 套/64 MiB 有界驱逐、D140 运行时收缩/清零、D141 alias 感知原位更新、D142 packed upload 零拷贝、D143 fallback pack 零拷贝、D144 cache 实际 GPU 字节计费、D145 resident 字节实际 storage、D146 resident 预算实际 storage、D147 逐 layer 跳过未变化上传、异步优先级/取消任务池、refcount 0 句柄精确 unregister）与 T2-06 应用内 Inspector/材质覆盖编辑已回填；M13 A04 Phase 1/2/3/4A/4B/4C/4D/4E/5A/5B/5C/5D/5E/6A 的 probe importance/priority、weight/fade/multiplier/roughReflections、DebugUI 探针参数/开关、realtime mode/render-step 调度、GPU 六面捕获/异步 readback、六面 cubemap→equirect CPU 转换、per-face DrawList/light 选择、capture shadow/cookie binding 复用、per-face capture shadow atlas、realtime octahedral probe atlas、HDRP octahedral texel/mip padding、GPU octahedral atlas convolve 与 GPU source face mip chain、GPU direct realtime capture（移除 GPU 路径 readback/CPU prefilter）与 4 active probe/packed oct atlas（GPU/CPU slot region、round-robin capture）已接；planar/reflection-probe APV 集成、完整 HDRP dynamic allocator/per-pixel hierarchy/streaming、CPU fallback 预过滤收口仍未接。

**Gate G：通过（2026-11-22）**：T0/T1 功能矩阵已覆盖；1M 稳定性/内存测试通过；D3D11+Vulkan CI（含 1M benchmark）通过；文档与 T2 清单完整。全量 O3 shader 重建仍按 A10 作为 opt-in，不阻塞 Gate。
