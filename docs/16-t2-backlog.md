# 16 T2 Backlog

> 状态：2026-11-22 初版。
> 范围：T2 = 第一年（M0–M12）之后的功能与边界行为；不阻塞 M12 Gate，也不把冻结项写成 TODO。
> 来源：`00-scope.md` §4 T2、`renderer/docs/m12-checklist.md` 的 A/B/C/D 台账、`14-risks-decisions.md` 与 README 已知限制。

## 1. 使用规则

- 优先级：**P0** = 用户可见语义缺口或数据契约缺口；**P1** = 质量/规模增强；**P2** = 研究或边缘对齐。
- 状态：`open` 未开始；`blocked` 依赖未满足；`verify` 已有实现待复测；`frozen` 平台/数据模型不可行。
- 每个 T2 项实施前必须重新阅读原实现与 HDRP 对应源码，补实际 `file:line`；不得用本清单替代源码。
- 新增开关默认关闭；关闭时对 M12 基线 0 diff。验收至少覆盖 D3D11/Vulkan、forward/deferred（适用时）、资源泄漏与 `git diff --check`。
- T2 不改变 M12 的 1M/100k 性能门禁；若某项引入常驻开销，必须单独记录预算和 fallback。

## 2. 主清单

| ID | 项目 | 当前状态 | 优先级 | 目标 | 依赖 |
|---|---|---|---|---|---|
| **T2-01** | 超大实例属性集（>32 vec4 / 512B 的完整纹理 fallback） | `done`；Phase 1/2a/2b 已支持单 layout 16MiB / 1,048,576 自定义 vec4（纹理 1,048,591 texels）；单页 512MiB，按纹理高度约束 batch capacity；超限拒绝 | P0 | M13 | 属性布局/采样器预算 |
| **T2-02** | Probe Volume / APV / Light Probe Proxy Volume | `blocked`；当前只有 per-instance SH；APV 受 C04 烘焙数据冻结，LPPV 可独立 | P1 | M13+ | A04、资产管线、C04 解冻 |
| **T2-03** | Picking include/exclude 完整语义、SelectionOutline 边界 | `done`；slot/entity index include/exclude、compute/CPU 蒙皮拾取/轮廓、框选与逐 submesh 轮廓已接；alpha-clip/层级传播仍有限制 | P0 | M13 | 无 |
| **T2-04** | Sparse skinning、任意 influence、CPU skinning fallback | `done`；dense1/2/4 + variable sparse（含 >8）与 CPU fallback 已接，双后端逐字节一致；默认 vertex-LBS 仍只读前 4；变形 bounds 由 T2-07 可选处理 | P0 | M13 | 变形 buffer/资产管线 |
| **T2-05** | 场景流式加载、SubScene 式分块加载 | `done`（Phase 1 实例分块）；manifest + 异步加载 + 引用计数 + 失败回滚已接，mesh/material/texture 仍为场景级共享 | P1 | M13+ | 资产管线、句柄生命周期 |
| **T2-06** | 完整 Inspector / 材质覆盖编辑 UI | `open`；当前 DebugUI 只读 Inspector + JSON 覆盖 | P1 | M13+ | D52 |
| **T2-07** | 变形后 bounds 更新 | `done`；可选 CPU 精确重算，默认关闭；GPU readback 未做 | P1 | M13 | T2-04 |
| **T2-08** | 更细的 EG 边界行为（场景视图 draw modes 等） | `frozen`；Unity SceneView/Editor 不在本项目范围；只做应用内等价项 | P2 | 按需 | 无 Unity Editor |

## 3. 各项说明

### T2-01 超大实例属性集

**缺口**

- 第一年属性路径是 128B attribute + `InstancePropertyTexture`；原 32 自定义 vec4 / 512B 上限已不足以覆盖 EG 的任意属性集。
- 纹理 fallback 仍固定 `2048` 宽、`16384` 高；Phase 2b 把单 layout 预算提升到 16MiB（1,048,576 自定义 vec4），单页纹理 512MiB，并让 batch capacity 服从纹理高度。单属性仍受 `gpuSize` uint16（EG `short SizeBytesGPU`）≤64KiB，超出 layout/页预算拒绝。

**参考**

