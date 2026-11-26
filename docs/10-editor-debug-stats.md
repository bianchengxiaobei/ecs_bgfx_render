# 10 统计、调试与编辑器

## 1. 目标

提供与 Entities Graphics 的 `EntitiesGraphicsStats`/`EntitiesGraphicsStatsDrawer` 等价的可观测性，以及本项目需要的 ECS Inspector/材质覆盖编辑/调试题材。第一年不做 Unity 式 Editor，全部走 DebugUI/CLI/JSON。

## 2. 统计

### 2.1 数据结构

```cpp
struct PerThreadStats {
    uint32_t chunksTotal;
    uint32_t chunksAnyLod;
    uint32_t chunksInstancesProcessed;
    uint32_t chunksFullyIn;
    uint32_t instanceTests;
    uint32_t lodTotal;
    uint32_t lodNoRequirements;
    uint32_t lodChanged;
    uint32_t lodChunksTested;
    uint32_t renderedEntityCount;
    uint32_t drawCommandCount;
    uint32_t drawRangeCount;
};

struct RenderStats {
    // 汇总
    PerThreadStats totals;
    uint32_t batchCount;
    uint64_t bytesGpuMemoryUsed;
    uint64_t bytesGpuUploadedCurrent;
    uint64_t bytesGpuUploadedMax;
    float cameraMoveDistance;
    // 新增
    uint32_t viewCount;
    uint32_t visibleInstances;
    uint32_t culledInstances;
    uint32_t occludedInstances;
    uint32_t uploadRangeCount;
    float extractionMs;
    float cullingMs;
    float sortMs;
    float uploadMs;
    float drawSubmitMs;
};
```

参考：`$EG/Unity.Entities.Graphics/EntitiesGraphicsStats.cs:7-236`（每线程/汇总字段）、`EntitiesGraphicsSystem.cs:704-746`（ComputeStats）。

### 2.2 采集点

| 阶段 | 采集内容 |
|---|---|
| RenderExtraction | 处理实体数、dirty 数、结构性变更数、耗时 |
| BatchTable | batch 数、创建/销毁数、GPU 内存 |
| Upload | 上传字节、区间数、耗时 |
| Culling | view 数、chunk/batch 测试、实例测试、可见/遮挡数、耗时 |
| Sort/DrawCommand | 命令/range/bin 数、排序耗时 |
| Picking | request/readback 状态、ready slot |
| Renderer | draw call、pass 数、材质绑定数、GPU timer（若可用） |

> 进展（2026-11-20）：`src/ecs_debug/stats.*`、`--ecs-stats[=N]`、`--stats-ui` 与 DebugUI “Entities Graphics” 面板已落；非 cull-bench 路径的 chunk 统计回退到 active batch 数。
>
> 进展（2026-11-21）：`ForwardRenderer::FrameDiagnostics` 新增 `ecsOcclusionActive/Pending/Size/Tested/Occluded`；smoke `buildStats` 将 Hi-Z 遮挡数写入 `occludedInstances`，DebugUI 的 Visible/culled/occluded 行可直接显示。`--hi-z` 控制启用；`--hi-z-scene` 为验证场景。DebugUI 新增 “Hi-Z occlusion” 开关和 tested/occluded/readback 状态；`DebugDisplayMode::HiZ` 可全屏显示 `ecs.hiZDebug` max map（`--debug-view=hi-z` / `--hi-z-view`）。
>
> 进展（2026-11-22）：`FrameDiagnostics` 新增 `ecsPickRequested/ReadbackPending/Ready/Slot`；DebugUI 增加 Picking 状态行与独立 “Entity Inspector” 窗口。smoke 支持 `--pick=x,y`（归一化）、`--select=slot` 和左键点击；Inspector 显示 slot/entity、LocalToWorld position、WorldRenderBounds、MaterialMeshInfo、filter、LOD、skin 与渲染 tag。当前只读。
>
> 进展（2026-11-26）：`FrameDiagnostics::probes` 新增 reflection probe 调试数据；DebugUI “Rendering” 增加 “Reflection probes” 开关（对应 HDRP `showReflectionProbe`），并列出 loaded/selected、array 尺寸/mip、sky fallback 与每个探针的 slot/importance/priority/volume/visibility/influence/effective intensity/maxMip/fade/weight/multiplier/rough/blend。Phase 4A 增加 mode/realtime/cubeResolution/timeSlice/render count 与 capture due/pending/remaining steps；Phase 4B 增加实时捕获摘要（probe、分辨率、已完成面数/6、readback pending），Phase 4C 增加 per-face `opaque/transparent/lights` 计数，Phase 4D 增加 `shadowed/cookie` 计数，Phase 4E 增加 `shadowReq`（capture 独立 shadow atlas 的 request 数），Phase 5A 增加 array `layers` 与 `atlas_slots`（Phase 5A 时 4 层中 2 层 oct atlas 已上传）；Phase 5B 增加 `atlas_pad=16/3`（texel padding / mip padding）；Phase 5C 增加 `gpu_atlas=on/off` 与 GPU ready 后的 `atlas_slots` 计数；Phase 5D source mip chain 通过 `capture source mips=N` 日志暴露；Phase 5E 的 realtime capture 行增加 `gpu-direct`/`readback-pending` 与 `source_mips`，并记录 GPU direct 不分配 capture readback；Phase 6A 起 array 为 6 层（4 层 equirect + 2 层 oct atlas，每层 2 个 region），`selected` 最多 4 个 active probe，DebugUI 的 `layers`/`atlas_slots` 显示 packed 布局。没有 atlas 像素 overlay，HDRP `displayReflectionProbeAtlas` 依赖 atlas debug view，仍留待后续。

