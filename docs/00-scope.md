# 00 目标、范围与验收

## 1. 项目目标

在 Windows 上用 C++20 + entt 重建 Entities Graphics 1.0.16 的运行时渲染能力，并复用 hdrp-bgfx 的 HDRP 风格渲染管线。

一句话定义：

> 输入 glTF + sidecar，场景中有最多 100 万实体；ECS 系统更新实体数据，渲染层按 Entities Graphics 的批处理/剔除/实例化思路，把可见实例交给 hdrp-bgfx 的 Forward/Deferred/Shadow/Post 流程，在主流桌面 GPU 上以 1080p60 运行。

## 2. 非目标（明确不做）

以下内容不做“Unity 兼容”，只做功能等价：

- 不复用 Unity 的 `Unity.Entities`、`Unity.Rendering`、`BatchRendererGroup`、SRP、DOTS Instancing Shader 宏。
- 不支持 URP/Built-in 材质属性组件；只实现 hdrp-bgfx 这一条 HDRP 风格管线。
- 不做 Unity Editor、SubScene、Baker、Inspector、MaterialOverrideAssetEditor 的 1:1 工作流；用 DebugUI/JSON 工具替代。
- 不做 GameObject/Companion 组件的烘焙；glTF 节点 + sidecar 就是 authoring 输入。
- 不做 ECS 灯光/相机/反射探针系统；hdrp-bgfx 的 lights/cameras/probes/decals/fog 继续由 `RenderScene` 驱动，只有渲染实体走 entt（后续需要时再迁移）。
- 不做移动端/主机/WebGL；只验证 Windows D3D11 + Vulkan。
- 不追求与 Entities Graphics 像素级/行为级完全一致；追求功能矩阵和渲染结果合理一致。

## 3. 关键口径

| 项目 | 定义 |
|---|---|
| 1M 规模 | **总实体数 1,000,000**；同屏可见通常远小于 1M，按可见子集做压缩/绘制 |
| 目标硬件 | 主流桌面 GPU（RTX 3060/4060 级别，8–12GB VRAM），16GB RAM，8 核以上 CPU |
| 目标帧率 | 1080p / 60fps；1M 总量场景以“可见 100k 左右”为基准，可见数越高按比例降级 |
| 后端 | D3D11 + Vulkan，两者都要通过截图/功能测试 |
| 输入 | glTF 2.0 + `.hdrp.json` sidecar；1M 实例使用 sidecar 二进制实例组 |
| 人力 | 单人；12 个月目标为“功能齐备的 beta”，15–18 个月为完整预算 |
| 渲染器改动 | 允许修改 hdrp-bgfx 的渲染器/Shader/数据结构和 CMake |

## 4. 功能矩阵（T0 / T1 / T2）

### T0：核心，必须第一年完成

| 功能 | 说明 | 主要参考 |
|---|---|---|
| 实体渲染 | LocalToWorld + RenderBounds + MaterialMeshInfo + 材质/网格 | `$EG/Unity.Entities.Graphics/RenderMeshArray.cs:22-465` |
| 过滤设置 | Layer、RenderingLayerMask、ShadowCastingMode、ReceiveShadows、MotionMode、StaticShadowCaster | `RenderFilterSettings.cs:14-141` |
| 批处理 | 按 (mesh, material, submesh, filter, LOD, property layout) 分组 | `EntitiesGraphicsSystem.cs:276-604, 2151-2253` |
| GPU 实例数据 | 持久 buffer、每批 range、脏增量上传 | `EntitiesGraphicsSystem.cs:1699-1927, 2378-2437`；`SparseUploader.cs:491-880` |
| 剔除 | 相机/级联/spot/point/probe 的视锥与逐实例剔除 | `EntitiesGraphicsCulling.cs:267-925` |
| LOD | LODGroup/距离选择、grace、force low LOD、fade | `EntitiesGraphicsCulling.cs:63-234`；`LODGroupExtensions.cs` |
| 全 pass 实例化 | Forward/Deferred GBuffer/Prepass/MotionVectors/Shadow/透明/ForwardOnly | `$HBG/src/render/passes/forward_renderer.cpp` |
| 逐实例属性 | world/prevWorld/worldToObject/颜色/自发光/裁剪/LOD fade 等 | `EntitiesGraphicsSystem.cs:1037-1115`；`GraphicsArchetype.cs:40-115` |
| 材质覆盖 | 内置属性组件 + 自定义属性注册 | `MaterialOverride.cs`、`MaterialOverrideAsset.cs` |
| 运动矢量 | prevWorld 实例属性；当前所有 opaque batch 参与 MV，静态 batch 后续过滤 | `MatrixPreviousSystem.cs`；`$HBG` MotionVectors pass |
| 阴影 | 主方向光级联、punctual shadow、alpha clip | `$HBG` ShadowManager/ForwardRenderer |
| Forward/Deferred | 复用 hdrp-bgfx 两条路径 | `$HBG` ForwardRenderer |
| 统计/调试 | 批次、实例、可见、上传、内存、耗时 | `EntitiesGraphicsStats.cs`；`$HBG` DebugUI |

