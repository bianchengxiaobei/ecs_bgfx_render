# 11 hdrp-bgfx 改造清单

## 1. 策略

**fork hdrp-bgfx 到新项目的 `renderer/`**，在新项目内修改；不采用“外挂适配层 + patch”。

原因：

- 需要修改 `ForwardRenderer` 的每个 pass 和 shader；外挂适配无法覆盖。
- 需要修改材质/uniform/IDL/变体系统。
- 单人开发，fork 比维护 patch 简单。
- 旧 `RenderScene` 路径必须保留，作为回归参考。

基线：

- `$HBG` commit `5e74621fb6bbfa5ad56fd1785569a192a85dfad6`。
- 工作区有未提交改动（M9–M11 相关）；M0 已复制并记录 `git diff` 到 `renderer/BASELINE.md` 与 `renderer/baseline/`。
- 新项目的 `renderer/` 不自动跟踪上游；每次同步上游需手动 merge，并用 hdrp-bgfx 原有 `ctest` 回归。

### 1.1 M0 已完成的 renderer 构建层改动

这些改动只服务于“作为子目录构建”，不改变渲染行为：

| 文件 | 改动 | 原因 |
|---|---|---|
| `renderer/CMakeLists.txt` | 新增 `HBG_ROOT_DIR="${CMAKE_CURRENT_SOURCE_DIR}"` | 顶层项目 `add_subdirectory(renderer)` 后 `CMAKE_SOURCE_DIR` 指向 `ecs-graphics`，不能再用于 renderer 根目录 |
| `renderer/CMakeLists.txt` | 新增 `option(HBG_BUILD_SHADERS "Compile HBG shader variants" ON)`；`hbg_shaders` target 仅在开启时创建/依赖 | 本机 DXBC `forward.fs` 的 `-O 3` 单变体约 8 分钟；M0 使用预生成 `shaders/build`，避免 C++ 构建被 shader 编译阻塞 |
| `renderer/CMakeLists.txt` | `hbg_shaders` 关闭时打印 `using prebuilt shaders .../shaders/build` | 明确运行时 shader 来源 |
| `renderer/tests/CMakeLists.txt` | `HBG_PROJECT_ROOT`、`hbg_idl_check` 的 root 从 `${CMAKE_SOURCE_DIR}` 改为 `${HBG_ROOT_DIR}` | 测试/IDL 必须指向 `renderer/` 而不是顶层项目 |

`HBG_BUILD_SHADERS=OFF` 时不会创建 `hbg_shaders` target，也不会给 `hbg_app` 添加依赖；`renderer/shaders/build` 必须完整存在（M0 已从基线复制 518 个二进制）。

## 2. 改动原则

1. 新逻辑优先放在 `src/ecs*`；`renderer/` 只加“数据源 + instanced pass + 属性 fetch”接口。
2. 旧 `DrawList::build(scene, ...)` 路径保留；ECS 路径通过 `EcsDrawSource` 接入。
3. 所有 renderer 改动都要有：
   - 原 hdrp-bgfx 场景的截图回归（static scene）；
   - D3D11/Vulkan 双后端；
   - `ctest` + `hbg_idl_check`。
4. 行号会漂移；以符号名/函数名为准，文档中的行号是基线。

## 3. 逐文件改动

### 3.1 `src/render/scene/render_object.h`

现状：`RenderObject` 只有 mesh/world/prev/bounds/sorting/lightLayerMask（`:11-21`）。

改动：

```cpp
struct RenderObject {
    // 现有
    std::string name;
    uint32_t meshIndex;
    Mat4 world;
    Mat4 prevWorld;
    Bounds worldBounds;
    // 新增（ECS 路径可不用，但保持结构可表达）
    uint32_t materialIndex = UINT32_MAX; // 覆盖 submesh 材质
    uint32_t filterIndex = 0;
    uint8_t  lodIndex = 0;
    uint32_t instanceSlot = UINT32_MAX;
    uint32_t propertyLayoutId = 0;
    bool enabled = true;
    bool isStatic = false;
    bool depthSorted = false;
};
```

目的：支持 ECS 实体映射到 renderer 数据；旧路径 materialIndex 默认 `UINT32_MAX` 时仍用 submesh 材质。

