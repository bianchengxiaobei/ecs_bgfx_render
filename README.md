# ecs-graphics

在 C++20 中用 **entt** 重建 Unity **Entities Graphics 1.0.16** 的运行时能力，并以 **hdrp-bgfx** 作为渲染后端的新项目。

> GitHub 仓库：<https://github.com/bianchengxiaobei/ecs_bgfx_render>
>
> 当前状态：**M0–M12 已完成并通过 D3D11/Vulkan 回归**；已接入 ECS 持久实例数据、批处理、剔除/DrawCommand、间接绘制、多视图、材质属性、lightmap/SH、Hi-Z、蒙皮/BlendShape、拾取/选中和 DebugUI。T2 进展：T2-01 Phase 1/2a/2b（16MiB / 1,048,576 vec4，单页 512MiB）、T2-02 Phase 1（LPPV AABB/SH 网格 + 三线性采样 + 动态更新）、T2-03（slot/entity picking 过滤、蒙皮拾取/轮廓、框选/逐 submesh、alpha-clip 点选/框选、实例属性覆盖与可选 GPU ID instancing）、T2-04（variable sparse，任意 influence）、T2-05（实例 chunk manifest/异步/引用计数/1M 切换 + Phase 2A AssetRegistry 句柄 lease + Phase 2B chunk-owned glTF assetPacks + Phase 2C 运行时资产追加 + Phase 2D 引用归零/显式 evict 后 GPU 资源重建 + Phase 2E asset-pack source/signature 缓存失效 + Phase 2F 最后引用自动归还 pack owner 后 GPU 重建 + Phase 2G 稳定 asset/view ID 与增量 GPU 同步、外部 glTF 依赖 signature 和 pack GPU 回收 smoke + Phase 2H chunk-owned lodGroups + Phase 2I/2L chunk-owned per-`LightMaps` 多数组 + Phase 2J 异步优先级/取消池 + Phase 2K refcount 0 句柄精确 unregister）、T2-06（应用内 Inspector/材质覆盖编辑、自定义属性、undo/redo 与清除 0 diff）和 T2-07（可选变形 bounds）已完成；T2-03 的空 include picking/selection-outline 语义已对齐，层级展开由调用方负责，T2-05 资产级流式在最后 chunk 引用释放后自动重建并释放 GPU 资源，chunk-owned LOD 与 lightmap 已随 chunk 加载/卸载，dormant cache 供重载复用，异步优先级/取消池与 refcount 0 句柄精确 unregister 已接，T2-06 不做 Unity Editor/ShaderGraph，APV/Probe Volume 仍冻结。M13 已开始 A04：Phase 1 反射探针 `importance` + HDRP volume/importance 选择优先级，Phase 2 `weight`/`fadeDistance`/`multiplier`/`roughReflections` 与 HDRP 线性距离淡出，Phase 3 DebugUI 探针面板，Phase 4A realtime mode/render-step 调度，Phase 4B GPU 六面捕获/异步 readback + CPU equirect/GGX 转换，Phase 4C per-face DrawList/light 选择，Phase 4D capture shadow/cookie binding 复用与 probe-only cookie tile、Phase 4E per-face capture shadow atlas、Phase 5A realtime octahedral probe atlas、Phase 5B HDRP octahedral texel/mip padding、Phase 5C GPU octahedral atlas convolve、Phase 5D GPU source face mip chain、Phase 5E GPU direct realtime capture（GPU atlas 路径不再分配 capture readback、不 blit/read、不做 CPU equirect prefilter），Phase 6A 4 active probe + 6 层 packed oct atlas（4 equirect + 2 oct，每层 2 region；shader 混合 4 probe，GPU/CPU region 写入，round-robin capture）；planar、完整 dynamic allocator/per-pixel hierarchy/streaming、atlas overlay 与 CPU fallback 预过滤收口仍 open。
> 项目可构建，`hbg` / `hbg_tests` / `ecs_graphics_tests` 可运行；当前 `ecs_graphics_tests` 为 **254 cases / 16,605 assertions**，`hbg_tests` 为 **265 cases / 40,575 assertions**，Debug/RWDI `ctest` 和 D3D11 全量 CI 通过；Vulkan 全量 CI 仍受既有 `alpha-clip-properties-box` 驱动 device lost 影响。
> 设计、边界和验收记录以 `docs/` 为准；每次功能变更先补测试/验收脚本，再写实现。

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
| `docs/16-t2-backlog.md` | 第二年 T2 backlog：优先级、关闭条件、依赖与冻结项 |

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
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3`
  --screenshot=build\ecs_smoke.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=d3d11 --frames=3`
  --screenshot=build\ecs_ref.png

