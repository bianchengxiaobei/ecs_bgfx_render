# ecs-graphics

在 C++20 中用 **entt** 重建 Unity **Entities Graphics 1.0.16** 的运行时能力，并以 **hdrp-bgfx** 作为渲染后端的新项目。

> 当前状态：**M0 已完成**；M1 已收口；M2 已实现持久实例 buffer/上传、BatchTable、DirtyTracker、增量 EcsBatchBuilder 与 EcsDrawSource；ForwardRenderer 已用持久 buffer 实例化 forward opaque、prepass、GBuffer/deferred、motion vectors、shadow caster、逐实例透明与 ForwardOnly/Unlit，并接入 BatchFilterSettings（light layer/shadow/motion filter）（deferred、motion、unlit 在 D3D11/Vulkan，forward/transparent 在 Vulkan 的截图与参考一致）。
> 项目可构建，`hbg` / `hbg_tests` / `ecs_graphics_tests` 可运行，D3D11 + Vulkan 的 `gfx-test` 与 `render-test` 已通过。
> 后续实现严格按照 `docs/` 中的文档和 `docs/13-milestones.md` 的检查单逐步推进。

## 基线

| 项目 | 路径 / 版本 |
|---|---|
| 对齐目标 | `E:\Learn\com.unity.entities.graphics`（com.unity.entities.graphics 1.0.16） |
| 渲染后端基线 | `E:\Learn\hdrp-bgfx`，commit `5e74621fb6bbfa5ad56fd1785569a192a85dfad6`（工作区有未提交改动，已随源码复制到 `renderer/`，diff 见 `renderer/baseline/`） |
| ECS | entt 3.13.0（本地 `E:\Learn\entt`，可离线 FetchContent） |
| 语言 / 构建 | C++20 / CMake 3.24+ / VS2022 / Windows |
| 图形后端 | bgfx，D3D11 + Vulkan |

## 已确定的目标与约束

- **功能对齐**：对齐 Entities Graphics 的运行时功能，不做 Unity API、Unity Shader、URP/HDRP 资产、Editor/SubScene/Baker 的兼容。
- **规模**：场景总实体数 **1,000,000**；同屏可见实例通常远小于 1M；目标 **主流桌面 GPU / 1080p / 60fps**。
- **输入**：glTF + `.hdrp.json` sidecar；1M 实例使用 sidecar 的二进制实例组，不依赖 glTF 节点数量。
- **渲染器改动**：允许修改 hdrp-bgfx 的渲染器、Shader、数据结构和构建。
- **人力 / 时间**：单人，先按 12 个月做“功能齐备的 beta”，完整全量按 15–18 个月预算。
- **第一年必须覆盖**：T0 + 蒙皮/BlendShape、Lightmap/SH、遮挡剔除、拾取/选中/编辑器、冻结静态/材质覆盖/调试。
- **实现原则**：不逐文件翻译 Entities Graphics 的 C#；只移植其数据布局、批处理、剔除和增量上传思想，在 bgfx 上重新设计。

## 文档索引（实现前先读）

| 文档 | 内容 |
|---|---|
| `docs/00-scope.md` | 目标、非目标、功能矩阵、验收 Gate |
| `docs/01-code-reference-map.md` | Entities Graphics 与 hdrp-bgfx 的逐文件代码地图（实现时查引用） |
| `docs/02-architecture.md` | 目标架构、模块、帧序、线程、内存、接口 |
| `docs/03-ecs-data-model.md` | entt 组件、RenderWorld、槽位、脏标记、API |
| `docs/04-batching-gpu-memory.md` | 批处理、实例数据布局、GPU 分配器、上传、批生命周期 |
| `docs/05-culling-lod-draw.md` | LOD、视锥/级联/probe 剔除、可见列表、排序、DrawCommand、间接绘制 |
| `docs/06-material-properties-shaders.md` | 逐实例材质属性、属性布局、Shader 生成、材质覆盖 |
| `docs/07-asset-pipeline.md` | glTF + sidecar 扩展、1M 实例二进制、LOD/Skin/Lightmap 映射 |
| `docs/08-deformations.md` | GPU 蒙皮、BlendShape、变形缓冲、绘制路径 |
| `docs/09-occlusion-picking-lightmaps-probes.md` | Hi-Z 遮挡、拾取/轮廓、Lightmap、SH 探针 |
| `docs/10-editor-debug-stats.md` | Stats、DebugUI、Entity Inspector、材质覆盖编辑 |
| `docs/11-hdrp-bgfx-changes.md` | 对 hdrp-bgfx 的逐文件改造清单 |
| `docs/12-testing-benchmarks.md` | 单元/截图/性能/压力/CI |
| `docs/13-milestones.md` | M0–M12 逐月任务、检查单、各阶段验收 |
| `docs/14-risks-decisions.md` | 决策记录、风险表、第一年简化 |
| `docs/15-implementation-workflow.md` | 每个任务的执行规约、代码风格、完成定义 |

## 当前可用命令

本机依赖已缓存到 `E:/Learn/hdrp-bgfx/build/vs2022/_deps`，使用 `vs2022-local` 预设避免重新下载：