### 3.2 `src/render/culling/draw_list.h/.cpp`

现状：`DrawList::build` 遍历 `scene.objects`，逐 submesh，视锥剔除，`std::stable_sort`，按 stateKey 分批（`:31-149`）。

改动：

1. 新增 `EcsDrawSource` 接口（见 `docs/02-architecture.md` §6.6）；`DrawList` 增加 `buildFromSource(const EcsDrawSource&, view, desc)`。
2. 保留 `build(scene, ...)`；ECS 路径不复制 `DrawItem` 到多个列表。
3. 批次 key 扩展：material override、filter/state、LOD、property layout。
4. 排序：短期 `std::stable_sort`；M4 换并行基数排序（参考 EG `DrawBinSort`，`DrawCommandGeneration.cs:1217-1389`）。
5. 透明排序键保持 hdrp-bgfx 语义（`sort_key.*`）。

### 3.3 `src/render/passes/forward_renderer.h/.cpp`

现状：每帧 `render()`（`:6030`）→ `buildDrawLists`（`:2808-2880`）→ 7 个 DrawList；只有 Forward/Shadow 实例化；其他 pass 逐 item（`:5232, 5281, 5390, 5454`）。

改动：

1. 增加 `setDrawSource(EcsDrawSource*)`；`render()` 在 source 存在时从 source 构建命令，不遍历 `scene.objects`。
2. `buildDrawLists` 保留旧路径；新增 `buildEcsDrawLists`（或直接由 source 提供 per-pass 命令）。
3. 所有 pass 增加 instanced 变体：
   - `PrepassInstanced`、`GBufferInstanced`、`MotionVectorsInstanced`、`ForwardUnlitInstanced`；
   - `ShadowInstanced` 扩展属性布局；
   - `ForwardInstanced` 支持属性布局/prevWorld（按需）。
4. per-batch 实例范围：`Encoder::setInstanceDataBuffer(buffer, start, count)`；当前 `drawForwardBatch` 从 transient `InstanceData` 改为持久 buffer range。

当前状态（M2/M3）：`DrawList::buildFromSource`、`ForwardRenderer::setDrawSource`、Forward opaque、prepass、GBuffer/deferred、motion vectors、Shadow caster、逐实例透明与 ForwardOnly/Unlit 已实现；`m_gbufferDrawList` 非空时允许 source deferred，否则回退 forward。`RenderFilterSettings` 通过 `BatchTable::internFilter` 写入 `BatchKey.filterIndex`，source/reference DrawList 应用 light layer/shadow/motion filter。source 模式暂时禁用 GPU shadow culling/indirect，使用 CPU shadow 剔除。prepass/GBuffer 复用 `forward_instanced.vs`；motion 新增 `motion_vectors_instanced.vs`，复用 `motion_vectors.fs`；unlit 新增 `forward_unlit.fs`，复用 `forward.vs`/`forward_instanced.vs`。
5. `submitIndirect` 路径：可选（模式 B），复用 shadow GPU path（`:1941-2000, 4513-4571`）。
6. `supportLightLayers` 不再阻止实例化：把 light layer 放入 batch key/实例属性（第一年按 layer 分批）。
7. 修复 `drawForwardBatch` 对所有 pass 都用 `ForwardInstanced` 的问题：按 `ShaderPass`/material pass mask 选择程序。
8. 增加统计：draw call、实例数、材质绑定数、per-pass 可见数；扩展 `FrameDiagnostics`。当前 `FrameDiagnostics` 增加 `opaqueInstances`，按 source persistent `instanceCount` 汇总可见实例，供 1M Gate A 基准验证。
9. 透明：保持逐 item 排序；source 将透明 batch 展开为单实例 DrawItem，逐项绑定持久 range；后续大规模透明可改为 batch 内实例排序。
10. `EcsBatchDrawSource::rebuild` 对 opaque-only 场景跳过 transparent slot 扫描；组合基准中显式 `DirtyTracker::mark` 与 `EcsBatchBuilder::update` 的 offset/batch 去重改为 vector + sort，避免 10k 动态 slot 的哈希开销。