# shadow caster 路径（带地面接收阴影；reference/ECS 应逐字节一致）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --shadows`
  --screenshot=build\ecs_shadow.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=d3d11 --frames=3 --shadows`
  --screenshot=build\ecs_shadow_ref.png

# deferred source 路径（prepass + GBuffer instanced）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --deferred`
  --screenshot=build\ecs_deferred.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=d3d11 --frames=3 --deferred`
  --screenshot=build\ecs_deferred_ref.png

# instanced motion vectors 调试视图（上一帧矩阵带 0.5m 位移）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --motion`
  --screenshot=build\ecs_motion.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=vulkan --frames=3 --motion`
  --screenshot=build\ecs_motion_ref.png

# transparent source 路径（逐实例排序 + 持久 instance range；Vulkan）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --transparent`
  --screenshot=build\ecs_transparent.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=vulkan --frames=3 --transparent`
  --screenshot=build\ecs_transparent_ref.png

# ForwardOnly/Unlit source 路径（独立 unlit FS；D3D11/Vulkan）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --unlit`
  --screenshot=build\ecs_unlit.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=d3d11 --frames=3 --unlit`
  --screenshot=build\ecs_unlit_ref.png

# M5 逐实例 HDRP 属性（BaseColor/Emissive/AlphaCutoff/Metallic/Smoothness；16B packed i_data4）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --material-properties --unlit`
  --screenshot=build\ecs_property_unlit.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --material-properties`
  --screenshot=build\ecs_property_lit.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --material-properties --alpha-clip`
  --screenshot=build\ecs_property_alpha.png

# M5 JSON 材质覆盖（baseMaterial 必须与当前材质名一致；自动启用 property path）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --material-overrides=config/material_overrides.json`
  --screenshot=build\ecs_material_overrides.png
# JSON 导出；重新导入可复现
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=1`
  --material-overrides=config/material_overrides.json --material-overrides-out=build\material_overrides_out.json

# M5/T2-01 9–1,048,576 vec4 纹理 fallback（6 个自定义属性 + 5 个 HDRP 属性；`i_data4.x` 为 slot）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --texture-properties`
  --screenshot=build\ecs_property_texture.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --texture-properties --deferred`
  --screenshot=build\ecs_property_texture_deferred.png

# M5 deferred / GBuffer property（含属性 alpha clip）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --deferred --material-properties`
  --screenshot=build\ecs_props_deferred.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --deferred --material-properties --alpha-clip`
  --screenshot=build\ecs_props_deferred_alpha_clip.png

# M5 normal/mask/double property variant（合成 1x1 纹理）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --material-properties --normal-map --mask-map`
  --screenshot=build\ecs_props_textured.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --deferred --material-properties --normal-map --mask-map --double-sided`
  --screenshot=build\ecs_props_textured_deferred.png

# M6 ECS stats（小分辨率 1280x720；CSV 或 DebugUI 面板）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --material-properties --ecs-stats=1
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --material-properties --stats-ui`
  --screenshot=build\ecs_stats_ui.png