- EG：`$EG/Unity.Entities.Graphics/EntitiesGraphicsSystem.cs:1037-1115`（`RegisterMaterialPropertyType` 与 GPU 类型大小）、`GraphicsArchetype.cs:40-115`。
- 本项目：`docs/06-material-properties-shaders.md`、`docs/03-ecs-data-model.md`。

**已做（2026-11-22，Phase 1；2026-11-23，Phase 2a/2b）**

- Phase 1：`InstancePropertyLayout` 纹理预算提升为 **256 自定义 vec4 / 4096B**；`InstancePropertyTexture` 提升为 **512 texels/instance**（含内建 texel 余量）。
- Phase 2a：纹理预算提升为 **4095 自定义 vec4 / 65520B**，`InstancePropertyTexture` 提升为 **4110 texels/instance**；`EcsBatchBuilder::maxEntitiesForBatch` 按 `width*height/texels` 限制 batch capacity，避免单页纹理超过 16384 高度。
- Phase 2b：将 layout 预算提升到 **16MiB / 1,048,576 自定义 vec4**，`byteOffset`/`byteSize`/`vec4Count`/texel 索引改为 32-bit；`InstancePropertyTexture` 提升到 **1,048,591 texels/instance**，最大 layout 的 batch capacity 为 **31**。仍使用单张 `2048x16384` RGBA32F 页（512MiB），不引入多纹理；EG 本身也是每 batch 16MiB 连续数据，本项目单页阈值更高。超出 16MiB layout 或 512MiB 页预算时拒绝并打印原因。
- shader 仍使用现有 `hbgFetchInstanceProperty` 动态 `texels`/固定 2048 宽，无需新增变体；新增布局/纹理/容量单元测试，`ecs_graphics_tests` **211/15917**。
- 既有 ≤32 vec4 属性截图 hash 不变；D3D11 CI 通过。

**关闭条件**

1. 属性集可以超过 32 vec4，并按 batch 生成稳定布局；纹理/attribute 两种路径都有明确上限与 fallback。
2. 支持真正“任意”属性集时，按 batch 拆多张纹理或采用等价布局，并定义容量/显存 fallback；当前 Phase 2b 采用 EG 式“每 batch 连续预算 + 单页 512MiB”等价布局，16MiB layout / 1,048,591 texels / 纹理高度 fallback 已在文档和错误信息中可见。
3. 不破坏现有五属性、lightmap、SH 的 texel 约定；超限时打印一次原因。
4. 单元测试覆盖布局/对齐/超限；D3D11/Vulkan 截图在 ≤32 vec4 时与 M12 基线 0 diff。

### T2-02 Probe Volume / APV / LPPV

**缺口**

- 当前只有 per-instance SH + ambient/blend/custom；没有体积探针网格、LPPV，也没有 Unity 烘焙 APV 数据。
- `C04` 已冻结 Unity Lightmap/APV/Volume 资产；要接 APV，必须先解冻并定义 sidecar 数据格式。

**参考**

- EG：`$EG/Unity.Entities.Graphics/Probes/LightProbeUpdateSystem.cs`、`ManageSHPropertiesSystem.cs`、`BuiltinMaterialPropertyUnity_ProbesOcclusion.cs`。
- HDRP 探针路径见 `renderer/docs/m12-checklist.md` A04 的源码索引。

**关闭条件**

- LPPV 可用 sidecar AABB/系数表达并双后端验证；APV 只有在资产格式、采样 fallback 和 C04 决策更新后才开始。
- 不改变现有 SH texel 7–14 布局；关闭时现有 SH 基线 0 diff。

### T2-03 Picking include/exclude 与轮廓边界

**缺口**

- 当前拾取支持单点与框选；SelectionOutline 为 wireframe；compute/CPU 蒙皮后拾取已接；逐 submesh 选择按 mesh view/索引范围生效。
- SelectionOutline 的边界行为（三角线、默认 vertex-LBS 的 bind pose、调试视图可见性）仍有明示限制。

**参考**

- EG：`$EG/Unity.Entities.Graphics/EntitiesGraphicsCulling.cs:540-567` 的 `IncludeEntityIndices`/`ExcludeEntityIndices` 哈希集语义。
- 本项目：`docs/09-occlusion-picking-lightmaps-probes.md`、D49/D50。