### 3.4 `src/render/material/material_system.h/.cpp`

现状：`GpuMesh`/`GpuMaterial`/`MaterialSamplers`；材质 uniform 仅 `baseColorFactor/metallicRoughness/emissiveFactor`（`material.idl:1-5`）；variant 位在 `:146-162`。

改动：

1. `GpuMaterial` 增加 `propertyLayoutId`、材质属性 buffer/offset、可能的材质数据索引。
2. 材质属性 uniform 扩展（或新增 `InstanceUniforms`）：per-instance 属性 offset/布局。
3. 材质覆盖资产：从 JSON/asset 生成 `GpuMaterial` + variant。
4. 材质数过多时：材质数据 buffer/纹理数组（M6 视性能决定）。
5. 保持 `scene.materials` 旧路径兼容。

### 3.5 `src/shader/shader_key.h`、`shader_library.h/.cpp`

改动：

1. `PassId` 新增：`ForwardInstancedProps`、`ForwardUnlit`、`ForwardUnlitInstanced`、`PrepassInstanced`、`GBufferInstanced`、`MotionVectorsInstanced`、`ShadowInstancedProps`、`Picking`、`PickingAlphaClip`、`PickingInstanced`、`PickingAlphaClipInstanced`、`OcclusionCull`。
2. `ProgramKey` 增加 `propertyLayoutId`（或编码进 `materialKey/pipelineKey` 的高位）。
3. `ShaderLibrary::program` 支持新 pass/variant；`createProgram` 支持新 shader 文件。
4. 保持旧 pass 映射不变；新 pass 缺失时回退逐 item。

### 3.6 `src/gfx/buffer.h/.cpp`、`encoder.h/.cpp`

现状：`BufferType` 支持 Vertex/Index/DynamicVertex/DynamicIndex/Storage/StorageVertex/Indirect（`buffer.h:12-20`）；`Buffer::update` 支持 Dynamic/Storage（`buffer.cpp:217-252`）；`Encoder::setInstanceDataBuffer(BufferHandle, start, count)` 已存在（`encoder.cpp:228-260`）；`submitIndirect` 已存在（`:282`）。

改动：

1. 增加实例 buffer 的辅助类型/注释：`StorageVertex` 用于持久实例数据；`DynamicVertex` 用于 CPU 更新。
2. `Buffer::update` 增加多区间批量更新辅助（或上层合并后调用）。
3. 增加 frames-in-flight 的上传 ring（可在 `ecs_render/upload.*` 实现，不必改 `Buffer`）。
4. 明确 `BGFX_BUFFER_COMPUTE_WRITE` 的 buffer 不能 CPU update（`buffer.cpp:227-230`）；compute 写入走独立 buffer。
5. 不新增图形阶段 storage buffer API（bgfx 不支持）。

### 3.7 `src/asset/gltf_loader.*`、`scene_loader.*`

改动：

1. 保留现有 glTF → `RenderScene` 路径。
2. 新增 `EcsSceneImporter`（在 `src/ecs_asset/`，不属于 renderer）读取 glTF + sidecar + `.ecsinst`。
3. `asset::Mesh` 扩展 skin/morph 数据（`mesh.h`）。
4. sidecar 扩展 `ecs` 节点（见 `docs/07-asset-pipeline.md`）。
5. 旧 sidecar 字段保持不变。

### 3.8 `src/app/application.h/.cpp`

改动：

1. `Application::frame`（`:394-450`）在 `m_forwardRenderer.render` 前调用 ECS world update/extraction/culling。
2. 新增 CLI：`--ecs`、`--ecs-scene`、`--ecs-bench`、`--ecs-visible-target`、`--ecs-stats`。
3. DebugUI 增加 ECS 面板/Inspector。
4. 截图/回归命令保持兼容。

### 3.9 `src/app/debug_ui.*`

改动：

1. 新增 ECS stats/Inspector/材质覆盖面板。
2. 新增调试题材选择（visible/lod/batch/hiz/picking）。
3. 保持旧面板。

### 3.10 `src/render/debug/debug_display.*`

改动：

1. 新增 `EcsVisible`、`EcsLod`、`EcsBatch`、`EcsHiZ`、`EcsPicking` 等模式。
2. 与 `--debug-view` 解析对接。