### T1：第一年必须覆盖（已确认）

| 功能 | 第一年实现方式 | 主要参考 |
|---|---|---|
| 蒙皮 | GPU 计算蒙皮，dense 1/2/4 + variable sparse（含 >8 influence）；CPU fallback | `$EG/.../Deformations/**`；`$HBG` compute 路径 |
| BlendShape | GPU 计算 morph，限制目标数（D98 扩到 ≤32） | `BlendShapeDeformationSystem.cs` |
| Lightmap | 预烘焙 color/direction/shadowMask + per-instance ST/index（M9 已接入；alpha-clip/double-sided forward、ShadowMask/Distance ShadowMask、D107 deferred color/direction、D108 deferred static mask、D111 renderer-side 多 LightmapSet、D112 chunk-owned per-LightMaps 多数组、D113 内容 hash 去重、D114 per-set layout、D115 per-array 分组采样、D116 GPU set 跨 revision 复用、D117 deferred 空组裁剪、D118 内容 hash 预计算、D119 changed set 原位更新、D121 asset-side CPU 预打包、D122 动态驻留、D123 LRU 驻留、D124 驻留感知上传、D125 驻留恢复分帧与 D126 恢复预算/LRU 顺序与 D127 恢复字节预算、D128 fit 分帧、D129 恢复增量上传、D130 无进展退避、D131 驻留字节统计、D132 驻留总字节上限、D133 LRU 滞回窗口、D134 滞回超时驱逐与 D135 重排内容迁移、D136 重复内容 GPU alias、D137 alias 感知驻留预算、D138 dormant GPU texture cache、D139 默认 8 套/64 MiB 有界驱逐、D140 运行时收缩/清零、D141 alias 感知原位更新、D142 packed upload 零拷贝、D143 fallback pack 零拷贝、D144 cache 实际 GPU 字节计费、D145 resident 字节实际 storage、D146 resident 预算实际 storage、D147 逐 layer 跳过未变化上传已支持）；不做烘焙器 | `LightMaps.cs`；`BuiltinMaterialPropertyUnity_Lightmap*` |
| SH 探针 | per-instance SH + ambient/blend/custom + sidecar LPPV AABB grid（M9/T2-02；D109/D110 起 deferred SH ambient 与 ProbesOcclusion 已接入） | `Probes/LightProbeUpdateSystem.cs`、`ManageSHPropertiesSystem.cs`；HDRP `BuiltinGIUtilities.hlsl:108-126` |
| 遮挡剔除 | Hi-Z（GPU 8x8 max-depth 回读 + CPU max chain/AABB 保守测试，至少一帧延迟），不移植 EG masked rasterizer | `$EG/Occlusion/**` 作为行为参考 |
| 拾取/选中 | Entity ID pass + 1x1 readback + wireframe 选中轮廓（M10 首版）；slot/entity include/exclude、skinned pick/outline、框选/逐 submesh、alpha-clip 点选/框选、可选 GPU ID instancing 与 picking/selection-outline 空 include 语义已接（T2-03 Phase 1/3/4/5/6/7/8）；alpha-clip 使用 base map alpha + 有效 `_BaseColor.a`/`_AlphaCutoff`，含实例属性覆盖 | EG 的 picking include/exclude 语义；HDRP `Lit.shader:354-390` ScenePickingPass |
| 编辑器 | DebugUI Entity Inspector（T2-06 可编辑 Transform/Filter/Rendering/材质属性）+ JSON 材质覆盖编辑 | `EntitiesGraphicsEditorTools.cs`、`EntitiesGraphicsStatsDrawer.cs` |
| 冻结静态 | Static/FrozenRenderSceneTag + 跳过 MV/LOD 重算 | `FrozenStaticRendererSystem.cs`、`FrozenRenderSceneTagProxy.cs` |
| 材质覆盖资产 | JSON/asset 定义 + 生成属性布局 | `MaterialOverrideAsset.cs`、`MaterialOverride.cs` |