# M6 强制重传实例数据（一帧调试开关；默认首帧上传后不再重复）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --static=10 --force-instance-upload `
  --ecs-stats=1

# M6 punctual shadow（小分辨率 1280x720；方向光 4 cascade + point light 6 face，GPU shadow）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --punctual-shadow --gpu-shadow`
  --screenshot=build\ecs_punctual_shadow.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=reference --backend=vulkan --frames=3 --punctual-shadow --gpu-shadow`
  --screenshot=build\ecs_punctual_shadow_ref.png

# M7 GPU 蒙皮（程序化 2-bone 条带；每帧更新 Skin.matrices，并保存 previousMatrices 供 MotionVectors 使用）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --skin`
  --screenshot=build\ecs_skin.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --skin --deferred`
  --screenshot=build\ecs_skin_deferred.png
# opt-in Dense1/2/4 compute deformation（输出应与 --skin 逐字节一致；motion 读取上一帧 position buffer）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --skin-compute`
  --screenshot=build\ecs_skin_compute.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=5 --skin-compute --motion`
  --screenshot=build\ecs_skin_compute_motion.png
# 单 bone / 四 bone 权重覆盖 Dense1 / Dense4
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --skin-compute --skin-one-bone`
  --screenshot=build\ecs_skin_compute_dense1.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --skin-compute --skin-four-bone`
  --screenshot=build\ecs_skin_compute_dense4.png
# T2-04 CPU fallback（dense1/2/4 + morph；强制跳过 compute dispatch，双后端应与 GPU 路径逐字节一致）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --skin-cpu`
  --screenshot=build\ecs_skin_cpu.png
# T2-04 sparse（JOINTS_0..N/WEIGHTS_0..N；8 或 12 influence，GPU/CPU 应逐字节一致）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --skin-sparse`
  --screenshot=build\ecs_skin_sparse.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --skin-sparse --skin-cpu`
  --screenshot=build\ecs_skin_sparse_cpu.png
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --skin-sparse-12`
  --screenshot=build\ecs_skin_sparse_12.png
# T2-07 可选变形后 bounds（CPU 精确重算；默认关闭，静态 bounds 基线不变）
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --skin-bounds`
  --screenshot=build\ecs_skin_bounds.png
# 大变形回归：skin 平移到 x=20、相机对准 x=20；无 --skin-bounds 时被静态 bounds 裁掉
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --skin-bounds-test --skin-bounds`
  --screenshot=build\ecs_skin_bounds_test.png
# T2-05 实例分块流式：alpha -> beta 各 N 实例，卸载 alpha 后 beta 复用 batch/slot；asset lease 随之归还。chunk sidecar 也可用 assetPacks 声明自有 glTF
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --stream-test=1000000
# T2-05 Phase 2G：chunk-owned glTF pack 切换/卸载，输出 stable-ID GPU 回收计数并检查 resource-live
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=4 --stream-pack-test=1000
# T2-05 Phase 2L：chunk-owned per-LightMaps 多数组、卸载 set 重映射与 renderer revision 重传
.\build\vs2022\tools\Debug\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=4 --stream-test=1000 --stream-lightmap
# M8 compute morph（glTF/procedural target delta + 每实体最多 32 weights；morph 后仍走 deformed buffer）
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=10 --skin-morph`
  --screenshot=build\ecs_skin_morph.png
# 权重 0 应与 --skin 基线逐字节一致；morph-only 覆盖无 skin 网格
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=10 --skin-morph --morph-weight=0`
  --screenshot=build\ecs_skin_morph_weight0.png
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=10 --morph-only`
  --screenshot=build\ecs_morph_only.png
# D98：程序化 9 个 target，只有第 9 个 target 权重为 1；GPU/CPU 应同 hash
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --skin-morph --morph-targets=9`
  --screenshot=build\ecs_morph_targets9.png