**已做（2026-11-23，Phase 1/2/3/4/5）**

- `EcsBatchDrawSource` 新增 `setPickIncludeSlots` / `setPickExcludeSlots` / `clearPickFilters`；按 `RenderWorld` slot 过滤 `collectPickInstances` 与 `fillPickInstance`（SelectionOutline 同路径生效）。
- 语义对齐 EG `IncludeExcludeListFilter::EntityPassesFilter`：include 未设置=不过滤；include 已设置但为空=全部拒绝；exclude 命中优先拒绝；include 与 exclude 同时启用时先过 include 再过 exclude。
- smoke 增加 `--pick-include=slot`、`--pick-exclude=slot`；CPU 单测覆盖 include、空 include、exclude、include+exclude、clear 与 disabled entity。
- include/exclude 已支持 RenderWorld slot 与 EG entity index 两种集合；逐 submesh 选择按 `MaterialMeshInfo.submesh` 生成独立 mesh view，picking 使用该 view 的 index range。
- **Phase 3（2026-11-23）skinned pick/outline**：`EcsPickInstance` 增加 `deformedVertexOffset/deformedVertexCount`；`EcsBatchDrawSource::buildPickInstance` 从对应 DrawItem 取当前 deformation range。`ForwardRenderer::bindPickVertexBuffer` 在 `m_skinComputeActive` 时绑定 deformed vertex buffer，Picking 与 SelectionOutline 均使用；GPU compute 与 CPU fallback 一致。默认 vertex-LBS（未启用 compute）仍按 bind pose 明示限制。
- 回归场景 `--skin-bounds-test`：静态 bind pose 在原点、skin 平移到 x=20、相机对准 x=20；`--pick=0.5,0.4` 在 D3D11 GPU/CPU 与 Vulkan 均选中 `slot=1`（若按 bind pose 拾取会 miss），截图 hash `8ED819B7B8835D0EDF46655F275F7A10B623DAC86F0B2822DFE56A246C42004A`；`--select=1` 的变形轮廓 D3D11 GPU/CPU hash `701160A805E41E4D59F998D74300DE03B03BD9199F864D79D37D7F0C8EBA5CFA`，Vulkan `C1135581A30B30F972ED7C15D88EAF05D0AF1E1844D2CF53740DEB425F0D42A0`。
- **Phase 4（2026-11-23）entity index filter**：`EcsBatchDrawSource` 新增 `setPickIncludeEntities` / `setPickExcludeEntities`，用 `entt::to_entity` 取 ECS entity index（不含 version），对齐 EG `IncludeExcludeListFilter::EntityPassesFilter`（`EntitiesGraphicsCulling.cs:592-608`）与 picking/selection callback 的取列表逻辑（`EntitiesGraphicsSystem.cs:1343-1392`）。include 启用但为空=全部拒绝，exclude 为空=不过滤；entity filter 与既有 slot filter 取交集。smoke 增加 `--pick-include-entity=ID` / `--pick-exclude-entity=ID`；单测覆盖 include、empty include、exclude、entity+slot 交集与 clear。
- **Phase 5（2026-11-23）框选与逐 submesh**：`ForwardRenderer::requestBoxPick(x0,y0,x1,y1)` 复用 Picking ID target，把选区 blit 到 N×M `BGFX_TEXTURE_READ_BACK`，异步回读后对可见像素 ID 去重排序，写入 `PickResult{box, slot, slots}`；框选同样经过 slot/entity include/exclude，空区返回空列表。smoke 增加 `--pick-box=x0,y0,x1,y1`，CI 覆盖全屏、include 过滤、空框与 Vulkan。逐 submesh：`EcsPickInstance` 记录 `subMeshIndex`，picking 使用 bridge 为 `(mesh, material, submesh)` 生成的单 submesh view 的 `indexOffset/indexCount`；`GpuMesh` 生成每 submesh 的 wireframe index range，SelectionOutline 只画选中 submesh，不再对整个 mesh 画线。单测覆盖两个 submesh 的实体分别解析到 offset 0/3。

**关闭条件**