### T2：第二年/后续

- 超过单 layout 16MiB / 单页 512MiB 的自定义属性集（当前已覆盖 EG 16MiB/batch 预算，超出部分拒绝）。
- APV/Probe Volume（LPPV Phase 1 已接；APV Phase A/B/C/D/E 与 Phase F 核心（Texture3D/GPU pool/deferred per-pixel/FrameSettings opt-in）已实现项目自有 `.apv` 格式/loader/采样/导入、placement/`apv_bake`、直接光/间接光/常量天空/材质 SH 烘焙、sky occlusion/动态实体/fallback、CPU cell streaming 与 resident-only GPU cell residency streaming（slot free-list 复用/defrag），并已接基础 forward per-pixel（buffer/4³ probe 8-corner trilinear，base+normal-map 变体、runtime mask/alpha/double-sided、Phase G L2、normal/view bias、sky shading direction、cross-brick/level blend、APV debug view、bake-time denoise 与 probe occlusion 4 灯），后续 Phase G 见 [17-apv-plan.md](17-apv-plan.md)；Unity APV 资产导入仍冻结）。
- Picking include/exclude 列表的完整语义、SelectionOutline 边界行为（T2-03 已收口；空 include 的 picking/selection-outline 差异已对齐，层级展开由调用方负责）。
- variable sparse（含 >8 influence）、CPU fallback 与可选 CPU 变形 bounds 已接；默认 vertex-LBS 仍只读前 4。
- 实例分块流式加载已接（T2-05 Phase 1）；AssetRegistry 句柄引用计数/chunk lease（Phase 2A）、chunk-owned glTF assetPacks（Phase 2B）、运行时资产追加/最后引用自动释放 GPU（Phase 2C/2D/2F）、source/signature 缓存失效（Phase 2E/2G）、稳定 asset/view ID 增量 GPU 同步（Phase 2G）、chunk-owned `lodGroups`（Phase 2H）、chunk-owned lightmap per-`LightMaps` 多数组、内容 hash 去重/预计算、per-set layout、超过 8 个 active set 的 per-array 分组采样、GPU set 跨 revision 复用/原位更新、asset-side 预打包、动态驻留/LRU/驻留感知上传/驻留恢复分帧/恢复预算与 LRU 顺序/恢复字节预算/fit 分帧/恢复增量上传/无进展退避/字节统计/驻留总字节上限/LRU 滞回与超时驱逐/重排内容迁移/重复内容 GPU alias/alias 感知驻留预算/dormant GPU texture cache（D139 默认 8 套/64 MiB，D140 运行时收缩/清零，D141 alias 感知原位更新，D142 packed upload 零拷贝，D143 fallback pack 零拷贝，D144 cache 实际 GPU 字节计费，D145 resident 字节实际 storage，D146 resident 预算实际 storage、D147 逐 layer 跳过未变化上传）、deferred 空组裁剪（Phase 2I/2L/2M + D114/D115/D116/D117/D118/D119/D121/D122/D123/D124/D125/D126/D127/D128/D129/D130/D131/D132/D133/D134/D135/D136/D137/D138/D139/D140/D141/D142/D143/D144/D145/D146/D147）、异步优先级/取消任务池（Phase 2J）与 refcount 0 句柄精确 unregister（Phase 2K）已接；dormant cache 保留到显式 evict。
- Unity 式完整编辑器/Inspector/材质覆盖编辑 UI；本项目的应用内 DebugUI 版已在 T2-06 提供。
- 与 Entities Graphics 更细的边界行为对齐（例如 GPU bounds readback、scene view draw modes）。

可执行的优先级、当前状态、关闭条件与冻结项见 [16-t2-backlog.md](16-t2-backlog.md)；APV 格式、烘焙与运行时分阶段计划见 [17-apv-plan.md](17-apv-plan.md)。

## 5. 第一年简化（必须写进实现）