# M9 lightmap（程序化 8×8 packed color/direction/shadowMask array + 每实体 ST/index；forward lit）
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --lightmap`
  --screenshot=build\ecs_lightmap.png
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --lightmap-direction`
  --screenshot=build\ecs_lightmap_direction_vulkan.png
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --lightmap-direction --lightmap-shadow-mask`
  --screenshot=build\ecs_lightmap_direction_shadow.png
# D100：plane 没有 UV1，bridge 自动生成 bounds 投影 UV1 后采样 lightmap
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --plane --lightmap`
  --screenshot=build\ecs_lightmap_plane_generated_uv1.png
# D103：cube 去掉 UV1，逐 face unwrap + shelf packing 后采样 lightmap
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --lightmap --lightmap-no-uv1`
  --screenshot=build\ecs_lightmap_multiface_generated_uv1.png
# D104：lightmap normal/mask map 变体
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --lightmap --normal-map`
  --screenshot=build\ecs_lightmap_normal.png
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --lightmap --mask-map`
  --screenshot=build\ecs_lightmap_mask.png
# D105：unity_LODFade screen-door（--lod-fade 会自动开启 lightmap）
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --lightmap --lod-fade=0.5`
  --screenshot=build\ecs_lightmap_lod_fade.png
# D106：非 lightmap 的 property texture basecolor 路径也应用 LOD fade
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --lod-fade-basecolor=0.5`
  --screenshot=build\ecs_basecolor_lod_fade.png

# M9 SH probes：custom 固定 ambient SH；blend 从 8 个角探针 + 6 个四面体插值
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --probe=custom`
  --screenshot=build\ecs_probe_custom.png
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --probe=custom --probe-occlusion`
  --screenshot=build\ecs_probe_custom_occlusion.png
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --probe=blend`
  --screenshot=build\ecs_probe_blend.png

# LPPV：2×2×2 AABB SH 网格；D3D11/Vulkan 同截图 hash
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --width=320 --height=180 --frames=5 --probe=volume`
  --screenshot=build\ecs_probe_volume.png
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=5 --dynamic=10 --probe=blend`
  --screenshot=build\ecs_probe_blend_dynamic.png
# D107：lightmap-only batch 走 GBuffer + Deferred Lightmap；D109 起 SH batch 也走 GBuffer。
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --deferred --lightmap`
  --screenshot=build\ecs_lightmap_deferred.png
# D108：deferred direct light 应用 static shadowMask；方向光 PCSS 时跳过。
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --deferred --lightmap-shadow-mask`
  --screenshot=build\ecs_lightmap_deferred_shadow_mask.png
# D109/D110：SH property batch 进入 GBuffer，DeferredSHAmbient 应用 per-instance SH ambient，
# DeferredLighting 从 static aux 应用 ProbesOcclusion/lightmap shadowMask。
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --deferred --probe=custom`
  --screenshot=build\ecs_probe_custom_deferred.png
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=3 --deferred --probe=custom --shadows`
  --screenshot=build\ecs_probe_custom_deferred_shadows.png
# D111：renderer-side per-LightMaps 多数组；场景可提供多个 LightmapSet，按 batch 绑定。
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --lightmap-multi --shadows`
  --screenshot=build\ecs_lightmap_multi.png
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=3 --deferred --lightmap-multi --shadows`
  --screenshot=build\ecs_lightmap_multi_deferred.png
# 限制：lightmap 已支持 deferred color/direction；deferred direct light 的 static shadowMask 已由 D108 接入（方向光 PCSS 时跳过）；D109/D110 起 SH ambient 与 ProbesOcclusion 进入 deferred。
# shadowMask 按每盏 light 的 occlusionMaskChannel 选择；非 lightmap 实体用 ProbesOcclusion。
# 支持 HDRP ShadowMask（动态阴影取 min）与 Distance ShadowMask（--distance-shadow-mask）。