### 2.3 DebugUI

- 在 hdrp-bgfx 的 DebugUI 中新增 “ECS Graphics” 面板：
  - Batch/Instance/Visible/DrawCommand
  - CPU 阶段耗时
  - GPU 内存/上传
  - 缓存命中/脏更新
  - 当前选中实体的详情
  - Reflection probe 开关、array 摘要、每个探针的 HDRP priority/fade/effective intensity、realtime capture 调度状态与六面捕获/readback 进度
- 参考：`$HBG/src/app/debug_ui.h/.cpp`、`$HBG/src/render/passes/forward_renderer.h:41-118`（FrameDiagnostics）。
- EG 参考：`EntitiesGraphicsStatsDrawer.cs:31-53`（OnGUI 布局）。

> 进展（2026-11-20）：`debug_settings.h` 已支持 ForceInstanceDataUpload（一帧）；`RecreateAllBatches` 预留。

### 2.4 命令行输出

- `--ecs-stats`：每 N 帧输出一行 CSV/日志。
- `--ecs-bench`：固定相机轨迹/固定帧数，输出 avg/min/max CPU 阶段与 GPU 帧时间。
- 与 hdrp-bgfx 的 `--render-test` 兼容。

## 3. Entity Inspector

### 3.1 选中

- 通过 Picking pass 获得 entity（见 `09`）。
- DebugUI 显示：
  - Entity ID、名字、所属 batch、slot；
  - LocalToWorld、RenderBounds、WorldRenderBounds；
  - MaterialMeshInfo、RenderMeshArray、材质；
  - RenderFilterSettings、LOD 级别/距离、Static/Frozen；
  - 属性组件列表与值；
  - 变形索引、Lightmap/SH。
- 允许编辑：
  - Transform（写回组件 + 标脏）；
  - 材质属性（写回组件 + 标脏）；
  - Filter（结构性变更）；
  - 启用/禁用 rendering。

### 3.2 批量选择

- M10 首版只做单选；T2-03 已接 slot 级 include/exclude，框选和实体索引语义仍待做。

### 3.3 当前实现（2026-11-22）

- 点击/`--pick=x,y` 通过 Picking pass 得到 `RenderWorld` slot，再映射到 `entt::entity`；`--select=slot` 可直接选中。
- DebugUI 独立 “Entity Inspector” 窗口显示 slot/entity、batch/slot-in-batch、LocalToWorld position、WorldRenderBounds、MaterialMeshInfo、RenderFilterSettings、LODRange、SkinAssetHandle 和 static/frozen/per-instance-culling/depth-sorted/disabled tag。
- T2-06 已补：Position、RenderFilterSettings、Rendering enabled、当前实体材质属性（含已注册自定义属性增删）可写回；`registry.patch`/显式 slot mark 后走 `extractDirty` + `EcsBatchBuilder::update` + `EcsBatchDrawSource::rebuild`。完整 Mat4 rotation/scale、层级和材质资产替换仍不做。

## 4. 材质覆盖编辑