1. **遮挡**：Hi-Z 屏幕空间，GPU 低分辨率 max-depth 回读 + CPU 保守测试，不移植 EG 的 masked software rasterizer；不做 occluder 网格裁剪细节，允许至少一帧延迟。
2. **蒙皮**：dense 1/2/4 + variable sparse（含 >8）；默认 vertex-LBS 只读前 4；变形 bounds 可选 CPU 重算。
3. **BlendShape**：每网格目标数受限（D98 扩到 ≤32），超出禁用 morph 并告警。
4. **Lightmap**：只支持预烘焙贴图；方向贴图可延后；不做烘焙。
5. **SH**：per-instance SH + ambient/blend + LPPV sidecar 网格；APV Phase A/B/C/D/E 与 Phase F 核心已接 per-instance 采样、placement、光照烘焙、sky occlusion/动态/fallback、CPU cell streaming、deferred per-pixel GPU pool、resident-only GPU cell residency streaming（slot free-list/defrag）与基础 forward per-pixel（buffer/4³ probe 8-corner trilinear，base+normal-map 变体、runtime mask/alpha/double-sided、Phase G L2、normal/view bias、sky shading direction、cross-brick/level blend、APV debug view、bake-time denoise 与 probe occlusion 4 灯），Phase G 其余项见 [17-apv-plan.md](17-apv-plan.md)。
6. **编辑器**：DebugUI 版可编辑 Inspector + 内建/自定义属性材质覆盖，不做 Unity 式 Editor。
7. **拾取**：简单 Entity ID + 轮廓；include/exclude 完整语义第二年。
8. **属性系统**：128B attribute 预算（world/prevWorld 占 128B 后剩 128B）+ 纹理 fallback。
9. **材质**：按 batch 绑定；材质数过多再上材质数据 buffer/图集；不做 bindless。
10. **资产**：glTF + sidecar 二进制实例组；1M 实例不靠 glTF 节点数量。

## 6. 验收 Gate

| Gate | 时间点 | 通过条件 |
|---|---|---|
| A | M2 末 | 1M 总量/≤100k 可见，1080p60（D3D11+Vulkan），无每帧全量拷贝；持久实例 buffer 路径成立 |
| A2 | M3 末 | 10k 动态 + 990k 静态稳定；全 pass 实例化；filter/state 正确 |
| B | M4 末 | 1M + 4 级联；共享可见列表；CPU 帧预算达标；无每 pass DrawItem 复制 |
| B2 | M5 末 | 逐实例常用属性在 forward/deferred/prepass/shadow 正确；属性增量上传正确 |
| C | M6 末 | T0 功能完整；1M/100k 可见 1080p60；统计/调试可用 |
| D | M8 末 | 蒙皮 + BlendShape 场景正确；性能达标 |
| E | M9 末 | Lightmap/SH 视觉正确；sidecar/材质路径可用 |
| F | M10 末 | Hi-Z 遮挡 + 拾取/轮廓/Inspector 可用 |
| G | M12 末 | 功能矩阵 ≥90%；1M 稳定；CI 截图/单元/性能回归通过 |

## 7. 性能预算（1M 总量 / 100k 可见 / 1080p60）

目标 CPU 帧预算（8 核，主线程 + Job）：

| 阶段 | 预算 |
|---|---|
| ECS 逻辑/变换更新 | 1–2 ms（仅动态子集） |
| RenderExtraction + 脏标记 | 0.5–2 ms |
| 剔除（1M 总量，4 级联 + 主相机） | 2–5 ms（并行） |
| 排序/DrawCommand 构建（100k 可见） | 1–3 ms |
| 上传（脏） | 0.5–2 ms |
| bgfx 提交 + 材质绑定 | 1–3 ms |
| 其他（阴影/后处理/UI） | 3–5 ms |

显存预算：

| 项 | 预算 |
|---|---|
| 实例数据（1M × 64–256B） | 64–256 MB |
| 索引/顶点/材质/贴图 | 1–3 GB（随场景） |
| 阴影/RT/后处理 | < 1.5 GB |
| 总计目标 | < 6 GB（8GB 卡可用） |

## 8. 变更控制

- 本文档是范围基线。任何“第一年不做/延后”的调整，先改 `docs/14-risks-decisions.md`。
- 任何新增功能必须标注属于 T0/T1/T2，并说明对 Gate 的影响。
- 不允许以“先实现再补文档”的方式绕过 Gate。