# M10 拾取/选中轮廓/Inspector（--pick 使用归一化坐标；结果下一帧回读）
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=16 `
  --pick=0.63,0.5 --stats-ui --screenshot=build\ecs_pick.png
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=vulkan --frames=16 `
  --select=0 --stats-ui --screenshot=build\ecs_selection.png
# --pick=0.1,0.1 点击背景会清空选择；--pick-box=0,0,1,1 框选；--select=N 直接按 RenderWorld slot 选中；
# --pick-include=slot / --pick-exclude=slot 按 RenderWorld slot 过滤，--pick-include-entity=ID / --pick-exclude-entity=ID 按 ECS entity index 过滤，`--pick-include-entity=empty` 用于验证 picking 的 include 不过滤、SelectionOutline 的 include 全拒绝；框选同样经过这些过滤。

# M11 冻结静态（静态实体跳过 bounds/LOD/MV 更新；静态 LOD 组件被移除）
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=5 `
  --static=1000 --freeze-static --screenshot=build\ecs_frozen_static.png
# --freeze-static 在默认 3 实例场景应与未冻结截图一致；运行时冻结后需重新 extractAll。

# M11 材质覆盖 DebugUI（编辑/应用到选中实体/保存 JSON；属性增删后重建 batch/layout）
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=8 `
  --stats-ui --material-editor --material-overrides=config/material_overrides_mixed.json --select=0 `
  --screenshot=build\ecs_material_editor.png
# 运行时应用覆盖：跳过导入期应用，首次 extraction 后应用并重建
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=5 `
  --material-overrides=config/material_overrides_mixed.json --material-overrides-runtime `
  --screenshot=build\ecs_material_overrides_runtime.png
# 清除覆盖：只清 MaterialOverridePropertyRecord 记录的属性，保留 lightmap/SH；应回到无覆盖基线
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 `
  --width=320 --height=180 --frames=5 `
  --material-overrides=config/material_overrides_mixed.json --material-overrides-clear `
  --screenshot=build\ecs_material_clear.png

# M11 多视图剔除（1 主相机 + 4 cascade + 6 point face + 6 probe face）
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 `
  --width=320 --height=180 --frames=3 --punctual-shadow --probe=blend --multi-view `
  --screenshot=build\ecs_multi_view.png
# 输出 multi-view：views=17 camera=1 cascade=4 punctual=6 probe=6；主视图截图应与不带 --multi-view 时一致。
# 多视图可见列表/命令生成基准（1M 总量；输出 cull_ms/command_ms/draw_commands/ranges）
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 `
  --width=320 --height=180 --frames=1 --ecs-bench --punctual-shadow --probe=blend --multi-view-bench

# 1000 个变形实例基准（D3D11、320×180、60 帧；steady_frame_ms 与 GPU/CPU 统计）
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe --mode=ecs --backend=d3d11 --frames=60 `
  --width=320 --height=180 --skin --skin-instances=1000 --skin-compute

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

# M4 CPU 剔除/LOD/DrawCommand 基准（4 级联；CPU-only，不改变渲染结果）
# --cull-threads=N 控制 worker 数；0/省略为自动，1 为顺序执行
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe `
  --mode=ecs --ecs-bench --dynamic=10000 --cull-bench --backend=vulkan --width=1920 --height=1080 --frames=1
```

`vs2022`（不带 `-local`）是联网/FetchContent 路径；`CMakeUserPresets.json` 只保存本机依赖路径，已被 `.gitignore` 忽略。

> Shader 构建说明：本机 shaderc 的 DXBC `-O 3` 对 `forward.fs` 很慢（单变体约 7–15 分钟），M0 使用 `renderer/shaders/build` 中已生成的二进制，并在本地预设中设置 `HBG_BUILD_SHADERS=OFF`。当前 seed 已完整（manifest 840/840）；CI 用 `shader_build.py --check` 做快速完整性校验，全量重建仍走 `docs/12-testing-benchmarks.md` 的 shader 任务，不要在每次 C++ 构建时触发。