1. include/exclude 按实体/slot 集合过滤 culling/draw，并有 CPU 单测和双后端拾取用例。
2. 轮廓在蒙皮/morph 下至少选择“bind pose 明示限制”或更新后位置，文档写明。
3. 关闭 include/exclude 时 M10 拾取与轮廓截图不变；`PickResult`/readback 生命周期无泄漏。
4. 框选返回去重 slot 列表并尊重 include/exclude；逐 submesh 的 picking index range 与 outline wireframe range 一致。

### T2-04 Sparse skinning / 任意 influence / CPU fallback

**缺口**

- T2-04 Phase 1/2/3/4 已接 dense1/2/4、variable sparse（任意 influence，含 >8）与 CPU fallback（均含 morph）。
- 默认 vertex-shader 路径仍只读 `MeshVertex` 前 4 influence；完整影响集需要 compute 或 CPU fallback。骨骼上限 64；变形后 bounds 由 T2-07 的可选 CPU 重算覆盖。

**参考**

- EG：`Deformations/Systems/SkinningDeformationSystem.cs:29/56/100-110`（`SkinWeights.Unlimited` → `SkinningSparseComputeKernel`）、`Deformations/Resources/SkinningComputeShader.compute` 的 `SkinningSparseComputeKernel`、`Deformations/Structs/BoneWeight.cs`。
- 本项目：D34/D38/D54/D55/D57，`docs/08-deformations.md`。

**已做（2026-11-23，Phase 1/2/3/4/5）**

- `EcsBatchDrawSource::setCpuSkinningEnabled` / smoke `--skin-cpu` 强制 CPU dense 1/2/4 LBS；CPU 路径同时应用 morph，结果写入完整 `MeshVertex` 与 position-only 缓冲。
- `ForwardRenderer` 在 CPU 模式下跳过 compute dispatch，但仍把 CPU deformed buffer 作为 draw 顶点输入；deformed/position buffer 使用 `BGFX_BUFFER_NONE` 以允许 CPU upload，切回 GPU 时自动重建 compute 写 buffer。
- 双后端 320×180 截图与 GPU 路径逐字节一致：skin hash `8B0C3173D1AB44BA57FBC1A0463671BD8CC0197BC9DA88463981838D063F45F6`，skin+morph hash `8BF8F9F76E4DEFD8223FA28EE6C0C67D831107ADD6174243B831F45E005E23C3`；已加入 CI 的 D3D11/Vulkan 用例。
- 单测覆盖 CPU 1/2/4 与 12 influence 混合、position-only 输出、`DeformationFrame` CPU 标记与数据落位；`ecs_graphics_tests` **211/15917**。
- `asset::BoneWeight` 保留前 8 个兼容 influence；glTF 将 `JOINTS_0..N/WEIGHTS_0..N` 写入可变 `skinInfluences/skinInfluenceRanges`，`buildSparseSkinData` 生成每 vertex `(first,last)` range 与 `(weight,joint)` 对。
- `DeformationLayout::allocateSparse` / `DeformationBuffer::copySparse` / renderer sparse storage buffer 按 source mesh 共享；`ecs_deform_skin.cs.sc` 以 `SKIN_SPARSE=1` 编译 `EcsDeformSkinSparse`，按 range 遍历并按权重和归一化；dense 1/2/4 路径与 hashes 不变。
- sparse smoke `--skin-sparse` 覆盖 GPU/CPU 与 D3D11/Vulkan；320×180 四组同 hash `628C0DBA5FE4CAA475AAD3FA4F53386F9074164848516DA01343DD6E48036FC2`，`skin_dispatches=1/0`；sparse+morph D3D11 GPU/CPU 同 hash `E9CD57A41A5EECE1CFEDA499DB30C2AD124664AE9E5A0844A954676FD4C9E7FD`。
- `--skin-sparse --skin-instances=1000` 在 D3D11 下仍合并为 **1 dispatch**，`resource-live live=0 leaked=0`；`gpu_memory` 约 1.05 GB（NVAPI 全局记账）。
- **Phase 4（2026-11-23）任意 influence**：`asset::Mesh` 新增 `SkinInfluence` / `SkinInfluenceRange` 可变长度数据；glTF 遍历 `JOINTS_0..N` / `WEIGHTS_0..N`（不再限制 2 组 8 influence），`BoneWeight` 保留前 8 作为兼容/vertex-LBS 数据。`maxSkinInfluences` 不再 clamp 到 8，`DeformationLayout::allocate` 不再拒绝 >8；GPU `EcsDeformSkinSparse` 已按 range 遍历，因此 12/更多 influence 直接复用既有 sparse kernel。`--skin-sparse-12`（12 influence，12 bones）在 D3D11 GPU/CPU 与 Vulkan 同 hash `681119D6EABBE277101FBB34E8EEFC2996B3D1A00EF2E23F0CA13652E80430FA`；`resource-live live=0 leaked=0`。单测覆盖 12 influence 的 sparse range、CPU LBS 与 allocation；glTF 单测覆盖 `JOINTS_2/WEIGHTS_2` 导入。