- JSON 导入/导出（`materialOverrides`，见 `07`）：`loadMaterialOverrides` / `saveMaterialOverrides` 与 `materialOverridesToJson` 可 round-trip。
- DebugUI（`--stats-ui --material-editor`）：
  - 列出当前 override，可新增/删除；
  - 按 `MaterialPropertyRegistry` 列出内建与已注册自定义属性（lightmap/SH 等内部属性不可编辑）；属性 checkbox 控制是否写入 typed 组件；支持 1–4 分量值编辑与按名添加；未注册/不可写/分量数/非有限值显示错误；
  - `Apply to Selected` / `Clear Selected` 修改选中实体，`Apply to All` / `Clear All` 修改场景实体；
  - 每次应用标记 slot `Property | Structural`，走 `extractDirty` + `EcsBatchBuilder::update` + `EcsBatchDrawSource::rebuild`；属性增删由 batch key/layout 变化迁移并重新生成 GraphicsArchetype、batch 和 instance property layout，不做全量 rebuild；
  - `Save JSON` / `Reload JSON` 使用面板路径；保存/重载都走 registry 校验；`--material-overrides-out=path` 可在启动时导出；`--material-overrides-clear` 验证清除后回到无覆盖基线。
  - `--material-overrides-runtime` 跳过导入期应用，在首次 extraction 后应用并走同一增量迁移路径，用于验证运行时布局变化。
- T2-06 面板支持 64 步 undo/redo；`applyMaterialOverride` 先整体校验再写入，并用 `MaterialOverridePropertyRecord` 只清实际覆盖的 typed 属性，保留 lightmap/SH。仍不做完整 ShaderGraph 式编辑、不克隆/替换 base material、不自动生成 shader 变体；variant 仍由 base material 的 normal/mask/alpha/double-sided/transparent 状态决定。
- 清除回归：`material-baseline-*` 与 `material-clear-*` D3D11/Vulkan 同 hash `41CB8C00C5355FD057727645101FD9B05BB8847CB802D3EF5F7671771BBAA215`，`ecs_batches=1`。

## 5. 调试题材/视图

新增/复用 Debug 视图：

| 视图 | 内容 |
|---|---|
| `ecs-visible` | 可见实例（绿）/被剔除（红）/被遮挡（蓝） |
| `ecs-lod` | LOD 级别颜色 |
| `ecs-batch` | batch 颜色/ID |
| `ecs-hiz` | Hi-Z mip/遮挡结果 |
| `ecs-picking` | entity ID 可视化 |
| `ecs-overdraw` | 实例数/批次热力（可选） |

- 参考 hdrp-bgfx 的 `DebugDisplayMode`/`debug_display.*` 与 `--debug-view`。
- EG 参考：`Occlusion/Masked/Visualization/DebugView.cs`、`OcclusionDebugRenderSystem.cs`。

## 6. Profiling

- CPU：`Profiler`/`Tracy`/自建 scope；阶段 marker 与 hdrp-bgfx 的 `hbg::Profiler` 对齐。
- GPU：沿用 hdrp-bgfx 的 GPU timer/diagnostics；可选 RenderDoc 捕获。
- 每帧输出（可选）：
  - extraction/culling/sort/upload/drawSubmit
  - visible/total/draw commands
  - memory/upload bytes
- 参考：`$HBG/src/core/profiler.*`、`$HBG/src/app/backend.*`（GPU timer）。

## 7. 验收

- DebugUI 能显示 1M 场景的 batch/visible/draw 统计；数值与日志/单元测试一致。
- 选中实体后 Inspector 显示正确；编辑 Transform/属性后下一帧生效。
- 材质覆盖 JSON 导入后视觉正确；重新导出可复现。
- 调试图层 D3D11/Vulkan 截图一致（或差异有解释）。
- `--ecs-bench` 输出稳定，可用于 Gate 验收。

## 8. 参考代码

- `$EG/Unity.Entities.Graphics/EntitiesGraphicsStats.cs:7-236`
- `$EG/Unity.Entities.Graphics/EntitiesGraphicsStatsDrawer.cs:19-53`
- `$EG/Unity.Entities.Graphics/EntitiesGraphicsEditorTools.cs:1-38`
- `$EG/Unity.Entities.Graphics/Occlusion/Masked/Visualization/DebugView.cs`
- `$EG/Unity.Entities.Graphics/Occlusion/OcclusionDebugRenderSystem.cs`
- `$EG/Editor/MaterialOverrideAssetEditor.cs`、`MaterialOverrideEditor.cs`
- `$HBG/src/app/debug_ui.h/.cpp`
- `$HBG/src/render/debug/debug_display.h`
- `$HBG/src/render/passes/forward_renderer.h:41-118`
- `$HBG/src/core/profiler.h/.cpp`