### 3.11 `CMakeLists.txt`、`cmake/Dependencies.cmake`

改动：

1. 新增目标：
   - `hbg_ecs`、`hbg_ecs_asset`、`hbg_ecs_render`、`hbg_ecs_deform`、`hbg_ecs_occlusion`、`hbg_ecs_lighting`、`hbg_ecs_debug`
   - `hbg_ecs_tests`
   - `ecs_graphics` app
2. entt：优先本地 `E:\Learn\entt`（`ECS_GRAPHICS_ENTT_DIR` cache 变量），否则 FetchContent 3.13.0。
3. 新 shader：扩展 `shaders/manifest.json` + `tools/shader_build.py`；新增 instanced pass 文件。
4. 测试：`tests/CMakeLists.txt` 增加新测试目标；保留旧 doctest。
5. `hbg_app` 可拆分为库，供新 app 链接；避免复制 renderer 源文件。

### 3.12 Shader 文件

| 文件 | 改动 |
|---|---|
| `shaders/passes/forward_instanced.vs.sc` | 扩展属性/prevWorld |
| `shaders/include/motion_varying_instanced.def.sc` | 新增：`i_data0..7` + motion varyings |
| `shaders/passes/prepass_instanced.vs.sc` | 不新增；`prepassInstanced` manifest 条目复用 `forward_instanced.vs.bin` |
| `shaders/passes/gbuffer_instanced.vs.sc` | 不新增；`gbufferInstanced` manifest 条目复用 `forward_instanced.vs.bin` |
| `shaders/passes/motion_vectors_instanced.vs.sc` | 已新增；读取当前/上一帧 world，复用 `motion_vectors.fs.bin` |
| `shaders/passes/shadowcaster_instanced.vs.sc` | 扩展属性（alpha clip 需要） |
| `shaders/passes/forward_unlit.fs.sc` | 新增：直接输出 baseColor/alpha；`forwardUnlit`/`forwardUnlitInstanced` 复用 `forward.vs`/`forward_instanced.vs` |
| `shaders/include/instance_properties.sc` | 生成/新增属性读取 |
| `shaders/lighting/*.sc` | per-instance 属性优先/材质回退、lightmap/SH |
| `shaders/passes/deformation.*.sc` | 变形顶点路径 |
| `shaders/passes/picking*.sc` | entity ID；`picking_alpha` 做 base alpha/cutoff 裁剪；`picking_instanced`/`picking_alpha_instanced` 合并 ID draw |
| `shaders/passes/occlusion_cull.cs.sc` | Hi-Z |
| `shaders/manifest.json` | 新 pass/variant |

## 4. 回归要求

每次 renderer 改动：

1. `ctest --preset vs2022-debug` 通过（旧测试）。
2. `py -3 tools/idl_gen.py --check` 通过。
3. shader build 通过（D3D11/Vulkan）。
4. 旧 `RenderScene` 场景（例如现有 m28/Uffizi）截图与基线一致（允许既有已知差异）。
5. 新 ECS 场景截图/功能测试通过。
6. D3D11/Vulkan 双后端。

## 5. 上游同步

- `renderer/` 是 fork，不自动 rebase。
- 上游改动按需手动合并；合并后重跑 `ctest`/截图。
- 所有差异记录在 `renderer/BASELINE.md` 与本文档。

## 6. 参考

- `$HBG/CMakeLists.txt:1-263`
- `$HBG/cmake/Dependencies.cmake:1-113`
- `$HBG/src/render/passes/forward_renderer.cpp:2042-2200, 2808-2880, 4470-4571, 4573-4661, 5232-5562, 6030-6250`
- `$HBG/src/render/culling/draw_list.cpp:31-149`
- `$HBG/src/render/material/material_system.cpp:82-188`
- `$HBG/src/shader/shader_key.h:8-132`
- `$HBG/src/gfx/buffer.cpp:100-252`
- `$HBG/src/gfx/encoder.cpp:221-292`
- `$HBG/src/app/application.cpp:394-450`
- `$HBG/build/vs2022/_deps/bgfx-src/src/config.h:533-537, 604-606, 614-615`