**关闭条件**

- dense 路径行为不变；variable sparse（5–8 及 >8）的 range/权重语义有单测，CPU fallback 可强制启用；默认 vertex-shader 仅前 4 influence 的限制已文档化。
- dense 路径双后端截图与 vertex-LBS 参考一致；variable sparse 的 GPU/CPU 截图逐字节一致（含 12 influence）；1000 实例压力测试记录显存/带宽；骨骼超限有明确 fallback/告警。

### T2-05 场景流式加载

**缺口**

- 第一年整场景导入 + sidecar 实例组；没有场景分块加载、卸载和引用计数。
- GPU batch/instance store 释放路径已有稳定性测试，但未与流式生命周期组合验证。

**参考**

- Unity Entities `SceneSystem`/SubScene 分块语义；EG `FrozenStaticRendererSystem.cs:20-39` 按 `SceneSection` 分组并写 `FrozenRenderSceneTag{SceneGUID, SectionIndex, HasStreamedLOD}`，`FrozenRenderSceneTagProxy.cs:16-27`；`RenderBoundsUpdateSystem.cs:56-73` 按 section 聚合 bounds。EG 资产注册/`RenderMeshArray` 生命周期留作资产级流式参考。
- 本项目：`docs/07-asset-pipeline.md`、`docs/04-batching-gpu-memory.md`；`$HBG/src/asset/scene_loader.*` 的整场景入口。

**已做（2026-11-23，Phase 1：实例分块流式）**

- 新增 `src/ecs_asset/scene_streaming.*`：`SceneChunk`/`SceneChunkDesc`、`loadSceneChunkFile`、`loadSceneChunkManifest`；manifest 格式 `{"chunks":[{"name":"...","sidecar":"..."}]}`，相对 sidecar 按 manifest 目录解析，重复 name 拒绝。
- `SceneStreamer` 支持 sync `load`/`loadFile`、async `requestLoad` + `poll`、`release` 引用计数；同一块重复 acquire 不重复导入；异步 worker 只读 sidecar/`.ecsinst`，提交在拥有 ECS World 的线程完成。
- 失败回滚：`importInstanceGroup` 增加可选 imported entities 输出；chunk 内任一 group 导入失败时销毁本 chunk 已创建实体，异步解析失败/取消不留下实体；修复后同一 name 可重试。
- 卸载销毁 chunk 实体；`DirtyObserver`/`extractDirty` 走既有 removal → `RetiredBatchSlot` → `BatchBuilder` release/复用路径。单测把 `RenderWorld` free-slot 复用与 `BatchTable` release 组合验证。
- 限制：当前流的是实例 chunk，mesh/material/texture 仍由场景级 `AssetRegistry` 共享且不按 chunk 释放；chunk 不允许自带 lightmap（场景级 lightmap），`lodGroups` 不随 chunk 流式；无后台优先级/取消任务池。
- 关闭条件满足：重复加载/卸载、异步失败回滚、1M 切换后 `resource-live live=0`；资产级流式与句柄引用计数留到后续 Phase。

**验证**

- `ecs_graphics_tests` 新增 manifest 解析/重复名拒绝、引用计数与 slot/BatchTable 复用、异步成功/失败 group 回滚/重试；当前 **211/15917**。
- smoke `--stream-test=N`：alpha → beta 两块各 N 实例；输出 `stream_switch chunks=2 instances=1000000 live_slots=1000000 batch_live=1000000`、`stream_cleanup entities=0 live_slots=0`；D3D11/Vulkan 1M 均 `resource-live live=0 leaked=0`。
- CI 新增 `stream-switch-1m-d3d11`/`stream-switch-1m-vulkan`。