```powershell
cd E:\Learn\ecs-graphics
cmake --preset vs2022-local
cmake --build --preset vs2022-local-debug
ctest --preset vs2022-local-debug

# 新渲染器测试
.\build\vs2022\renderer\Debug\hbg.exe --backend=d3d11 --gfx-test
.\build\vs2022\renderer\Debug\hbg.exe --backend=vulkan --gfx-test

# 1M 静态实体导入 + RenderWorld 提取基准
.\build\vs2022\tools\RelWithDebInfo\ecs_static_bench.exe --count=1000000

# ECS → RenderScene 小场景 smoke（D3D11/Vulkan）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 `
  --screenshot=build\ecs_smoke.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=d3d11 --frames=3 `
  --screenshot=build\ecs_ref.png

# shadow caster 路径（带地面接收阴影；reference/ECS 应逐字节一致）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --shadows `
  --screenshot=build\ecs_shadow.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=d3d11 --frames=3 --shadows `
  --screenshot=build\ecs_shadow_ref.png

# deferred source 路径（prepass + GBuffer instanced）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --deferred `
  --screenshot=build\ecs_deferred.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=d3d11 --frames=3 --deferred `
  --screenshot=build\ecs_deferred_ref.png

# instanced motion vectors 调试视图（上一帧矩阵带 0.5m 位移）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --motion `
  --screenshot=build\ecs_motion.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=vulkan --frames=3 --motion `
  --screenshot=build\ecs_motion_ref.png

# transparent source 路径（逐实例排序 + 持久 instance range；Vulkan）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --transparent `
  --screenshot=build\ecs_transparent.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=vulkan --frames=3 --transparent `
  --screenshot=build\ecs_transparent_ref.png

# ForwardOnly/Unlit source 路径（独立 unlit FS；D3D11/Vulkan）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --unlit `
  --screenshot=build\ecs_unlit.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=d3d11 --frames=3 --unlit `
  --screenshot=build\ecs_unlit_ref.png

# 动态 10k 跨帧 smoke（filter/shadow 每帧切换；reference/ECS 应逐字节一致）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=5 `
  --dynamic=10000 --shadows --toggle-filter --toggle-shadows --screenshot=build\ecs_dynamic.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=vulkan --frames=5 `
  --dynamic=10000 --shadows --toggle-filter --toggle-shadows --screenshot=build\ecs_dynamic_ref.png

# 1M 静态 / 100k 可见 / 1080p Gate A 基准（输出 bench 行）
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe `
  --mode=ecs --ecs-bench --backend=vulkan --width=1920 --height=1080 --frames=120
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe `
  --mode=ecs --ecs-bench --backend=d3d11 --deferred --width=1920 --height=1080 --frames=120

# 10k 动态 + 990k 静态 Gate A2（--ecs-bench 与 --dynamic 合计 1M）
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe `
  --mode=ecs --ecs-bench --dynamic=10000 --backend=vulkan --width=1920 --height=1080 --frames=120
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe `
  --mode=ecs --ecs-bench --dynamic=10000 --backend=d3d11 --deferred --width=1920 --height=1080 --frames=120
```

`vs2022`（不带 `-local`）是联网/FetchContent 路径；`CMakeUserPresets.json` 只保存本机依赖路径，已被 `.gitignore` 忽略。

> Shader 构建说明：本机 shaderc 的 DXBC `-O 3` 对 `forward.fs` 很慢（单变体约 8 分钟），M0 使用 `renderer/shaders/build` 中已生成的二进制，并在本地预设中设置 `HBG_BUILD_SHADERS=OFF`。修复/重编译走 `docs/12-testing-benchmarks.md` 的 shader 任务，不要在每次 C++ 构建时触发全量 shader 编译。

## 计划中的项目结构（M0 已创建）

```text
ecs-graphics/
  CMakeLists.txt
  cmake/
  renderer/                  # hdrp-bgfx fork（基线 commit + 本项目补丁）
  src/
    core/                    # 日志、数学、Profiler（复用 renderer/core）
    ecs/                     # entt world、组件、系统、dirty tracking
    ecs_asset/               # glTF + sidecar -> entities；实例二进制
    ecs_render/              # RenderWorld、BatchTable、GPU 内存、上传、剔除、DrawCommand
    ecs_deform/              # 蒙皮 / BlendShape
    ecs_occlusion/           # Hi-Z 遮挡
    ecs_lighting/            # Lightmap / SH
    ecs_debug/               # Stats、Picking、Inspector
  shaders/                   # renderer/shaders 的 fork + 新 instanced/属性/变形/遮挡 pass
  tests/
  tools/                     # 基准/诊断工具
  docs/
```

## 实现顺序（第一行代码之前）

1. 读 `docs/00-scope.md`、`docs/01-code-reference-map.md`、`docs/02-architecture.md`。
2. 按 `docs/13-milestones.md` 从 **M0** 开始，逐项勾选；每项都带 Entities Graphics 与 hdrp-bgfx 的 `file:line` 引用。
3. 每个任务先补测试/验收脚本，再写实现；Gate 不通过不进入下一阶段。
4. 任何与文档不一致的设计，先更新文档再写代码。

## 参考约定

- 文档中的 `$EG` 指 `E:\Learn\com.unity.entities.graphics`。
- `$HBG` 指 `E:\Learn\hdrp-bgfx`。
- 行号引用以基线版本为准；hdrp-bgfx 工作区有未提交改动，实际 diff 已记录在 `renderer/baseline/git-diff.patch`，基线说明见 `renderer/BASELINE.md`。