## 测试策略

- **开发中**：运行受影响文件的定向单测，再跑 1 个相关 smoke；例如：
  ```powershell
  .\build\vs2022\tests\RelWithDebInfo\ecs_graphics_tests.exe -sf=*test_batch_draw_source.cpp
  ```
- **提交前**：跑完整 `ecs_graphics_tests`，再跑受影响的 D3D11/Vulkan smoke。
- **合并/夜间**：跑完整 `tools/ci_regression.ps1`；日常可加 `-SkipBench`，shader 变更再加 `-ShaderBuild`。
- 涉及共享数据布局、shader、allocator、command path 的改动，必须跑双后端截图回归。

## 已知限制

- 不支持直接复用 Unity Shader/HDRP 资产、Unity Editor、SubScene、Baker 或 Companion 组件；T2-05 支持 ECS 实例 chunk 与 chunk-owned glTF assetPacks；无 assetPacks 时 mesh/material/texture 为场景级共享。Phase 2C/2D 已支持 bridge/MaterialSystem 运行时追加；Phase 2F 在最后 chunk 引用释放时自动归还 pack owner，触发 GPU 资源释放；Phase 2G 用稳定 asset/view ID 做增量同步，避免仍存活的 mesh/material/texture 因其他资产压缩而重传；Phase 2H 支持 chunk-owned `lodGroups`（每级实体、mask/range、group 生命周期随 chunk）；Phase 2I/2L 支持 chunk-owned per-`LightMaps` 多数组（每 chunk 一个 Texture2DArray set，可不同尺寸，卸载时压缩 set 并重映射实例 `LightmapIndex.y`，bridge 以 `lightmapRevision` 触发 renderer 重传）；Phase 2E/2G 在复用时校验 asset-pack source/signature（含外部 glTF `.bin`/纹理文件），`evictAssetPack` 清除 dormant CPU cache 并按句柄退还 refcount 0 的 CPU payload/name（槽位不复用）；Phase 2J 用有界 `PriorityTaskPool` 做优先级/FIFO 调度与取消，`cancelLoad` 或最后引用释放会丢弃未提交结果，已运行任务不中断文件读取。
- 仅支持 Windows D3D11/Vulkan；Vulkan smoke 在部分机器/并行运行时可能触发 `VK_ERROR_DEVICE_LOST`，CI 串行执行并重试，可用 `-SkipVulkan` 隔离。
- 变形后 bounds 默认不自动扩张（与 EG 一致）；`--skin-bounds`/`setDeformedBoundsEnabled` 可选启用 CPU 精确重算，不写回 ECS `WorldRenderBounds`，无 GPU readback。compute/CPU skinning 支持 variable sparse（含 >8 influence）；默认 vertex-LBS 只读前 4，但 D96/D97 检测到 >4 influence 或 >64 bones 时自动进入 deformation compute/CPU fallback。透明大规模实例性能不保证。
- 1M 指总实体数；同屏可见目标约 100k，1M 可见不保证 60fps。
- Lightmap 已支持 forward 与 D107 deferred color/direction；deferred direct light 的 static shadowMask 已由 D108 接入（方向光 PCSS 时跳过）；D109/D110 起 SH batch 进入 GBuffer，`DeferredSHAmbient` 应用 per-instance SH ambient，`DeferredLighting` 从 static-lighting aux 应用 SH `ProbesOcclusion` 与 lightmap shadowMask；方向光 PCSS 时跳过静态 aux。ShadowMask 支持 HDRP ShadowMask 与 Distance ShadowMask，D108 重编 deferred lighting 后距离模式也覆盖 deferred；alpha-clip/double-sided lightmap 已支持；normal/mask map lightmap 已由 D104 增加 4 个 forward 变体；D105 的 `unity_LODFade` 在 forward lightmap pass 做 screen-door dither，D106 扩到 forward basecolor property texture（含 alpha）路径；尚未自动从 LODGroup/crossfade 计算，也未接入 attribute、shadow/prepass/unlit/deferred。D112 起 chunk-owned lightmap 每个 chunk 保留独立 `LightmapSet`（对应 EG 的 per-`LightMaps` 数组），各 set 可有不同尺寸/格式但必须同 direction/shadowMask 布局；当前最多 8 个 active set。卸载时压缩 set 数组并更新仍存活实例的 `LightmapIndex.y`，调用方需在 chunk 变更后执行 `EcsRenderSceneBridge::syncLightmaps`。渲染器已支持 `RenderScene.lightmapSets` 的多 lightmap Texture2DArray（最多 8 个 active set，按 batch 绑定，`DeferredLightmap` 按像素 set 选择）；streaming 已拆成 per-chunk 数组，仍未实现 EG 的 per-array 材质变体。LPPV 只在实体原点用 AABB 网格三线性采样（复用 per-instance SH），不是 HDRP 的逐像素 3D volume；APV/Probe Volume 未实现。
- 多视图当前只生成 culling/可见列表与统计，不重绘 reflection probe cubemap；probe face 使用 SH probe 位置。静态反射探针已支持 sidecar `importance`、`weight`、`fadeDistance`、`multiplier`、`roughReflections` 与 HDRP volume/importance/线性淡出，DebugUI 可查看 active slot/priority/volume/visibility/effective intensity 参数；Phase 4A 已补 HDRP `mode`/`realtimeMode`/`timeSlicing`/`cubeResolution` 与 render-step 调度，Phase 4B 已接 GPU 六面捕获/异步 readback 和六面 cubemap→equirect CPU 转换，Phase 4C 已按 face 重建 DrawList/light-data，Phase 4D 已复用主相机已绑定的 shadow index/cookie tile，并为仅 probe 可见的 cookie light 追加 cookie tile；Phase 4E 已为每个 capture face 建独立 shadow atlas 并用 capture light 重绘，因此 probe-only shadow 也不再依赖主相机；Phase 5A 增加 realtime octahedral probe atlas（active array 的 2/3 层；0/1 层保留 equirect fallback），Phase 5B 按 HDRP `GetReflectionAtlasCoordsCube` 补齐 oct map 的 texel/mip padding（方形 map 仍占 2:1 layer 左半，`u_probe_global.w` 改为 content width）；Phase 5C 用 `probe_convolve.cs.sc` 从六个捕获面直接做 GGX convolve，并把 padded oct mip 写入 active array 的 2/3 层（默认开启，`--no-probe-gpu-atlas` 回退 CPU），Phase 5D 为 GPU convolve 增加 capture face source mip chain（7 级上限、`probe_downsample.fs.sc`），sourceLod 从该链采样；Phase 5E 在 GPU atlas 且 probe 已有 active slot 时直接 GPU 捕获/卷积，不再分配 capture readback、不 blit/read、不做 CPU equirect prefilter；`--no-probe-gpu-atlas` 与 GPU prepare/convolve 失败 fallback 仍走 CPU readback/prefilter。Phase 6A 把 active probe 扩到 4 个并改用 6 层 array（4 层 equirect fallback + 2 层 oct atlas；每层 2 个 512x256 region，slot 1/3 写右半区），shader 按 4 个 probe 混合并读取每 slot 的 atlas layer/x offset；capture 使用 round-robin cursor，避免 EveryFrame probe 饥饿，CPU fallback 也按 region 打包。cookie atlas 本身与视角无关，仍复用全局 cookie tile。单面上限 256、全局选 4 个、完整 HDRP dynamic atlas allocator/per-pixel hierarchy/streaming、planar/atlas overlay debug view 未做；GPU direct 路径已省掉 capture readback/CPU equirect prefilter，`--no-probe-gpu-atlas`/失败 fallback 仍保留；GPU direct 只对已有 active slot 的 probe 捕获，非 active probe 等下次选中；`weight` 折入探针强度，不复刻 HDRP 的每探针归一化细节。
- Hi-Z 可选且需要 `--hi-z`/`--hi-z-scene`；显式 occluder/occludee 组件未提供。
- 拾取支持单点与框选，轮廓为 wireframe 高亮；逐 submesh 通过独立 mesh view/index range 与 wireframe range 生效；alpha-clip 点选/框选使用 base map alpha + 有效 `_BaseColor.a`/`_AlphaCutoff`（含实例属性覆盖），并已支持 `_AlphaRemapMin/Max`（picking/outline 及 forward/unlit/prepass/GBuffer/shadow material 路径，含 ECS `_BaseColor`/`_AlphaCutoff` 实例覆盖）与每材质 CullMode（负缩放同步翻转 winding）；选中轮廓已按 alpha-clip/remap 取样裁剪，且未实现 tessellation；compute/CPU deformation（含 >4 influence / >64 bones 自动路径）使用 deformed vertices，普通 <=4 influence 的 vertex-LBS 仍按 bind pose；include/exclude 支持 RenderWorld slot 与 ECS entity index，框选同样适用；EG 的 filter 只匹配精确 entity index，层级展开由调用方负责（本项目无通用 parent/child 组件）；空 entity include 在 picking 下不过滤，在 SelectionOutline 下全部拒绝；`--pick-instancing` 可合并静态/非 deformed ID draw，deformed 实例回退逐实例。Inspector 可编辑 Position/Filter/Rendering/材质属性，材质覆盖不克隆 base material、不自动生成 shader 变体；未注册/不可写属性有可见错误，清除覆盖保留 lightmap/SH。
- D3D11 bgfx per-instance compute-deformed batching 不可用；全量 shader build 不在常规 C++ 构建中触发。
- 详细决策与取舍见 `docs/14-risks-decisions.md`；第二年 T2 范围见 `docs/16-t2-backlog.md`。