**关闭条件**

- 支持分块加载/卸载、重复加载同一块、异步加载失败回滚；1M 实例流式切换后 `resource-live live=0`。
- 卸载不触发 use-after-free；batch/slot 回收与 `BatchTable` 稳定性测试组合通过。

### T2-06 完整 Inspector / 材质覆盖编辑 UI

**缺口**

- DebugUI Inspector 只读；材质覆盖编辑只有 JSON + 有限面板，没有完整属性编辑、校验、撤销/重做。
- 不规划 Unity 式 Editor；范围限定为应用内 DebugUI。

**参考**

- EG：`EntitiesGraphicsEditorTools.cs`、`EntitiesGraphicsStatsDrawer.cs`、`MaterialOverrideAsset.cs`。
- 本项目：D52，`docs/10-editor-debug-stats.md`。

**关闭条件**

- 应用内可编辑内建属性与已注册自定义属性；非法值/未注册属性有可见错误。
- 编辑走 DirtyTracker/增量迁移，不触发全量 GPU batch rebuild；JSON round-trip 保持。
- 编辑关闭或清空覆盖后，M11 材质基线 0 diff。

### T2-07 变形后 bounds

**缺口**

- 静态 bounds 不随 skin/morph 扩张；大变形可能被错误裁剪。EG 的默认行为也是静态 bounds，因此本项目把动态更新做成可选增强，而不是改变默认语义。

**参考**

- EG：`SkinnedMeshRendererBaking.cs:69` 直接使用 `authoring.localBounds` 写入 `RenderBounds`；`RenderBoundsUpdateSystem.cs:134-158` 只把 `RenderBounds` 按 `LocalToWorld` 变换为 `WorldRenderBounds`，且 `:179` 的 changed filter 只监听 `RenderBounds`/`LocalToWorld`；`Documentation~/mesh_deformations.md:64-66` 明确“Render bounds are not resized or transformed based on the mesh deformations”，且没有 frustum/occlusion culling。变形系统 `SkinningDeformationSystem.cs`/`BlendShapeDeformationSystem.cs` 只写 deformed vertex buffer，不写 bounds。
- 本项目：`docs/08-deformations.md`、`DeformationFrame::push`、`EcsBatchDrawSource`。

**已做（2026-11-23，可选 CPU 重算）**

- `DeformationFrame::push(..., cpuSkinning, computeBounds)` 在 `computeBounds` 时复用 `skinMeshCpu` 的最终 position（已包含 dense/sparse LBS 与 morph），扫描本实例的 deformed vertex range 得到 local AABB；结果放在 `DeformationAllocation::localBounds/boundsValid`。GPU deformation 路径也走这次 CPU 采样，所以 culling 使用的是当前帧 GPU 同等输入。
- `EcsBatchDrawSource::setDeformedBoundsEnabled(true)`（smoke `--skin-bounds`）把 `item.localBounds/worldBounds` 更新为变形后 bounds；`ForwardRenderer::render` 将 `updateDeformation()` 提前到 `buildDrawLists()` 之前，使 camera/motion/prepass 的 frustum cull 使用当前帧 bounds。默认关闭时 `WorldRenderBounds`/DrawItem bounds 保持原静态值，基线不变。
- 变形 bounds 生效时临时禁用 batch command path，避免 `RenderWorld` 的静态 `WorldRenderBounds` 通过 batch compaction 绕过逐实例 bounds；skinned/OIT 仍逐实例绘制。该路径只更新渲染 culling 的 local/world bounds，不回写 ECS `WorldRenderBounds`，也不做 GPU readback。
- 大变形回归场景：`--skin-bounds-test` 将 1-bone skin 平移到 x=20，并让相机对准 x=20；静态 bounds 在原点。无 `--skin-bounds` 时 `visible_instances=0`；启用后 `visible_instances=3`、`skin_bounds=3`，D3D11 GPU/CPU 与 Vulkan 截图同 hash `9B69A19D8E8E7913C7117C5CADF5970F6EC1948A07815EFF0877B1AE5F01783D`（空白基线为 `6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93`）。
- 开销：3 实例测试 `skin_bounds_ms=0.003`；1000 instances（每实例 6 顶点）GPU skin + CPU bounds 最终帧 `skin_bounds_ms=0.575`（测量包含为 bounds 强制执行的 CPU LBS）。默认关闭无此开销。

**关闭条件**

- 可选 bounds 策略已提供；默认关闭时静态 bounds 路径 0 diff。
- 大变形测试无错误裁剪；1000 实例开销已记录；CPU 路径与 GPU 路径同 hash。
- GPU 端 bounds 计算/异步 readback 未做；若未来要求完全 GPU-driven bounds，再单独评估。


### T2-08 场景视图 draw modes

**状态**

- `frozen`。Unity SceneView/Editor 不在本项目范围（C04/无 Unity Editor）；只保留应用内 debug draw mode 的等价项。
- 不将 Unity SceneView shader/draw mode 写成 TODO；需要时在 DebugUI 增加明确的应用内模式。

## 4. M13+ 系统候选

以下项目已在 `renderer/docs/m12-checklist.md` 登记，不在本清单重复展开；进入第二年时按 A/B 台账的关闭条件执行。

| 台账 ID | 项目 | 目标 |
|---|---|---|
| A04 | Reflection Probe v2：realtime capture/atlas/planar/hierarchy | M13 |
| A05 | Volumetric Fog v2：3D VBuffer/local volumetrics/atmosphere | M13 |
| A08 | FrameSettings per-camera / Volume 栈 | M13 |
| B02 | Cookie atlas v2 | M13 |
| B03 | Cached area shadow v2 | M13 |
| B04 | Decals v2（4RT/layers/forward decals） | M13 |
| B05 | 后处理 v2（physical DOF/MB/Bloom/SMAA/TAAU） | M13+ |
| B06 | Sky/IBL v2（cubemap/BSDF/clouds/backplate） | M13 |
| B08 | 256 lights 研究 | 128 稳定后 |
| B09 | Transparent prepass/MV/distortion | M13+ |
| B10 | MSAA deferred / partial prepass | M13+ |
| B11 | Dynamic resolution 调度 | M13+ |

## 5. 冻结项（不是 backlog）

| ID | 冻结项 | 原因 |
|---|---|---|
| C01 | DXR / RT shadows / RTGI / RTAO / path tracing | bgfx 不暴露 DXR/Vulkan RT |
| C02 | Async compute / async light-list | bgfx 单队列 |
| C03 | HDR output / swapchain sRGB | bgfx/GLFW 无标准路径 |
| C04 | Unity Lightmap/APV/Volume/DecalProjector 资产与烘焙 | 依赖 Unity 编辑器/烘焙 |
| C05 | bindless / descriptor indexing / mesh shader / VRS / D3D12 | bgfx 抽象不提供 |
| C06 | Disc real-time LTC | HDRP 亦标注 real-time unsupported |
| C07 | GPU shadow atlas packing | HDRP 本身没有 GPU atlas packing |
| C08 | 无条件 29 Lit variants | 依赖 A02，材质未落地前冻结 |

## 6. 建议顺序

1. **T2-01**：Phase 1/2a/2b 已完成，单 layout 上限 16MiB / 1,048,576 自定义 vec4，单页 512MiB；后续只在需要超过 512MiB/batch 时再评估多纹理。
2. **T2-03**：slot/entity index include/exclude、蒙皮拾取/轮廓、框选与逐 submesh 已接；后续只剩 alpha-clip 拾取、层级传播和 GPU ID instancing 合并。
3. **T2-04**：dense + variable sparse（含 >8）+ CPU fallback 已接；T2-07 可选 deformed bounds 已接。
4. **T2-02**：先做 LPPV/sidecar；APV 等待 C04 重新决策。
5. **T2-05**：Phase 1 实例分块流式已接（manifest/异步/引用计数/1M 切换）；T2-06/T2-08 按内容制作与工具需求排期。

## 7. DoD

- 原实现/HDRP 源码 `file:line` 已记录，且与本项目当前实现差异已说明。
- 新功能有开关、fallback、D3D11/Vulkan 验证、资源泄漏检查；关闭时 M12 基线 0 diff。
- 单元测试/截图/性能数据写入 `docs/12-testing-benchmarks.md`；边界状态回填 `renderer/docs/m12-checklist.md`。
- 若关闭 C 类冻结项，先更新 `docs/14-risks-decisions.md`，再开始实现。