## 项目结构

```text
ecs-graphics/
  CMakeLists.txt
  cmake/
  renderer/                  # hdrp-bgfx fork（基线 commit + 本项目补丁）
  src/
    core/                    # 日志、数学、Profiler（复用 renderer/core）
    ecs/                     # entt world、组件、bounds/LOD/motion/frozen 系统、dirty tracking
    ecs_asset/               # glTF + sidecar -> entities；实例二进制
    ecs_render/              # RenderWorld、BatchTable、GPU 内存、上传、剔除、DrawCommand
    ecs_deform/              # 蒙皮 / BlendShape
    ecs_occlusion/           # Hi-Z 遮挡
    ecs_lighting/            # Lightmap / SH
    ecs_debug/               # Stats；Picking/Inspector 接在 ecs_render source 与 renderer/app
  shaders/                   # renderer/shaders 的 fork + 新 instanced/属性/变形/遮挡 pass
  tests/
  tools/                     # 基准/诊断工具
  docs/
```

## 开发流程

1. 读 `docs/00-scope.md`、`docs/01-code-reference-map.md`、`docs/02-architecture.md`。
2. 按 `docs/13-milestones.md` 从 **M0** 开始，逐项勾选；每项都带 Entities Graphics 与 hdrp-bgfx 的 `file:line` 引用。
3. 每个任务先补测试/验收脚本，再写实现；Gate 不通过不进入下一阶段。
4. 任何与文档不一致的设计，先更新文档再写代码。

## 参考约定

- 文档中的 `$EG` 指 `E:\Learn\com.unity.entities.graphics`。
- `$HBG` 指 `E:\Learn\hdrp-bgfx`。
- 行号引用以基线版本为准；hdrp-bgfx 工作区有未提交改动，实际 diff 已记录在 `renderer/baseline/git-diff.patch`，基线说明见 `renderer/BASELINE.md`。




