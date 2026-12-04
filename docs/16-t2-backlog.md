# 16 T2 Backlog

> 状态：2026-11-22 初版；2026-11-23 回填 T2-02 LPPV Phase 1；2026-11-24 回填 T2-06 Inspector/材质覆盖编辑；2026-11-25 回填 T2-03 Phase 6/7/8 与 A04 Phase 1/2/3/4A/4B/4C/4D/4E；2026-11-26 回填 A04 Phase 5A/5B/5C/5D/5E/6A；2026-12-01 回填 APV 自有格式/烘焙规划与 Phase A（D120、`17-apv-plan.md`），同日回填 APV Phase B placement/`apv_bake`、Phase C 光照烘焙与 Phase D sky occlusion/动态/fallback；同日回填 T2-05 lightmap asset-side 预打包（D121）、动态驻留 Phase 1（D122）、LRU 驻留（D123）、驻留感知上传（D124）、驻留恢复分帧（D125）、恢复预算/LRU 顺序（D126）、恢复字节预算（D127）、fit 场景分帧恢复（D128）、恢复增量上传（D129）与恢复无进展退避（D130）、驻留字节统计（D131）、驻留总字节上限（D132）、LRU 滞回窗口（D133）、滞回超时驱逐（D134）、重排时驻留状态按内容迁移（D135）、重复内容 GPU alias（D136）、alias 感知驻留预算（D137）、dormant GPU texture cache（D138）、其默认启用/有界驱逐（D139）、运行时预算收缩（D140）、alias 感知原位更新（D141）、packed upload 零拷贝（D142）、fallback pack 零拷贝（D143）及 dormant cache 实际 GPU 字节计费（D144）及 resident 字节实际 storage（D145）及 resident 预算实际 storage（D146）；2026-12-02 补 D136/D137/D138/D139/D140/D141/D142/D143/D144/D145/D146 手动 alias/预算/texture cache smoke；2026-12-02 回填 D147 逐 packed layer 跳过未变化上传；2026-12-03 验证 D147 及其资产侧 layer hash 预计算（lightmap 过滤单测 37/855、完整 ecs 306/32231、hbg 287/40786，D3D11/Vulkan update/fallback smoke 通过），并回填 D148 opt-in GPU atlas（forward/deferred D3D11/Vulkan，初始实现内容变化整 atlas 重建）；同日回填 D149 atlas 同布局逐 layer 更新（只上传变化 layer、保留 handle，D3D11/Vulkan forward/deferred smoke）；同日回填 D150 atlas 动态 layer 放置与容量复用（set 重排/删除/替换不重建 texture，D3D11/Vulkan forward/deferred reorder/alloc/compact/grow smoke）；同日回填 D151 atlas 容量增长预留（增长时 capacity 预留到大于 used 的下一个 2 的幂，避免连续增长重复重建，D3D11/Vulkan forward/deferred grow/reserve smoke）。
> 2026-12-04 回填 D152/D153 lightmap GPU atlas 默认开启、跨 atlas LRU dormant cache 与帧分片 layer 上传，以及 D154 GPU deformed bounds compute/异步 buffer readback（`--skin-gpu-bounds`）；T2-01 多纹理仍仅在超过 512 MiB 单页/batch 时评估，Unity APV/Lightmap/Volume 资产导入保持冻结。
> 范围：T2 = 第一年（M0–M12）之后的功能与边界行为；不阻塞 M12 Gate，也不把冻结项写成 TODO。
> 来源：`00-scope.md` §4 T2、`renderer/docs/m12-checklist.md` 的 A/B/C/D 台账、`14-risks-decisions.md` 与 README 已知限制。

## 1. 使用规则

- 优先级：**P0** = 用户可见语义缺口或数据契约缺口；**P1** = 质量/规模增强；**P2** = 研究或边缘对齐。
- 状态：`open` 未开始；`in-progress` 已开始；`blocked` 依赖未满足；`verify` 已有实现待复测；`frozen` 平台/数据模型不可行。
- 每个 T2 项实施前必须重新阅读原实现与 HDRP 对应源码，补实际 `file:line`；不得用本清单替代源码。
- 新增开关默认关闭；关闭时对 M12 基线 0 diff。验收至少覆盖 D3D11/Vulkan、forward/deferred（适用时）、资源泄漏与 `git diff --check`。
- T2 不改变 M12 的 1M/100k 性能门禁；若某项引入常驻开销，必须单独记录预算和 fallback。

## 2. 主清单

| ID | 项目 | 当前状态 | 优先级 | 目标 | 依赖 |
|---|---|---|---|---|---|
| **T2-01** | 超大实例属性集（>32 vec4 / 512B 的完整纹理 fallback） | `done`；Phase 1/2a/2b 已支持单 layout 16MiB / 1,048,576 自定义 vec4（纹理 1,048,592 texels）；单页 512MiB，按纹理高度约束 batch capacity；超限拒绝 | P0 | M13 | 属性布局/采样器预算 |
| **T2-02** | Probe Volume / APV / Light Probe Proxy Volume | `in-progress`（LPPV Phase 1 已完成；APV Phase A 已完成：自有 `.apv` 格式/loader/validator/采样、sidecar、导入、单测与 smoke；APV Phase B 已完成：BVH/静态几何/自适应 placement/去重/validity/dilation/virtual offset/`.apv` 序列化/`apv_bake` CLI；APV Phase C 已完成：直接光 NEE/间接光路径追踪/常量天空/材质 albedo+emissive/SH 与 CLI；APV Phase D 已完成：sky occlusion 烘焙/static SH+当前天空组合/动态实体重采样/fallback/stats；APV Phase E 已完成：CPU cell 异步加载/卸载、引用计数、相机优先级、cell 偏移读取、卸载 fallback/重载重采样；APV Phase F 核心已完成：`gfx::Texture3D`、GPU brick pool/root indirection、deferred per-pixel SH ambient、`FrameSettings::AdaptiveProbeVolume` opt-in；resident-only GPU cell residency streaming 已接（`ApvCellStreamer`→`setApvStreamingVolumes`、`cellResident`、同 layout 增量上传/卸载/重载、free-list slot 复用/紧凑重建、`--apv-streaming` smoke）与基础 forward per-pixel（`updateForwardBuffer`/`apv_buffer.sc`/stage 13/4³ probe 8-corner trilinear、base+normal-map 变体、runtime mask/alpha/double-sided、`--apv-forward` smoke），Phase G L2 已完成（per-instance/deferred/forward/property/alpha/streaming；`--apv-l2`），normal/view bias、sky shading direction 已完成（deferred/forward per-pixel，HDRP `ProbeVolume.hlsl` 语义，`u_apv_sampling`），cross-brick/level blend 已完成（deferred/forward per-pixel，`--apv-brick-blend`/`--apv-multi-cell`），APV debug view 已完成（brick level/probe validity/sky occlusion，`--apv-debug=...`），bake-time denoise 已完成（有效 probe 距离加权 SH/sky occlusion 平滑，默认关闭，`--denoise-*`），probe occlusion 4 灯已完成（bake 4 channel、`.apv` section、forward/deferred per-pixel、`--apv-occlusion`），GPU 预算已接（maxBricks/maxPoolBytes 拒绝与诊断），性能压力入口 `--apv-stress`/`--apv-stress-cycle` 已补，完整动态 allocator/碎片策略与其余质量项待做，Unity APV 资产导入仍冻结；见 [17-apv-plan.md](17-apv-plan.md)） | P1 | M13+ | A04、资产管线、C04 重决策（自有 APV） |
| **T2-03** | Picking include/exclude 完整语义、SelectionOutline 边界 | `done`；slot/entity index include/exclude、compute/CPU 蒙皮拾取/轮廓、框选、逐 submesh 轮廓、alpha-clip 点选/框选与可选 GPU ID instancing 已接；picking/selection-outline 空 include 语义已对齐，层级展开由调用方负责 | P0 | M13 | 无 |
| **T2-04** | Sparse skinning、任意 influence、CPU skinning fallback | `done`；dense1/2/4 + variable sparse（含 >8）与 CPU fallback 已接，双后端逐字节一致；默认 vertex-LBS 仍只读前 4；变形 bounds 由 T2-07 可选处理 | P0 | M13 | 变形 buffer/资产管线 |
| **T2-05** | 场景流式加载、SubScene 式分块加载 | `done`（Phase 1 + 2A/2B/2C/2D/2E/2F/2G/2H/2I/2J/2K/2L/2M + D114/D115/D116/D117/D118/D119/D121/D122/D123/D124/D125/D126/D127/D128/D129/D130/D131/D132/D133/D134/D135/D136/D137/D138/D139/D140/D141/D142/D143/D144/D145/D146/D147/D148/D149/D150/D151）；实例 manifest/异步/chunk 引用计数、AssetRegistry lease、chunk-owned glTF、运行时追加、最后引用自动归还 pack owner、稳定 asset/view ID 增量 GPU 同步、source/signature（含外部 glTF 依赖）缓存失效、pack GPU 回收 smoke、chunk-owned `lodGroups`、chunk-owned per-`LightMaps` 多数组、内容 hash 去重/预计算与 asset-side 像素预打包、per-set layout、超过 8 个 active set 的 per-array 分组采样、GPU set cache/原位更新/LRU 动态驻留/驻留感知上传/驻留恢复分帧/恢复预算与 LRU 顺序/恢复字节预算/全量 fit 分帧/恢复增量上传/恢复无进展退避/驻留字节统计/驻留总字节上限/LRU 滞回与超时驱逐/重排内容迁移/重复内容 GPU alias/alias 感知驻留预算/dormant GPU texture cache（默认 8 套/64 MiB 有界驱逐、D140 运行时收缩）/D141 alias 感知原位更新、D142 packed upload 零拷贝、D143 fallback pack 零拷贝、D144 cache 实际 GPU 字节计费、D145 resident 字节实际 storage、D146 resident 预算实际 storage、D147 逐 layer 跳过未变化上传、D148/D149/D150/D151/D152/D153 GPU atlas（同 shape/format set 合并 layer base、同布局逐 layer 增量更新、动态 layer 放置/容量复用、增长 capacity 预留、默认开启、跨 atlas LRU dormant cache、帧分片异步 layer 上传）、deferred 空组裁剪、异步优先级/取消池与 refcount 0 句柄精确 unregister 已接 | P1 | M13+ | 资产管线、句柄生命周期 |
| **T2-06** | 完整 Inspector / 材质覆盖编辑 UI | `done`（应用内 DebugUI；不做 Unity Editor）；可编辑 Transform/Filter/Rendering/内建与已注册自定义属性，校验/undo/redo/JSON round-trip 已完成 | P1 | M13+ | D52、D60 |
| **T2-07** | 变形后 bounds 更新 | `done`；可选 CPU 精确重算，默认关闭；GPU bounds compute + 异步 buffer readback 已接（`--skin-gpu-bounds`） | P1 | M13 | T2-04 |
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
- Phase 2b：将 layout 预算提升到 **16MiB / 1,048,576 自定义 vec4**，`byteOffset`/`byteSize`/`vec4Count`/texel 索引改为 32-bit；`InstancePropertyTexture` 提升到 **1,048,592 texels/instance**，最大 layout 的 batch capacity 为 **31**。仍使用单张 `2048x16384` RGBA32F 页（512MiB），不引入多纹理；EG 本身也是每 batch 16MiB 连续数据，本项目单页阈值更高。超出 16MiB layout 或 512MiB 页预算时拒绝并打印原因。
- shader 仍使用现有 `hbgFetchInstanceProperty` 动态 `texels`/固定 2048 宽，无需新增变体；新增布局/纹理/容量单元测试，`ecs_graphics_tests` **254/16603**。
- 既有 ≤32 vec4 属性截图 hash 不变；D3D11 CI 通过。

**关闭条件**

1. 属性集可以超过 32 vec4，并按 batch 生成稳定布局；纹理/attribute 两种路径都有明确上限与 fallback。
2. 支持真正“任意”属性集时，按 batch 拆多张纹理或采用等价布局，并定义容量/显存 fallback；当前 Phase 2b 采用 EG 式“每 batch 连续预算 + 单页 512MiB”等价布局，16MiB layout / 1,048,592 texels / 纹理高度 fallback 已在文档和错误信息中可见。
3. 不破坏现有五属性、lightmap、SH 的 texel 约定；超限时打印一次原因。
4. 单元测试覆盖布局/对齐/超限；D3D11/Vulkan 截图在 ≤32 vec4 时与 M12 基线 0 diff。

### T2-02 Probe Volume / APV / LPPV

**缺口**

- 当前只有 per-instance SH + ambient/blend/custom；T2-02 Phase 1 已补 LPPV AABB/SH 网格，但没有 APV 数据。
- `C04` 冻结的是 Unity Lightmap/APV/Volume 资产导入；APV 改为项目自有格式与自有烘焙后不再依赖 Unity 烘焙数据。格式、烘焙、per-instance/per-pixel 和 sky occlusion 的规划见 [17-apv-plan.md](17-apv-plan.md)。

**参考**

- EG：`$EG/Unity.Entities.Graphics/Probes/LightProbeUpdateSystem.cs`、`ManageSHPropertiesSystem.cs`、`BuiltinMaterialPropertyUnity_ProbesOcclusion.cs`、`EntitiesGraphicsConversion.cs:37-44`（LPPV companion）。
- HDRP：`Runtime/Material/BuiltinGIUtilities.hlsl:108-126`（`unity_ProbeVolumeParams` 分支 + `SampleProbeVolumeSH4`）、core RP `ShaderLibrary/EntityLighting.hlsl:42-64`（LPPV SH4 三线性采样）。HDRP 探针路径另见 `renderer/docs/m12-checklist.md` A04 的源码索引。

**已做（2026-11-23，Phase 1 LPPV）**

- `ecs_lighting::LightProbeVolume{name,min,max,resolution,sh[]}`：世界空间 AABB + 非均匀 SH 网格；`resolution` 按 x 最快、再 y、再 z 展平；越界 clamp；`resolution=1` 轴退化。
- sidecar：`ecs.probeVolumes[]` + `instanceGroups[].probe={"mode":"proxyVolume","volume":"room"}`；拒绝重复 name、未知引用、错误 SH 数量、非有限值/退化 AABB。
- 导入时按实例原点三线性采样 SH，写 `BuiltinMaterialPropertyUnity_SHCoefficients` 与 `ProxyVolumeProbeTag{volumeIndex}`；`updateProxyVolumeProbeEntities` 对移动实体只 patch 变化 SH。
- `importEcsSidecar`/`SceneChunk` 传入 volume 表；`EcsSidecarImportStats` 增加 volume/probe 计数；smoke `--probe=volume` 使用 2×2×2 网格，CI `probe-volume-d3d11`/`probe-volume-vulkan` 同 hash `6D08455353D9541FDE0384BA525DEE6076DB10E45C62B1414A9EF98AF9B87DC1`。
- 不新增 `unity_ProbeVolumeSH` 3D texture/sampler，复用现有 SH texel 7–14；现有 SH/lightmap texel 布局与关闭路径的基线 hash 不变。
- 单测覆盖 AABB 三线性/clamp、错误 SH 数量、动态更新、sidecar 解析、`importInstanceGroup`/`importEcsSidecar` volume 传递；`ecs_graphics_tests` **254/16603**。

**规划与实现（2026-12-01，APV 项目自有格式/烘焙）**

- 新增 [17-apv-plan.md](17-apv-plan.md)：`.apv` header/cell/brick/probe 二进制、sidecar `ecs.apvVolumes[]`、`ProbeUsage::AdaptiveProbeVolume`、`apv_bake` 工具。
- Phase A 已完成：`src/ecs_lighting/apv.{h,cpp}`、`writeApvVolume` fixture、`sampleApvVolumeSH`、`updateApvProbeEntities`、sidecar/导入/`ApvProbeTag`、`tests/ecs_lighting/test_apv.cpp`、`--probe=apv` smoke。
- Phase B 已完成：`src/ecs_lighting/apv_bake.{h,cpp}`（`ApvBvh`、自适应 3×3×3 细分、probe 去重、validity/dilation、可选 virtual offset、常数 SH）、`src/ecs_asset/apv_bake_input.{h,cpp}`（静态 instanceGroups/mesh→三角形/闭合检测）、`tools/apv_bake.cpp`（`--scene/--sidecar/--volume/--force/--validate-only/--constant-sh`）与 `tests/ecs_lighting/test_apv_bake.cpp`。
- Phase C 已完成：`ApvBvh::intersectRay/occluded`、directional/point/spot NEE、area 8 点近似、间接光固定 bounce path tracing、常量天空、材质 albedo/emissive、L1/L2 SH、CLI `--samples/--bounces/--sky-color/--sky-intensity` 与 `tests/ecs_lighting/test_apv_light.cpp`；`--constant-sh` 保留 Phase B 回归路径。
- Phase D 已完成：`sky=occlusion` 烘焙 visibility L0/L1、static SH 排除天空、`sampleApvVolumeSHWithSky`/`combineApvSkyOcclusion`、`ApvSkyLighting.revision`/`moveEpsilon` 驱动的 `updateApvProbeEntities`、`ApvProbeTag` 缓存、APV→LPPV→ambient fallback、`ApvUpdateStats` 与 CLI `skyOcclusionRays/skyOcclusionProbes`。
- 结构对齐 Unity APV 的 3×3×3 brick / 4×4×4 probe、`3^S` cell、自适应细分、validity/dilation、virtual offset；不导入 Unity 资产，不追求二进制兼容。
- 运行时两种采样模式：`instance`（Phase A 已接，CPU 实体原点采样，复用 per-instance SH）和 `pixel`（Phase F，GPU 3D texture/brick pool + per-pixel shader；`gfx::Texture3D`、resident-only cell residency 与基础 forward per-pixel 与 runtime mask/alpha/double-sided 已补）。
- 天空两种模式：`baked`（Phase A/C 支持常量天空进 SH）和 `occlusion`（存 static SH + sky occlusion，Phase D 运行时组合）。
- 建议顺序：格式/采样（Phase A 完成）→ placement 烘焙（Phase B 完成）→ 光照烘焙（Phase C 完成）→ per-instance + sky occlusion + 动态实体（Phase D 完成）→ cell streaming（Phase E 完成）→ per-pixel。

**限制**

- LPPV 只在实体原点采样，不是 HDRP 的逐像素 3D volume；大物体内部的 SH 梯度被压平。
- volume 只支持轴对齐 AABB，不支持局部旋转/transform；动态 volume 表仍是导入时数组，chunk 内 LPPV 仅供静态采样，跨 chunk 动态更新需要后续全局 volume registry。
- APV Phase A/B/C/D/E 已实现格式/采样/导入、placement/`apv_bake`、per-instance SH、光照烘焙、sky occlusion/动态/fallback 与 CPU cell streaming；Phase F 已实现 deferred per-pixel、GPU brick pool/root indirection 与 resident-only cell residency streaming（上传/卸载/重载、free-list slot 复用/defrag、空 resident 释放）与基础 forward per-pixel（buffer/4³ probe 8-corner trilinear、base+normal-map 变体、runtime mask/alpha/double-sided），Phase G L2、normal/view bias、sky shading direction 与 cross-brick/level blend 已实现（L2 覆盖 per-instance/deferred/forward/property/alpha/streaming；bias、sky direction 与 brick blend 覆盖 deferred/forward per-pixel，debug view 覆盖三种 APV 全屏模式；bake-time denoise 与 probe occlusion 4 灯已完成，GPU maxBricks/maxPoolBytes 预算已接，`--apv-stress`/`--apv-stress-cycle` 压力入口已补），完整动态 allocator/碎片策略与其余质量项尚未实现；Unity APV 资产导入仍冻结。Phase C/D 使用常量天空作为 sky SH 输入，环境贴图/Russian roulette/运行时 denoise 未做；开放 mesh 只按表面距离判 invalid，不识别实体内部。

**关闭条件**

- [x] LPPV 可用 sidecar AABB/系数表达并双后端验证；[x] APV Phase A（格式/loader/采样/sidecar/导入/单测/smoke）；[x] APV Phase B（placement/`apv_bake`/常数 SH 单测与 CLI）；[x] APV Phase C（直接光/间接光/常量天空/材质/SH 单测与 CLI）；[x] APV Phase D（sky occlusion/动态实体/fallback 单测与 CLI）；[x] APV Phase E（CPU cell streaming/卸载 fallback/重载重采样/相机优先级单测）；[x] APV Phase F（deferred per-pixel/Texture3D/GPU brick pool/root indirection/FrameSettings opt-in/resident-only GPU cell residency/free-list slot 复用/defrag/基础 forward per-pixel）；[~] Phase G（L2、normal/view bias、sky shading direction、跨 brick/level blend、debug view、bake-time denoise、probe occlusion 4 灯已完成；GPU 预算已接，`--apv-stress`/`--apv-stress-cycle` 压力入口已补；完整动态 allocator/碎片策略与性能门禁待做）。
- [x] 不改变现有 SH texel 7–14 布局；关闭时现有 SH 基线 0 diff。

### T2-03 Picking include/exclude 与轮廓边界

**缺口**

- 当前拾取支持单点与框选；SelectionOutline 为 wireframe；compute/CPU 蒙皮后拾取已接；逐 submesh 选择按 mesh view/索引范围生效；alpha-clip 点选/框选已接。
- SelectionOutline 的边界行为（三角线、默认 vertex-LBS 的 bind pose、调试视图可见性）仍有明示限制；include/exclude 只匹配传入的精确 entity index，层级展开由调用方负责（EG 的 `HandleUtility` 列表也在包外）；GPU ID instancing 已接但默认关闭。

**参考**

- EG：`$EG/Unity.Entities.Graphics/EntitiesGraphicsCulling.cs:540-567` 的 `IncludeEntityIndices`/`ExcludeEntityIndices` 哈希集语义；HDRP `Lit.shader:354-390` ScenePickingPass、`LitData.hlsl:238-247` alpha test、`ShaderPassDepthOnly.hlsl:113-114` selection ID 输出。
- 本项目：`docs/09-occlusion-picking-lightmaps-probes.md`、D49/D50/D70。

**已做（2026-11-23，Phase 1/2/3/4/5；2026-11-24，Phase 6/7；2026-11-25，Phase 8）**

- `EcsBatchDrawSource` 新增 `setPickIncludeSlots` / `setPickExcludeSlots` / `clearPickFilters`；按 `RenderWorld` slot 过滤 `collectPickInstances` 与 `fillPickInstance`（SelectionOutline 同路径生效）。
- 语义对齐 EG `IncludeExcludeListFilter::EntityPassesFilter`：include 未设置=不过滤；include 已设置且非空=要求命中；exclude 命中优先拒绝；include 与 exclude 同时启用时先过 include 再过 exclude。EG wrapper 对空 include 的 view 语义不同：Picking 把空列表视为未启用（不过滤），SelectionOutline 保留空列表为启用（全部拒绝）；本项目 Phase 8 按 `collectPickInstances` / `fillPickInstance` 分别实现。
- smoke 增加 `--pick-include=slot`、`--pick-exclude=slot`；CPU 单测覆盖 include、空 include 的 picking/selection-outline 差异、exclude、include+exclude、clear 与 disabled entity。
- include/exclude 已支持 RenderWorld slot 与 EG entity index 两种集合；逐 submesh 选择按 `MaterialMeshInfo.submesh` 生成独立 mesh view，picking 使用该 view 的 index range。
- **Phase 3（2026-11-23）skinned pick/outline**：`EcsPickInstance` 增加 `deformedVertexOffset/deformedVertexCount`；`EcsBatchDrawSource::buildPickInstance` 从对应 DrawItem 取当前 deformation range。`ForwardRenderer::bindPickVertexBuffer` 在 `m_skinComputeActive` 时绑定 deformed vertex buffer，Picking 与 SelectionOutline 均使用；GPU compute 与 CPU fallback 一致。默认 vertex-LBS（未启用 compute）仍按 bind pose 明示限制。
- 回归场景 `--skin-bounds-test`：静态 bind pose 在原点、skin 平移到 x=20、相机对准 x=20；`--pick=0.5,0.4` 在 D3D11 GPU/CPU 与 Vulkan 均选中 `slot=1`（若按 bind pose 拾取会 miss），截图 hash `8ED819B7B8835D0EDF46655F275F7A10B623DAC86F0B2822DFE56A246C42004A`；`--select=1` 的变形轮廓 D3D11 GPU/CPU hash `701160A805E41E4D59F998D74300DE03B03BD9199F864D79D37D7F0C8EBA5CFA`，Vulkan `C1135581A30B30F972ED7C15D88EAF05D0AF1E1844D2CF53740DEB425F0D42A0`。
- **Phase 4（2026-11-23）entity index filter**：`EcsBatchDrawSource` 新增 `setPickIncludeEntities` / `setPickExcludeEntities`，用 `entt::to_entity` 取 ECS entity index（不含 version），对齐 EG `IncludeExcludeListFilter::EntityPassesFilter`（`EntitiesGraphicsCulling.cs:592-608`）与 picking/selection callback 的取列表逻辑（`EntitiesGraphicsSystem.cs:1343-1392`）。`EntityPassesFilter` 本身在空 include 启用时全部拒绝；wrapper 对 Picking/SelectionOutline 的差异见 Phase 8。exclude 为空=不过滤；entity filter 与既有 slot filter 取交集。smoke 增加 `--pick-include-entity=ID` / `--pick-exclude-entity=ID`；单测覆盖 include、empty include、exclude、entity+slot 交集与 clear。
- **Phase 5（2026-11-23）框选与逐 submesh**：`ForwardRenderer::requestBoxPick(x0,y0,x1,y1)` 复用 Picking ID target，把选区 blit 到 N×M `BGFX_TEXTURE_READ_BACK`，异步回读后对可见像素 ID 去重排序，写入 `PickResult{box, slot, slots}`；框选同样经过 slot/entity include/exclude，空区返回空列表。smoke 增加 `--pick-box=x0,y0,x1,y1`，CI 覆盖全屏、include 过滤、空框与 Vulkan。逐 submesh：`EcsPickInstance` 记录 `subMeshIndex`，picking 使用 bridge 为 `(mesh, material, submesh)` 生成的单 submesh view 的 `indexOffset/indexCount`；`GpuMesh` 生成每 submesh 的 wireframe index range，SelectionOutline 只画选中 submesh，不再对整个 mesh 画线。单测覆盖两个 submesh 的实体分别解析到 offset 0/3。
- **Phase 6（2026-11-24）alpha-clip picking**：`EcsPickInstance` 增加 `materialIndex`、`alphaClip`、有效 `baseColorFactor`/`alphaCutoff`；`EcsBatchDrawSource` 通过 `EcsBatchBuilder::readPickInstanceProperties` 读取 slot 的 `_BaseColor`/`_AlphaCutoff` 覆盖。新增 `PickingAlphaClip` pass，采样 base color map alpha、乘有效 base alpha 并按有效 cutoff `discard`；语义对齐 HDRP `Lit.shader:354-390` + `LitData.hlsl:238-247` + `ShaderPassDepthOnly.hlsl:113-114`。smoke 增加 `--alpha-clip-alpha=N`、`--alpha-clip-transparent-texture`；CI 覆盖双后端不透明命中/base alpha cutout、D3D11 透明贴图 cutout、双后端 `--material-properties` 框选。单测覆盖有效实例属性解析；`ecs_graphics_tests` **254/16603**。
- **Phase 7（2026-11-25）GPU ID instancing**：`ForwardRenderer::setPickInstancingEnabled`（smoke `--pick-instancing`）把可见的静态/非 deformed `EcsPickInstance` 按 mesh/index range/material 分组，使用 `PickingInstanced`/`PickingAlphaClipInstanced` 和 5×vec4 实例数据（world + ID + alpha threshold）一次绘制；alpha threshold 由 `cutoff / baseColor.a` 预计算。compute/CPU deformation 逐实例 range、缺失 alpha texture/program 时回退原路径；`pick_draws` 输出 instanced/fallback 统计。CI 覆盖 D3D11/Vulkan 点选、框选、alpha-clip/base alpha/透明贴图、蒙皮 fallback；全量回归 PASS（日志 `build/ci/t2_03_phase7_ci.log`）。`ecs_graphics_tests` 仍 **254/16603**。
- **Phase 8（2026-11-25）空 include view 语义**：EG 的 `GetPickingIncludeExcludeListFilterForCurrentCullingCallback` 在 Picking 下把长度为 0 的 include 数组改为 `default`，使 `IncludeExcludeListFilter` 的 `IsIncludeEnabled=false`（不过滤）；SelectionOutline 下把未创建/空数组替换为创建的空数组，使 `IsIncludeEnabled=true` 且 `IsIncludeEmpty=true`（全部拒绝）（`EntitiesGraphicsSystem.cs:1359-1373`、`EntitiesGraphicsCulling.cs:547-549/592-607`）。本项目 `collectPickInstances` 使用 Picking 语义，`fillPickInstance`（SelectionOutline）使用空 include 全部拒绝；exclude 空列表在两者均不过滤，slot 过滤仍作为项目显式过滤共用于两条路径。新增单测断言空 entity include 的 `collect` 返回全部、`fill` 返回 false；smoke 增加 `--pick-include-entity=empty`，CI `picking-empty-include-d3d11` 仍选中 `slot=1`，`outline-empty-include-d3d11` 截图为无轮廓 hash `41CB8C00C5355FD057727645101FD9B05BB8847CB802D3EF5F7671771BBAA215`；`ecs_graphics_tests` **254/16605**。全量 D3D11/Vulkan 回归 PASS（日志 `build/ci/t2_03_phase8_ci.log`）。

**关闭条件**

1. include/exclude 按实体/slot 集合过滤 culling/draw，并有 CPU 单测和双后端拾取用例。
2. 轮廓在蒙皮/morph 下至少选择“bind pose 明示限制”或更新后位置，文档写明。
3. 关闭 include/exclude 时 M10 拾取与轮廓截图不变；`PickResult`/readback 生命周期无泄漏。
4. 框选返回去重 slot 列表并尊重 include/exclude；逐 submesh 的 picking index range 与 outline wireframe range 一致。
5. alpha-clip 表面按 `_BaseColorMap.a * _BaseColor.a` 与有效 `_AlphaCutoff` 参与点选/框选；D3D11/Vulkan smoke 覆盖命中与 cutout，且关闭该路径时基线 0 diff。
6. 可选 GPU ID instancing 在静态场景合并 draw，deformed/缺纹理实例回退逐实例；D3D11/Vulkan 点选/框选结果与默认路径一致且无泄漏。
7. picking 的空 entity include 视为未启用（不过滤），SelectionOutline 的空 entity include 保留为启用（全部拒绝）；单测覆盖两种路径，slot 过滤语义不混淆。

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
- 双后端 320×180 截图与 GPU 路径逐字节一致：skin hash `8B0C3173D1AB44BA57FBC1A0463671BD8CC0197BC9DA88463981838D063F45F6`，skin+morph hash `8BF8F9F76E4DEFD8223FA28EE6C0C67D831107ADD6174243B831F45E005E23C3`；已加入 CI 的 D3D11/Vulkan 用例。D98 扩到 32 target：`--morph-targets=9` 的 9th-target 变形 D3D11/Vulkan GPU 与 D3D11 CPU 同 hash `E7A0D97D22C5FF8248026D4DE3B509486F2B28BF93B955B0E21024C7A5A2C024`，1-target 基线不变。
- 单测覆盖 CPU 1/2/4 与 12 influence 混合、position-only 输出、`DeformationFrame` CPU 标记与数据落位；`ecs_graphics_tests` **254/16603**。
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

- Unity Entities `SceneSystem`/SubScene 分块语义；EG `FrozenStaticRendererSystem.cs:20-39` 按 `SceneSection` 分组并写 `FrozenRenderSceneTag{SceneGUID, SectionIndex, HasStreamedLOD}`，`FrozenRenderSceneTagProxy.cs:16-27`；`RenderBoundsUpdateSystem.cs:56-73` 按 section 聚合 bounds。
- EG 资产注册/`RenderMeshArray` 生命周期：`RenderMeshArray.cs:137-465` 用 mesh/material 数组与 128-bit hash 去重；`EntitiesGraphicsSystem.cs:400-510` 每帧 diff 唯一 shared component，消失时 `UnregisterMaterialsMeshes` 并释放 `Materials/Meshes` 数组。
- 本项目：`docs/07-asset-pipeline.md`、`docs/04-batching-gpu-memory.md`；`$HBG/src/asset/scene_loader.*` 的整场景入口。

**已做（2026-11-23，Phase 1：实例分块流式）**

- 新增 `src/ecs_asset/scene_streaming.*`：`SceneChunk`/`SceneChunkDesc`、`loadSceneChunkFile`、`loadSceneChunkManifest`；manifest 格式 `{"chunks":[{"name":"...","sidecar":"..."}]}`，相对 sidecar 按 manifest 目录解析，重复 name 拒绝。
- `SceneStreamer` 支持 sync `load`/`loadFile`、async `requestLoad` + `poll`、`release` 引用计数；同一块重复 acquire 不重复导入；异步 worker 只读 sidecar/`.ecsinst`，提交在拥有 ECS World 的线程完成。
- 失败回滚：`importInstanceGroup` 增加可选 imported entities 输出；chunk 内任一 group 导入失败时销毁本 chunk 已创建实体，异步解析失败/取消不留下实体；修复后同一 name 可重试。
- 卸载销毁 chunk 实体；`DirtyObserver`/`extractDirty` 走既有 removal → `RetiredBatchSlot` → `BatchBuilder` release/复用路径。单测把 `RenderWorld` free-slot 复用与 `BatchTable` release 组合验证。
- 限制：无 `assetPacks` 时 mesh/material/texture 仍由场景级 `AssetRegistry` 共享且不按 chunk 释放；`lodGroups` 已在 Phase 2H、chunk lightmap 已在 Phase 2I/2L/2M + D114/D115/D116/D117/D118/D119/D121/D122/D123/D124/D125/D126/D127/D128/D129/D130/D131/D132/D133/D134/D135/D136/D137/D138/D139/D140/D141/D142/D143 以 per-chunk `LightmapSet` + 内容 hash 去重/预计算/像素预打包 + per-set layout + per-array 分组 + GPU set cache/原位更新/LRU 动态驻留/驻留感知上传/驻留恢复分帧/恢复预算与 LRU 顺序/恢复字节预算/全量 fit 分帧/恢复增量上传/恢复无进展退避/驻留字节统计/驻留总字节上限/LRU 滞回与超时驱逐/重排内容迁移/重复内容 GPU alias/alias 感知驻留预算/dormant GPU texture cache（D139 默认 8 套/64 MiB，D140 运行时收缩，D141 alias 更新保护，D142/D143 零拷贝上传） + deferred 空组裁剪接入 chunk 流式；后台优先级/取消任务池已由 Phase 2J 补齐。
- 关闭条件满足：重复加载/卸载、异步失败回滚、1M 切换后 `resource-live live=0`。

**已做（2026-11-24，Phase 2A：AssetRegistry 句柄引用计数）**

- `AssetRegistry` 为 mesh/material/image/skin 维护引用计数；`add*` 初始为 1（场景 owner），新增 `acquire`/`release`/`*RefCount` 和 `AssetRegistryStats`（总引用、被 lease 资产数）。
- `SceneStreamer` 在成功导入前收集 chunk 使用的 mesh/material 及 material 的 image 引用，按 chunk 去重后 acquire；实体销毁后 release。重复 acquire 同一 chunk 不重复持有资产；校验/导入失败不留下半更新引用。
- chunk material 引用未知 image 时在提交前拒绝；`SceneChunkState::Failed` 时 `assetLeases=0`。
- smoke 新增 `stream_assets leases=2 mesh_refs=2 material_refs=2` 与 `stream_cleanup_assets leases=0 mesh_refs=1 material_refs=1`，验证 alpha→beta 切换和卸载后的 lease 归还。
- 对齐 EG `RegisterMaterialsAndMeshesSystem.cs:400-510` 的“按使用集合注册/注销”生命周期；本阶段只做 CPU 侧句柄引用计数，GPU `UnregisterMesh/UnregisterMaterial` 留到后续 Phase。

**已做（2026-11-24，Phase 2B：chunk-owned glTF asset packs）**

- sidecar 新增 `ecs.assetPacks: [{ "name": "...", "gltf": "..." }]`；`loadSceneChunkFile` 在异步 worker 内用 `asset::GltfLoader` 加载 glTF，chunk 不提前改全局 registry。
- 提交时用 `importSceneAssets` 将 pack 的 image/mesh/material 以 `chunk#generation/pack/name` 前缀注册到 `AssetRegistry`；实例组优先解析 chunk 本地 mesh/material 名，再回退场景级资产。
- 同一 chunk name 的已导入资产缓存，卸载后重新加载复用原句柄，避免重复注册；缓存资产沿用 Phase 2A 的 lease 引用计数。
- `SceneStreamerStats` 增加 `packAssets`/`cachedAssetPacks`；sidecar 重复 pack name、缺失 glTF、非法 glTF 均报错。
- pack cache 保留句柄映射以支持重载复用；最后一个 chunk 引用释放（或加载失败/取消）时自动释放 cache 的 scene-owner 引用，保留 dormant cache，下一次 bridge sync 压缩并触发 GPU 重建；Phase 2E 在复用时按 source/signature 校验；`evictAssetPack` 仅用于显式清除 dormant CPU cache。

**已做（2026-11-24，Phase 2C：运行时资产追加）**

- `EcsRenderSceneBridge::sync` 在资产集合变化时重建 image/material 映射，重映射材质的纹理引用和 mesh view 的 material 索引；对象在同一个 sync 中重建。
- `MaterialSystem::sync` 支持新增 mesh（VB/IB）、material（纹理/变体/uniform）和 decal 的 GPU 资源；Phase 2G 起按稳定 ID 增量复用，不再因 `assetRevision` 变化整组重传；新增 mesh 创建失败会回滚本次新增并保留旧资源。`ForwardRenderer::render` 每帧在构建 draw list 前调用该同步，因此 renderer 初始化后才加载的 chunk/pack 资产可被绘制。
- 单测新增 bridge 初始化后追加 image/material/mesh 并同步对象、material/mesh view 映射的覆盖。

**已做（2026-11-24，Phase 2D：引用归零与显式 GPU 资源重建）**

- `SceneStreamer::evictAssetPack(chunkName)`：chunk 必须已 release（Loaded/Loading 时拒绝），释放 pack cache 的 scene-owner 引用并删除 cache；`SceneStreamer` 析构会释放全部 pack cache。
- refcount 归零后，`EcsRenderSceneBridge::syncAssets` 自动重建 image/material 数组和 registry→scene 索引映射，跳过已释放资产并压缩纹理/material 引用；mesh view 清空后按当前 RenderWorld 重建。
- `RenderScene` 增加 `assetRevision`；Phase 2D 的 `MaterialSystem::sync` 在 revision 变化或集合收缩时销毁旧 GPU 状态并重新上传存活集合。Phase 2G 起改为按稳定 ID 增量 diff，仍保留 `assetRevision` 作为渲染侧变更提示。
- 这等价于 EG `RegisterMaterialsAndMeshesSystem` 的注销效果；`RenderScene` 仍保持紧凑数组，但 GPU 侧按稳定 ID 复用，不再整组重传。
- 单测覆盖 pack eviction、refcount 归零、bridge 压缩、存活 material 的纹理/material 索引重映射。

**已做（2026-11-24，Phase 2E：asset-pack 缓存失效）**

- `SceneAssetPack` 记录 `source` 和 `sourceVersion`（`last_write_time` 与 `file_size` 的混合值）；`loadSceneChunkFile` 解析 glTF 后填充，不改变加载/导入顺序。
- `AssetPackAssets` 增加 signature，包含 pack 名、source/sourceVersion 和 scene mesh/material/image 名称；`importAssetPacks` 复用同名 chunk cache 前比较 signature，不匹配时先 `releaseAssetPackAssets` 旧 cache owner，再按当前 chunk 重新 import，匹配时继续复用原句柄。
- 对齐 EG `EntitiesGraphicsSystem.cs:452-507`：RenderMeshArray 的 shared version 或 128-bit hash 变化时先 `UnregisterMaterialsMeshes` 旧数组再注册新数组；本阶段用 source/signature 作为同名 chunk 的 cache 版本，避免切换 sidecar/glTF 后复用旧资产。
- 单测覆盖同路径 glTF 重写（版本变化）、同名 chunk 切换到不同 glTF 源、以及外部 `.bin` 依赖变化；Phase 2G 起 signature 同时覆盖 `buffers[].uri` / `images[].uri` 的文件路径、大小和时间戳。

**已做（2026-11-24，Phase 2F：最后引用自动归还 pack owner）**

- `AssetPackAssets` 增加 `ownsAssets`；最后一个 chunk 引用释放、导入失败或异步取消时，cache 保留句柄映射但 `releaseAssetPackOwnership` 把 pack 的 scene-owner 引用降到 0，下一次 `EcsRenderSceneBridge::syncAssets` 看到 refcount 0 后压缩 image/material/mesh 并递增 `assetRevision`，`MaterialSystem` 随之释放并重建 GPU 资源。
- cache 命中时若处于 dormant 状态，`acquireAssetPackOwnership` 重新获取同一批 mesh/material/texture 句柄，再建立 chunk lease；因此重载复用原句柄，但 GPU 资源已经过一轮释放/重建。
- 该语义对齐 EG `EntitiesGraphicsSystem.cs:452-507` 在没有 live RenderMeshArray 时 `UnregisterMaterialsMeshes` 的 GPU 注销行为；本项目 `AssetRegistry` 不删除索引槽位，因此把 CPU 句柄映射保留为 dormant cache，`evictAssetPack` 只负责最终清除 cache。
- 单测覆盖 release 后 refs 归零、bridge 自动压缩、reload 复用同一句柄并重新追加对象，以及 dormant cache 的 evict/cache-invalidation 路径。

**已做（2026-11-24，Phase 2G：稳定 ID 增量 GPU 同步、外部依赖签名、回收 smoke）**

- `AssetRegistry` 暴露 `meshAssetId/materialAssetId/imageAssetId/skinAssetId`，`RenderScene` 增加并行的 `meshIds/materialIds/imageIds`；bridge 为每个 mesh view 分配稳定的 `m_meshViewIds`，即使 image/material 压缩导致 scene index 变化，GPU 侧仍能识别同一资源。
- `MaterialSystem::sync` 改为按稳定 ID diff：mesh 复用旧 VB/IB，material 按纹理依赖 key/uniform 数据复用，纹理缓存以 image ID 为 key；只销毁消失的图像纹理、mesh buffer 和 material 槽位，新增资源才上传。这样仍有 live 的默认场景资产不会因 pack 压缩而重传。
- `SceneAssetPack` 的 `sourceVersion` 现在同时统计 glTF 文件及 JSON 中外部 `buffers[].uri`/`images[].uri` 的文件路径、大小和时间戳；外部 `.bin`/纹理变化会触发 cache invalidation，不再要求显式 evict。
- smoke 新增 `--stream-pack-test=N`：alpha/beta 使用 chunk-owned glTF pack，切换与 cleanup 后输出 `stream_cleanup_gpu mesh_uploads=... mesh_releases=... material_releases=... texture_releases=...`，并继续走 `resource-live live=0` 检查；CI 覆盖 D3D11/Vulkan。
- 单测新增 AssetRegistry 稳定 ID、bridge 压缩后 image/material/mesh ID 保持、release/reload 后同一个 mesh view ID 复用，以及外部 `.bin` 变化触发 pack cache invalidation。

**已做（2026-11-24，Phase 2H：chunk-owned `lodGroups` 流式）**

- 参考 EG `LODGroupBaking.cs:10-37`：超过 8 级拒绝；`worldSpaceSize / screenRelativeHeight` 生成最多 8 个距离，`LocalReferencePoint` 写入 `MeshLODGroupComponent`；`MeshRendererBakingUtility.cs:18-24/133-143/196-207` 为每个 LOD 子实体写 `MeshLODComponent{Group, LODMask = 1 << level}`；`LODRequirementsUpdateSystem.cs:49-98` 由 mask 生成 `LODRange`，`:205-248` 生成无父组的 root range `[0, 1048576]`，`:253-320` 生成组/实例世界参考点；`FrozenStaticRendererSystem.cs:20-39` 用 `HasStreamedLOD` 表示 section 0 之外存在流式 LOD。
- sidecar `lodGroups` 增加可选 `size`、`referencePoint` 和每级 `material`；解析时拒绝重复组名、非有限/非正 size、非有限参考点、超过 8 级、非正/非递减 `screenRelativeHeight`，并校验 `instanceGroups[].lodGroup` 引用。
- `createLODGroupEntity` 创建非渲染 group 实体：`LocalToWorld` identity、`MeshLODGroupComponent`（距离 = `size / screenRelativeHeight`，unit 之后为 +inf）、`LODGroupWorldReferencePoint`。group 实体由 chunk owner 管理，卸载/失败/析构时与子实体一起销毁。
- chunk 内每个 `instanceGroups[]` 若引用 `lodGroup`，按 LOD 级展开为 N 个内部导入项，共享同一 `InstanceBlob`；每个导入项使用该级 mesh 和可选 material，`InstanceLOD` 传入 `1 << level`。`importInstanceGroup` 为每个实例写 `MeshLODComponent`、`LODRange`、`LODWorldReferencePoint`（实例平移）以及 root `LODRange`/参考点；所有 LOD 级 mesh/material/texture 都进入 chunk lease，卸载时统一归还。
- 非流式 `importEcsSidecar` 走同一 `createLODGroupEntity` + 逐级导入路径；失败时回滚本次创建的子实体和 group 实体。`SceneStreamerStats` 增加 `lodGroups`，`EcsSidecarImportStats` 同样记录 group 数。
- 限制：只支持单层 LOD group，`parentGroup` 为空，不实现 deep HLOD（EG 也对 deep HLOD 抛 `NotImplementedException`）；每级距离使用 sidecar `size`，不乘 group transform scale；流式批处理没有 group 层级变换，因此实例 LOD 距离使用每个实例的平移参考点，而不是 EG 的共享 group world reference。所有 LOD 级资源随 chunk 加载/卸载，不做“只驻留当前级”。
- 单测覆盖 sidecar size/referencePoint/material 解析、重复/未知/递减校验、`createLODGroupEntity` 距离、`importEcsSidecar` 逐级实体和 `SceneStreamer` 逐级实体、mask/range/material 映射、卸载销毁 group/子实体与 lease 归还。

**已做（2026-11-24/12-02，Phase 2I/2L/2M + D114/D115/D116/D117/D118/D119/D121/D122/D123/D124/D125/D126/D127/D128/D129/D130/D131/D132/D133/D134/D135/D136/D137/D138/D139/D140/D141/D142/D143/D144/D145/D146/D147：chunk-owned lightmap per-`LightMaps` 多数组 + 内容去重/预计算/像素预打包 + per-set layout + >8 active set + GPU set cache/原位更新/LRU 动态驻留/驻留感知上传/驻留恢复分帧/恢复预算与 LRU 顺序/恢复字节预算/全量 fit 分帧/恢复增量上传/恢复无进展退避/驻留字节统计/驻留总字节上限/LRU 滞回与超时驱逐/重排内容迁移/重复内容 GPU alias/alias 感知驻留预算/dormant GPU texture cache（D139 默认 8 套/64 MiB，D140 运行时收缩，D141 alias 感知原位更新，D142 packed upload 零拷贝、D143 fallback pack 零拷贝，D144 cache 实际 GPU 字节计费，D145 resident 字节实际 storage，D146 resident 预算实际 storage，D147 逐 layer 跳过未变化上传）+ deferred 空组裁剪）**

- 参考 EG `LightMaps.cs:13-114`：一个 `LightMaps` 按 color/direction/shadowMask 组合数组；`RenderMeshBakingContext.cs:31-71/128-187` 用 `LightMapKey` 内容 hash 命中 `m_LightMapArrayCache`。D113 对 `LightmapSet` 的尺寸、格式与像素做 64-bit hash 并逐层比较，重复 chunk 共享 set。
- D114 参考 EG `GetLightMappedMaterial` 的 per-`LightMaps` flags：Pass 增加 `lightmapSetParams[8]`（stride/hasDirections/hasShadowMask），DeferredLightmap 按像素 set 选择；Forward/GBuffer 为每个 item 上传对应 set 参数，因此不同 set 可有不同 direction/shadowMask 布局；streamer 不再拒绝 layout 不同的 chunk。deferred shader 单独重编，forward/GBuffer 二进制保持原布局。
- `SceneChunk` 增加 `asset::LightmapSet lightmaps`；`loadSceneChunkFile` 在异步 worker 内按 chunk sidecar 目录执行 `loadLightmapSet`，移除“chunk 不允许 lightmap”的旧限制。
- D115 参考 EG `LightMaps.cs:13-49` 与 `RenderMeshBakingContext.cs:131-187/200-253`：renderer 保留全部 active set，Forward/GBuffer 按 item/batch 绑定，DeferredLightmap 每 8 个 set 一组，`u_pass_lightmapGroupParams` 记录 base/count/total，超过一组时重复 additive fullscreen pass；G-buffer alpha 改为 `0.5`（SH）或 `1+set`（lightmap），不再受 `1+set/16` 的 16-set 上限。
- D116 为 packed lightmap 纹理增加跨 revision 内容缓存：`ensureLightmapTexture` 按 color/direction/shadowMask 内容 hash 匹配上一版仍有效的 Texture2DArray，命中则复用；只有新增/变更 set 重新打包上传，删除或重排 set 时释放未被复用的旧纹理并按新顺序更新 `lightmapSetLayouts`。`FrameDiagnostics` 增加 `lightmapTextureCreates/Reuses/Releases`；失败路径清理新旧纹理，避免半更新。
- D117 裁剪 deferred lightmap 的空组：`addDeferredLightmapPass` 扫描本帧 `m_gbufferDrawList`，只有带 lightmap property 且使用 instance-property texture 的 item 所在 `set/8` 组才调度 additive pass；`FrameDiagnostics` 增加 `lightmapActiveGroups`，`lightmapGroups` 仍表示总组数。
- D118 预计算 lightmap 内容 hash：`asset::computeLightmapSetContentHash` 成为唯一实现，`LightmapSet` 保存 `contentHash/contentHashValid`；`loadLightmapSet`、streamer 和 bridge 在加载/同步时填充，renderer 的 D116 缓存不再每次 revision 扫描全部像素，仅在未预计算时回退。`FrameDiagnostics` 增加 `lightmapHashComputes/lightmapHashReuses`。
- D119 changed set 原位更新：D116 的 exact-reuse 先预留旧 handle，再对未复用且尺寸/层数/格式相同、行 pitch 可上传的旧 Texture2DArray 逐 layer `updateTexture`，避免 changed set 销毁/重建；无匹配才 create。`FrameDiagnostics` 增加 `lightmapTextureUpdates`，smoke 新增 `--lightmap-update-test`。
- D121 asset-side 预打包：`LightmapSet` 携带共享 `packed` 数据，`loadLightmapSet` 在流式 worker 内完成 color/direction/shadowMask 合并与 RGBA8/RGBA32F 转换；streamer/bridge 为未预打包 set 补齐，renderer 直接上传 packed 像素，仅对缺失/格式不匹配 set 回退同步打包。`FrameDiagnostics` 增加 `lightmapPackComputes/lightmapPackReuses`，GPU 上传仍在渲染线程。
- D122 动态驻留 Phase 1：默认 resident set budget=32；draw list 完成后统计 gbuffer/transparent 实际采样 set，总量超预算时释放 inactive set 的 GPU Texture2DArray、保留 CPU `packed` 数据，槽位留空；active 集合变化后按 packed 数据重建。`FrameDiagnostics` 增加 `lightmapResidentSets/lightmapResidentSetBudget`，smoke 新增 `--lightmap-residency-test`。
- D123 LRU 驻留：在 D122 基础上保留 `budget - activeCount` 个最近活跃的 inactive set（`m_lightmapLastActiveFrame`），只释放更旧的 inactive set；默认 budget 仍 32。smoke 新增 `--lightmap-residency-lru-test`，9-set/active1/budget3 输出 `resident=3`。
- D124 驻留感知上传：init 和 revision 变化不再先上传全部 `lightmapSets`；budget>0 时只置 dirty，build draw list 后按 active+LRU 选择 resident set 并只创建/更新这些 Texture2DArray。budget=0 保持全量上传，legacy `scene.lightmaps` 仍即时上传。9-set 首帧 budget=1/3 分别 `creates=1/3`、`releases=0`；smoke 新增 `lightmap_resident_uploads` 校验。
- D125 驻留恢复分帧：active set 和已有有效纹理立即上传；目标 resident 中缺失的非 active texture 每帧最多恢复 2 个，其余保持空并在后续帧继续；`m_lightmapResidentSetMask` 记录目标集合，`FrameDiagnostics.lightmapResidentPendingSets` 报告待恢复数。smoke 新增 `--lightmap-residency-restore-test`：budget4/frames1 输出 `resident=3 pending=1 creates=3`，frames4 后补齐为 `resident=4 pending=0 creates=4`。
- D126 恢复预算与 LRU 顺序：`m_lightmapResidentUploadBudget` 默认 2（0 表示不限），可通过 `setLightmapResidentUploadBudget` / `--lightmap-restore-budget=N` 配置；缺失非 active resident 按 `m_lightmapLastActiveFrame` 从新到旧恢复。restore budget=1 时 budget4/frames1 输出 `resident=2 pending=2 creates=2`，diagnostics 增加 `lightmapResidentUploadBudget`。
- D127 恢复字节预算：`asset::lightmapSetUploadByteSize` 用 packed 实际大小或 width×height×layers×texelBytes 估算；`m_lightmapResidentUploadByteBudget` 默认 64 MiB（0 不限），恢复候选同时受 set 数和字节预算限制。smoke 新增 `--lightmap-restore-bytes=N`；`--lightmap-restore-budget=0 --lightmap-restore-bytes=1` 时 budget4/frames1 输出 `resident=1 pending=3 creates=1`，默认预算下既有输出不变；diagnostics 增加 `lightmapResidentUploadByteBudget`。
- D128 fit 场景分帧：移除 `totalSets <= residentBudget` 的全量首帧上传捷径；所有 set 数都统一走 active 立即上传 + 非 active resident 按预算/LRU/字节分帧恢复。新增 `--lightmap-residency-restore-fit-test`（4-set/active1/budget4）：frames1 输出 `resident=3 pending=1 creates=3`，frames4 输出 `resident=4 pending=0 creates=4`；D122/D123/D125/D126/D127 输出及 cache/update 计数不变。
- D129 恢复增量上传：pending restore 帧在非 dirty、数组尺寸匹配且没有待释放旧纹理时，只创建缺失的 Texture2DArray 并原位更新 `m_lightmapTextures/layouts/hashes`，不再每帧全量重建；随后重算 `m_lightmapParams`。完整 ensure 仍负责 revision/cache、淘汰和失败回退。smoke 新增 `lightmap_resident_incremental uploads=N`；fit frames4 输出 `creates=4 incremental=1 pending=0`，9-set budget1 frames4 输出 `creates=4 incremental=2`；D122/D123/cache/update 输出与截图 hash 不变。
- D130 恢复无进展退避：没有 active 缺失、没有可恢复候选且没有待释放旧纹理时，只更新 active mask 并置 stall；后续 dirty/active/mask 不变时提前返回，避免 bytes 预算永远装不下候选时每帧重复排序和增量调用。`FrameDiagnostics` 增加 `lightmapResidentRestoreStalled`，smoke pending 行追加 `restore_stalled=N`；bytes=1 frames1 `stalled=0`，frames4 `resident=1 pending=3 incremental=0 stalled=1`。
- D131 驻留字节统计：`updateLightmapResidencyByteStats` 按 `lightmapSetUploadByteSize` 汇总 resident 纹理字节和 pending 字节；smoke 输出 `lightmap_resident_bytes resident=N pending=N`。fit frames1 为 `6720/1936`，fit frames4 为 `8656/0`，bytes=1 为 `1024/7632`；D131 按 set 逻辑大小累计，D145 已改为已驻留纹理实际 storage、pending 仍用逻辑估算。
- D132 驻留总字节上限：新增 `m_lightmapResidentByteBudget`（默认 0 不限）、`--lightmap-resident-bytes=N` 与 diagnostics。resident 选择在 set 数预算外累计 active+LRU 候选字节，超限候选跳过；9-set/budget4/cap3000/frames1 为 `resident=2 resident_bytes=2624 pending=0`，cap5000 为 `resident=3/4560`，cap1000 仅 active `1024`。active 超限仍驻留；D132 按逻辑 set bytes 估算，D146 起已有共驻留纹理按实际 storage、缺失候选仍逻辑估算。
- D133 LRU 滞回窗口：参考 HDRP `TextureCache` 的帧龄 LRU，`m_lightmapLastActiveFrame` 用 `UINT64_MAX` 表示从未 active；`setLightmapResidentRetentionFrames` 默认 0，重算 resident 时最近 N 帧内 inactive 的 set 可在 set budget 外保留，仍受总字节上限约束。`--lightmap-residency-switch-test` 9-set/budget1/frames6 交替 set0/1：retention=2 为 `resident=2 creates=2 releases=0`，retention=0 为 `resident=1 creates=6 releases=5`。
- D134 滞回超时驱逐：active 长期不变时，D133 的 grace set 可能一直超预算；每帧在 resident 数大于 `max(activeCount, setBudget)` 时检查 inactive resident 帧龄，超过 retention 即强制重算并淘汰过期 grace。新增 `--lightmap-residency-retention-expiry-test`：active 序列 0/1/0/1/1/1，frames6、retention2 时最终 `resident=1 creates=2 releases=1 pending=0`；D133 持续交替仍 `resident=2 creates=2 releases=0`。
- D135 重排时驻留状态按内容迁移：`lightmapRevision` 变化时用旧 `m_lightmapSetHashes` 与新 `contentHash` 映射，迁移 `lastActive`/resident/active mask，避免 set 重排把 grace 状态错误落到新 index；纹理复用仍由 D116 hash cache 完成。`--lightmap-residency-reorder-test`：4-set/budget1/retention2，active 2→1 后帧2重排 `[2,1,3,0]`，最终 `resident=2 creates=2 releases=0 pending=0`。仅迁移 `contentHashValid` 的 set。该用例同时暴露并修正 D133 排序器 never-active 误比较索引的问题。
- D136 重复内容 GPU alias：参考 EG `LightMapKey`/`m_LightMapArrayCache` 对相同内容复用同一 `LightMaps`，renderer 的 `ensureLightmapTexture` 与 incremental 恢复路径按 hash+尺寸+层数+格式+layout 复用已解析 GPU handle，避免重复 set 再创建 Texture2DArray；旧纹理释放按 handle 去重，仅销毁不再被新 set 引用的纹理。`--lightmap-alias-test`：3-set 中 set1 复制 set0，帧1 裁到单 set，D3D11/Vulkan 输出 `lightmap_gpu_alias sets=1 creates=2 aliases=1 releases=1`、`resource-live live=0 leaked=0`。仍不是 GPU atlas。
- D137 alias 感知驻留预算：D136 的重复 handle 不应重复消耗 D132/D127 字节预算。`makeLightmapBudgetKey` 用内容 hash+尺寸+层数+格式+layout 识别同一纹理；resident 选择与 `updateLightmapResidencyByteStats` 对重复 key 只计一次字节，alias set 仍占一个 set 名额但额外字节为 0。`--lightmap-alias-budget-test`：3-set `[A,A,B]`、cap=3000、active set0，D3D11/Vulkan 输出 `lightmap_gpu_alias_budget sets=3 resident=3 resident_bytes=2624 creates=2 aliases=1 pending_bytes=0`；既有 9-set cap3000 `2624/0` 与 fit `8656/0` 不变。
- D138 dormant GPU texture cache：参考 EG `LightMapBakingContext::m_LightMapArrayCache` 和 HDRP `TextureCache` 的 LRU slice，被 D122/D123/D135 驱逐或 revision 移除的 packed Texture2DArray 不再立即销毁，而是按 `LightmapBudgetKey` 暂存；恢复 active/resident 时先接管 cache handle，避免重新 pack/upload。D138 引入时默认 `setBudget=0` 关闭，D139 已改为 renderer 默认 8 套/64 MiB（0 仍关闭）；`setLightmapTextureCacheBudget`/`--lightmap-texture-cache=N` 可覆盖，LRU 超出驱逐；D136 共享 handle 仅在无当前 set 引用时进入 cache。`--lightmap-texture-cache-test`：3-set sparse、budget1、cache2、帧0/1/2 active 0/1/0，D3D11/Vulkan 输出 `lightmap_gpu_texture_cache sets=3 creates=2 hits=1 evictions=0 releases=0 cached=1 cached_bytes=4096`、`resource-live live=0 leaked=0`；默认 cache=0 时 cache/update/alias/switch/reorder 输出不变。
- D139 dormant cache 默认启用/有界驱逐：参考 EG `LightMapBakingContext::m_LightMapArrayCache` 的转换生命周期缓存和 HDRP `TextureCache` 固定容量 + LRU，D138 的 renderer 默认改为 8 套/64 MiB，0 仍关闭；smoke 旧 cache/update/alias/switch/reorder 用例显式 cache=0 保持既有输出。新增 `--lightmap-texture-cache-eviction-test`：4-set、cache1、active A→B→A→C，frame0/1/2/3 依次命中/驱逐，D3D11/Vulkan 输出 `lightmap_gpu_texture_cache_eviction sets=4 creates=3 hits=1 evictions=1 releases=1 cached=1 cached_bytes=1024`、`resource-live live=0 leaked=0`。
- D140 cache 预算运行时收缩：`setLightmapTextureCacheBudget` 改变时置 trim pending，每帧 `updateLightmapResidency` 开头按固定容量/LRU 语义驱逐到新 set/byte budget，`budget=0` 直接清空；复用 `evictOldestCachedLightmapTexture` 并计入 releases/evictions。`--lightmap-texture-cache-shrink-test`：4-set、cache4、帧3后降到1、active A→B→A→C，D3D11/Vulkan 输出 `lightmap_gpu_texture_cache_shrink sets=4 creates=3 hits=1 evictions=1 releases=1 cached=1 cached_bytes=1024`、`resource-live live=0 leaked=0`；默认 cache=0 的既有用例不变。
- D141 alias 感知原位更新：参考 HDRP `TextureCache` 每个 slice 固定一个 hash、EG 共享 `LightMaps` 转换后不再改写，`ensureLightmapTexture` 先收集所有 exact-reuse handle，D119 原位更新只选择未被 reserved、且本轮未 update 过的旧 handle；alias 组中仍有 set 复用旧 handle 时改为 create，两个 alias set 同时变化时也只更新一次旧 handle。新增 `--lightmap-alias-update-test`（只改 alias 组一个 set）与 `--lightmap-alias-update-all-test`（两个 set 改为不同内容）：D3D11/Vulkan 分别输出 `lightmap_gpu_alias_update sets=3 creates=3 updates=0 reuses=2 aliases=1 releases=0` 和 `sets=3 creates=3 updates=1 reuses=1 aliases=1 releases=0`；修复前错误输出 `creates=2 updates=1` / `creates=2 updates=2`。既有 update/alias/cache/switch/reorder smoke 不变。
- D142 packed upload 零拷贝：参考 HDRP `TextureCache.UpdateSlice`/EG `LightMaps.CopyToTextureArray` 直接使用源数据，`TextureDesc` 增加可选 `dataOwner`，`Texture::create/update` 对带 owner 的上传使用 `bgfx::makeRef`，由 release callback 持有 `shared_ptr<const LightmapPackedData>`，避免 D121 prepacked 数据再被 `bgfx::copy` 分配/复制；fallback pack 仍复制。diagnostics 增加 `lightmapUploadZeroCopy/lightmapUploadCopied`，`--lightmap-update-test` 增加 `lightmap_upload zero_copy=4 copies=0`，D3D11/Vulkan 通过；仍有渲染线程 create/update，不是真正异步上传。
- D143 fallback pack 零拷贝：renderer 自身 `packLightmapSet` 的 fallback buffer 改为 `shared_ptr<vector<uint8_t>>` 并作为 `dataOwner` 交给 bgfx，使 prepare/fallback 两条 lightmap 上传路径都走 `makeRef`；`lightmapUploadCopied` 仅在调用方无 owner 时保留。新增 `--lightmap-pack-fallback-test`：直接修改 `bridge.scene().lightmapSets[1]`、清空 `packed` 并 bump revision 强制 fallback；D3D11/Vulkan 输出 `lightmap_gpu_fallback sets=3 creates=3 updates=1 reuses=2 releases=0`、`lightmap_pack computes=1 reuses=3`、`lightmap_upload zero_copy=4 copies=0`、`resource-live live=0 leaked=0`；修复前为 `zero_copy=3 copies=1`。
- D144 dormant cache 实际 GPU 字节计费：参考 HDRP `TextureCache` 按实际 cache 分配管理，`cacheOrDestroyLightmapTexture` 对有效 `Texture` 使用 `sizeBytes()`（bgfx `storageSize`）作为 cache entry bytes，为 0 才回退逻辑估算；cache set/byte budget、`cached_bytes` 与 D140 trim 都按实际 GPU 占用执行。现有 cache/eviction/shrink smoke 的 `cached_bytes` 不变，D3D11/Vulkan 通过。
- D145 resident 字节实际 storage：`updateLightmapResidencyByteStats` 改为接收 `ResourceManager`，对已驻留的有效 texture 使用 `Texture::sizeBytes()`，缺失 pending set 仍用逻辑估算；`lightmapResidentBytes/lightmapResidentPendingBytes` 更贴近实际 GPU 占用。已有 fit/cap/restore smoke 的 `resident_bytes=2624/8656/1024`、`pending=7632` 等输出不变，D3D11/Vulkan 通过；resident 选择预算仍只能在创建前用逻辑估算。
- D146 resident 预算实际 storage：`updateLightmapResidency` 的 active/inactive 候选字节改用 `residentBytes(index)`，已有有效 texture 时取 `Texture::sizeBytes()`，缺失时回退 `lightmapSetUploadByteSize`；D132 总字节上限与 D133/D134 retention 决策对已驻留集合按实际 GPU 占用执行。fit/cap/restore/alias-budget 的 `resident_bytes=2624/8656/1024` 输出不变，D3D11/Vulkan 通过；首次恢复候选创建前仍只能用逻辑估算。
- D147 逐 packed layer 跳过未变化上传：参考 EG `RenderMeshBakingContext.cs:145-188` 的 `LightMapKey`/`m_LightMapArrayCache` 语义，`LightmapSet` 增加 per-layer hash，renderer 在每个 set 上保存 packed-layer hash；changed set 原位更新时仅对 hash 变化的 layer 调 `updateTexture`，未变化 layer 保留。新增 `lightmapUploadLayers/lightmapUploadSkippedLayers`；`--lightmap-update-test` 的 set1 改为 color+direction+shadowMask，单改 color 期望 `layers=6 skipped=2`。`LightmapPackedData` 在 `refreshPackedData` 时预计算 layer hash，renderer 的 changed set/增量/alias/cache 路径优先复用，仅 fallback pack 或不匹配时重扫；单测 37/855（含 color/direction/shadow/layer 数变化断言）、完整 ecs 306/32231 与 hbg 287/40786 通过；`--lightmap-update-test` D3D11/Vulkan 输出 `layers=6 skipped=2`，fallback 输出 `layers=4 skipped=0`，cache 输出不变且 `resource-live live=0 leaked=0`；deferred multi 截图仍为 D3D11 `8D8BCE03…`、Vulkan `D23F1775…`；CI 断言已同步，lightmap 全段 PASS。
- D148 opt-in lightmap GPU atlas：参考 HDRP `TextureCache.cs:159-211` 的 slice/`UpdateSlice` 与 EG `RenderMeshBakingContext.cs:145-188`/`LightMaps.cs:72-110` 的 lightmap 合并/`Texture2DArray` 构造，按 `(width,height,format)` 把同 shape 的 set 打包成一个 Texture2DArray，per-set `layerBase` 写入 `lightmapParams.w`，forward/gbuffer/deferred shader 在本地 layer 加 base。`--lightmap-atlas`/`--lightmap-atlas-test` 启用，默认关闭；单 atlas 上限 256 layers；all-resident 时走 atlas，超 resident budget 回退 per-set。D148 初始实现只做布局/逐 layer hash 完全相同的 handle 复用，内容变化重建并释放旧 atlas；D149 已补同布局逐 layer 更新。验证：D3D11/Vulkan forward atlas/baseline 均 `E2AF28A5…`，deferred D3D `628F95B4…`/VK `F5E146D0…`；初始实现 frames=3 rebuild `creates=2`、`resource-live live=0 leaked=0`；`ecs_graphics_tests` 306/32231；`build.zip` 同步 28 个 lightmap shader entry。
- D149 lightmap GPU atlas 逐 layer 更新：参考 HDRP `TextureCache.cs:96-209` 的 slice hash/`ReserveSlice`/`UpdateSlice`、`TextureCache2D.cs:28-69` 的 `CopyTexture` 到指定 array slice，以及 EG `LightMaps.cs:82-90`，在 `(width,height,format,setIndices,layerBases)` 不变时保留 atlas handle；对每个 set 的本地 layer 用 `layerBases[setOrdinal]+localLayer` 作为目标层，只对变化 layer 调用 `resources.updateTexture`，unchanged layers 跳过并复用 packed owner 零拷贝。`FrameDiagnostics` 增加 `lightmapAtlasUpdatedLayers/SkippedLayers`；`lightmapAtlasUpdates` 按 atlas 更新次数计。`--lightmap-atlas-test` 在 frame1 改 3 个 color layer，frames=3 输出 `updates=1 updated_layers=3 skipped_layers=2 creates=1 texture_updates=1 upload_zero_copy=4`、`resource-live live=0 leaked=0`；D3D11/Vulkan forward/deferred 一致。布局变化或局部更新失败时回退整 atlas 重建（D150 已补动态放置）。限制：default-off、无异步上传；atlas 不复用 per-set dormant cache/alias；未做 atlas GPU readback，smoke 以 update 计数/上传层数/资源无泄漏验证。
- D150 lightmap GPU atlas 动态 layer 放置与容量复用：`LightmapAtlasState` 新增 `capacity`/`setLayers`；旧 atlas 在同 `(width,height,format)` 且 capacity 足够时复用 texture。placement 先按内容 hash 保留 range，再按同 set index 保留，最后分配 free run；碎片化时顺序 compact，只上传 hash 变化层。删除 set 后保留 capacity slack，后续同 shape set 可直接放入。`--lightmap-atlas-reorder-test`（3 set 重排）输出 `creates=1 updates=0 releases=0`；`--lightmap-atlas-alloc-test`（删中间 set 后插入新 3-layer set）输出 `creates=1 updates=1 updated_layers=3 skipped_layers=2 releases=0`；`--lightmap-atlas-compact-test`（删两端 set 后插入 2-layer set）输出 `creates=1 updated_layers=5 skipped_layers=0 releases=0`；`--lightmap-atlas-grow-test`（追加 3-layer set 超出 capacity）输出 `creates=2 releases=1 layers=8`；D3D11/Vulkan forward/deferred 通过，creation hash 与 multi 回归不变。限制：capacity 增长仍整 texture 重建（D151 已补增长预留）；无跨 atlas LRU、默认关闭、同步上传。
- D151 lightmap GPU atlas 容量增长预留：参考 HDRP `TextureCache.cs:73-109` 的固定 slice 容量/`ReserveSlice` 语义，确需增长时把 capacity 预留到大于 used 的下一个 2 的幂（上限 256），初次创建仍保持精确 capacity；旧 atlas capacity 不足也作为增长候选，动态 placement 足够时仍复用。`FrameDiagnostics.lightmapAtlasCapacity` 输出总 capacity；`--lightmap-atlas-grow-test` 追加 3-layer set 输出 `layers=8 creates=2 releases=1 capacity=16`；新增 `--lightmap-atlas-reserve-test`：增长到 capacity16 后再追加 4-layer set 使用 slack，输出 `sets=5 layers=12 updates=1 updated_layers=4 skipped_layers=8 creates=2 texture_updates=1 capacity=16`，D3D11/Vulkan forward/deferred 通过，resource live=0，creation hash 不变。限制：增长仍有一次重建；无 capacity 收缩、跨 atlas LRU、异步上传。
- `SceneStreamer` 每个 chunk 保留独立 set，记录 `Entry.lightmapSet/lightmapLayerCount`；允许不同尺寸/格式/direction/shadowMask 布局；D115 起不再限制唯一 active set 数，相同内容仍共享。实例 `lightmapSet` 指向共享 set、`lightmapIndex` 保持 chunk 内层号。
- `m_lightmapSetRefs` 维护共享 set 引用；重复 chunk 卸载不减 GPU 数组；最后一个引用释放才删除 set，并对仍存活且 `lightmapSet > removed` 的实体执行 `LightmapIndex.y -= 1` + `registry.patch`。`DirtyObserver` 的 lightmap ST/index 监听确保属性纹理重传。
- `SceneStreamerStats` 增加 `lightmapChunks/lightmapSets/lightmapLayers/lightmapDirectionLayers/lightmapShadowMaskLayers`；`lightmapSets/lightmapLayers` 为唯一 set 统计，`lightmapChunks` 为使用 lightmap 的 chunk 数。
- `EcsRenderSceneBridge::setLightmapSets/syncLightmaps` 把 per-chunk sets 与 revision 写入 `RenderScene.lightmapSets`；`ForwardRenderer::render` 在 `lightmapRevision` 变化时复用未变化 set，只为新增/变更 set 重建 packed Texture2DArray。chunk 变更后调用方必须执行 `syncLightmaps`。
- 限制：D115 已解除唯一 active set 数上限；D114 的 per-set metadata 支持不同 direction/shadowMask 布局；D116 避免 revision 全量重建，D117 跳过无可见 lightmap 的 deferred 组，D118 在加载/同步时预计算内容 hash，renderer 仅在未预计算时回退扫描，D119 对同 shape 的 changed set 原位更新纹理，D121 在资产加载/同步时预打包 CPU 像素，D122 按 active set 动态驻留 GPU 纹理，D123 用 LRU 保留最近活跃 inactive set（默认 budget 32，active 超预算仍全部驻留），D124 首帧/Revision 只上传 resident set，D125 非 active resident 恢复每帧最多 2 个，D126 恢复预算可配置并按 LRU 顺序，D127 增加 64 MiB 恢复字节预算，D128 让 fit 场景也分帧恢复，D129 恢复帧只增量上传缺失纹理，D130 对无法推进的恢复做无进展退避，D131 提供 resident/pending 字节统计，D132 提供驻留总字节上限，D133 提供重算时的 LRU 滞回窗口（默认 0，可配置），D134 提供超时驱逐（仅在 resident 超正常预算时检查，无后台 timer），D135 在 revision/reorder 时按内容 hash 迁移驻留状态，D136 为重复内容 set 共享同一 GPU texture handle（按 handle 去重释放），D137 让 resident 预算/字节统计按唯一 texture 计数，D138 提供 dormant GPU texture cache（D139 默认 8 套/64 MiB，D140 运行时收缩/清零，0 关闭；额外占 GPU 显存），D141 让 D119 原位更新跳过 exact-reuse 或本轮已 update 的 alias handle，D142 prepacked 数据经 `bgfx::makeRef` 零拷贝上传，D143 fallback pack 也走 owner 零拷贝，D144 dormant cache 按实际 GPU storage 字节计费，D145 resident/pending 诊断优先用实际 storage，D146 resident 预算选择也优先实际 storage，D147 逐 packed layer 跳过未变化上传且 D3D11/Vulkan smoke 已通过，D148/D149/D150/D151 已接 opt-in GPU atlas（同 shape/format 合并、同布局逐 layer 增量更新、动态 layer 放置/容量复用、增长 capacity 预留；增长仍有一次重建，仍无跨 atlas LRU/默认开启）；外部直接改像素后必须 `refreshContentHash()`；GPU 上传仍在渲染线程，真正异步上传未做；组内仍有可见 set 时整组 additive pass 照常执行；卸载压缩会遍历仍存活 chunk 实体并 patch set index，适合低频 chunk 切换，不是逐帧路径。

**已做（2026-11-24，Phase 2J：异步优先级/取消任务池）**

- EG 1.0.16 包内没有流式加载器；Phase 1 已按 Unity Entities `SceneSystem`/SubScene 的请求/引用语义建模。本阶段 worker loop 参考本项目 `src/ecs_render/parallel_for.cpp` 的 `condition_variable` + join 模式，替换原 `requestLoad` 每请求一个 `std::async` 的无界实现。
- 新增 `src/ecs_asset/priority_task_pool.*`：有界 worker、高 priority 优先、同 priority FIFO、pending `reprioritize`、pending 取消立即出队、active 取消仅标记（不中断文件 IO）；析构取消全部 pending 并 join active。默认 worker 为自动 1–4，`SceneStreamerOptions.workerCount` 可配置。
- `SceneStreamer` 新增 `requestLoad(desc, priority)`、`setLoadPriority`、`cancelLoad`；同一 chunk 重复 acquire 可提高 pending priority。最后一个引用在 `Loading` 时释放会立即取消并移除 entry；`cancelLoad` 为强制取消，即使 entry 仍有引用也会移除。
- 取消的 pending 任务不再读取文件；已运行任务完成后结果写入 per-entry `AsyncLoad` 前检查 canceled，取消后不提交实体/资产/lightmap。新请求使用独立 `AsyncLoad`，旧结果不会串到同名重载。
- `SceneStreamerStats` 增加 `queuedLoads/activeLoads`；`loadingChunks` 仍统计所有未 settle 的 entry。

**已做（2026-11-24，Phase 2K：按句柄精确 unregister）**

- 参考 EG `EntitiesGraphicsSystem.cs:400-510` 的 `UnregisterMaterialsMeshes`：RenderMeshArray 不再存活时注销对应 mesh/material；本项目在不破坏索引式 handles 的前提下补精确 CPU 注销。
- `AssetRegistry` 新增 `unregister(MeshHandle/MaterialHandle/TextureHandle/SkinHandle)` 与 `is*Registered`；只接受 refcount 0 的句柄，成功后清除 payload、name、name lookup，`*AssetId` 返回 0，`stats()` 只统计仍注册资产。
- 槽位数组、索引和旧句柄不复用；避免外部 `MeshHandle`/stable ID 指向新资产，也避免重新引入 D61/D66 明确规避的不安全槽位复用。
- `SceneStreamer` 在 `evictAssetPack`、asset-pack cache invalidation、导入失败清理和析构时调用 unregister；dormant cache 在最后引用释放时仍保留，只有显式 evict/替换/析构才退休句柄。
- `EcsRenderSceneBridge`/`EcsBatchDrawSource` 对已 unregister 的 mesh/skin 拒绝或跳过；GPU 端继续按稳定 ID 增量释放，因此不需要新增 GPU API。
- 单测覆盖 refcount 非零拒绝、四类资产 unregister、find/assetId/stats/refCount 行为、槽位不复用，以及 evict、cache invalidation、析构后的句柄退休。

**验证**

- `ecs_graphics_tests` 新增 manifest 解析/重复名拒绝、chunk 引用计数与 slot/BatchTable 复用、异步成功/失败 group 回滚/重试、AssetRegistry acquire/release/stats/稳定 ID、chunk asset lease、失败不改变引用、析构归还；另覆盖 sidecar assetPacks 解析/重复名、glTF pack 加载、本地 mesh/material 名覆盖场景资产、release 后 refs 归零与 bridge 压缩、同句柄重载复用、同路径 glTF 版本变化/同名 chunk 换 source/外部 `.bin` 变化的缓存失效、bridge 初始化后资产追加、最后引用释放后自动压缩与 material 重映射、压缩后稳定 image/material/mesh ID 保持、chunk-owned LOD group 逐级导入/销毁与租约归还、chunk lightmap sidecar 加载/per-chunk set/内容 hash 去重与预计算/像素预打包/引用计数/卸载重映射/per-set layout/超过 8 个 active set/bridge revision、priority task pool 高优先级/FIFO/重排/取消、SceneStreamer async 优先级/cancel/reload/release-cancel、AssetRegistry 按句柄 unregister 与 evict/invalidation/析构退休；本次相关 lightmap/SceneStreamer **36/846**（D113 时 33/753，D114 时 33/786，D117 时 33/811，D118 时 34/819；未重跑全量）。
- smoke `--stream-test=N`：alpha → beta 两块各 N 实例；输出 `stream_switch chunks=2 instances=1000000 live_slots=1000000 batch_live=1000000`、`stream_assets leases=2 mesh_refs=2 material_refs=2`、`stream_cleanup entities=0 live_slots=0`、`stream_cleanup_assets leases=0 mesh_refs=1 material_refs=1`；D3D11/Vulkan 1M 均 `resource-live live=0 leaked=0`。
- smoke `--stream-pack-test=N`：alpha/beta 使用 chunk-owned glTF pack（含外部 TGA 纹理），cleanup 输出 `stream_cleanup_gpu mesh_uploads=2 mesh_releases=2 material_releases=2 texture_releases=2`，随后 `resource-live live=0 leaked=0`。
- smoke `--stream-test=N --stream-lightmap`：alpha 8×8 与 beta 16×16 作为两个 per-chunk set，beta 加载后释放 alpha，压缩 set 数组并把 beta `LightmapIndex.y` 从 1 重映射到 0；输出 `stream_lightmap chunks=1 sets=1 color_layers=1`、`stream_cleanup_lightmaps sets=0 color_layers=0`、`resource-live live=0 leaked=0`。`--stream-lightmap-layout` 再让 alpha 为 color-only stride=1、beta 为 color+direction+mask stride=3，forward/deferred 与 D3D11/Vulkan 均通过。
- smoke `--lightmap-sets=9 --shadows`（非流式 template scene，set 8 用于 default group）：D3D11/Vulkan、forward/deferred 均输出 `lightmap_sets=9 lightmap_groups=2`、`resource-live live=0 leaked=0`；deferred 正常为 `lightmap_active_groups=2`、pass order 含 `Deferred Lightmap 0/1`。
- smoke `--lightmap-sets=9 --lightmap-sparse --deferred`：所有可见实例只引用 set0，D3D11/Vulkan 均输出 `lightmap_sets=9 lightmap_groups=2 lightmap_active_groups=1`，pass order 只含 `Deferred Lightmap 0`、`resource-live live=0 leaked=0`，验证空组不调度。
- smoke `--lightmap-cache-test`：3 个 set 初始后 append 第 4 个 set，再删除 set0；D3D11/Vulkan 均输出 `lightmap_gpu_cache sets=3 creates=4 reuses=6 releases=1`、`lightmap_hash computes=0 reuses=10`、`lightmap_pack computes=0 reuses=4`、`resource-live live=0 leaked=0`，验证未变化 set 跨 revision 复用、内容 hash/像素预打包、删除后索引重排和旧纹理释放。
- smoke `--lightmap-update-test`：frame 1 修改 set1 像素并 bump revision，set0/set2 exact reuse，set1 原位更新；D3D11/Vulkan 均输出 `lightmap_gpu_update sets=3 creates=3 updates=1 reuses=2 releases=0`、`lightmap_pack computes=0 reuses=4`、`lightmap_upload zero_copy=4 copies=0`、`resource-live live=0 leaked=0`，验证 D116 cache 输出不变且 D142 prepacked 上传走零拷贝。
- smoke `--lightmap-pack-fallback-test`：清空 set1 `packed` 并 bump revision，强制 renderer fallback pack；D3D11/Vulkan 输出 `lightmap_gpu_fallback sets=3 creates=3 updates=1 reuses=2 releases=0`、`lightmap_pack computes=1 reuses=3`、`lightmap_upload zero_copy=4 copies=0`、`resource-live live=0 leaked=0`，验证 D143 fallback 上传也零拷贝。
- smoke `--lightmap-alias-test`：3-set 中 set1 复制 set0；帧1 裁到单 set 后保留 set0 的共享 texture，并释放 set2 的独立 texture；D3D11/Vulkan 均输出 `lightmap_gpu_alias sets=1 creates=2 aliases=1 releases=1`、`resource-live live=0 leaked=0`，验证 D136 重复内容 handle alias 与按 handle 去重释放。
- smoke `--lightmap-alias-budget-test`：3-set `[A,A,B]`、resident byte cap=3000、active set0；D3D11/Vulkan 均输出 `lightmap_gpu_alias_budget sets=3 resident=3 resident_bytes=2624 creates=2 aliases=1 pending_bytes=0`，验证 D137 重复内容只计一次字节且不误触发上限。
- smoke `--lightmap-texture-cache-test`：3-set sparse、resident budget1、cache2，帧0/1/2 active 0/1/0；D3D11/Vulkan 均输出 `lightmap_gpu_texture_cache sets=3 creates=2 hits=1 evictions=0 releases=0 cached=1 cached_bytes=4096`、`resource-live live=0 leaked=0`，验证 D138 被驱逐 texture 可跨 active 切换复用且默认 cache=0 不影响既有用例。
- smoke `--lightmap-texture-cache-eviction-test`：4-set、cache1、active A→B→A→C；D3D11/Vulkan 均输出 `lightmap_gpu_texture_cache_eviction sets=4 creates=3 hits=1 evictions=1 releases=1 cached=1 cached_bytes=1024`、`resource-live live=0 leaked=0`，验证 D139 有界 cache 在命中后仍按 LRU 驱逐旧 entry。
- smoke `--lightmap-texture-cache-shrink-test`：4-set、cache4、帧3后降到1、active A→B→A→C；D3D11/Vulkan 均输出 `lightmap_gpu_texture_cache_shrink sets=4 creates=3 hits=1 evictions=1 releases=1 cached=1 cached_bytes=1024`、`resource-live live=0 leaked=0`，验证 D140 运行时收缩预算立即驱逐旧 entry；D144 起 cache 字节按 `Texture::sizeBytes()` 实际 GPU storage 统计。
- smoke `--lightmap-alias-update-test`/`--lightmap-alias-update-all-test`：3-set 中 set1 复制 set0，帧1分别只改 set1、或把 set0/set1 改为不同内容；D3D11/Vulkan 分别输出 `lightmap_gpu_alias_update sets=3 creates=3 updates=0 reuses=2 aliases=1 releases=0`、`sets=3 creates=3 updates=1 reuses=1 aliases=1 releases=0`、`resource-live live=0 leaked=0`，验证 D141 不覆盖仍被 alias 复用的 handle，且同一 handle 每轮最多原位更新一次。
- smoke `--lightmap-residency-test`：9 个 set、仅 set0 被可见实例采样、resident budget=1；D3D11/Vulkan 均输出 `lightmap_resident sets=9 resident=1 budget=1`、`lightmap_resident_uploads creates=1 releases=0`、`lightmap_resident_pending pending=0`、`lightmap_sets=9 lightmap_groups=2 lightmap_active_groups=1`、`resource-live live=0 leaked=0`，验证首帧只上传 active set、cleanup 不泄漏。
- smoke `--lightmap-residency-lru-test`：同一场景 budget=3，D123 保留 active set0 和 2 个最近活跃 inactive set；D3D11/Vulkan 均输出 `lightmap_resident sets=9 resident=3 budget=3`、`lightmap_resident_uploads creates=3 releases=0`、`lightmap_resident_pending pending=0`、`resource-live live=0 leaked=0`，D124 验证首帧不再上传全部 9 个 set。
- smoke `--lightmap-residency-restore-test`：9-set/active1/budget4；frames1 时只恢复 active + 2 个 LRU inactive，D3D11/Vulkan 输出 `resident=3 pending=1 restore_budget=2 creates=3 releases=0`；frames4 后输出 `resident=4 pending=0 creates=4 releases=0`，验证 D125 分帧补齐。加 `--lightmap-restore-budget=1` 时输出 `resident=2 pending=2 creates=2`，验证 D126 恢复预算和 LRU 顺序；加 `--lightmap-restore-budget=0 --lightmap-restore-bytes=1` 时输出 `resident=1 pending=3 creates=1`，验证 D127 字节预算；该组合 frames4 输出 `incremental=0 restore_stalled=1`，验证 D130 无进展退避；`--lightmap-residency-restore-fit-test` 用 4-set/active1/budget4 验证 D128：frames1 输出 `resident=3 pending=1 creates=3`，frames4 输出 `resident=4 pending=0 creates=4 incremental=1`；`--lightmap-resident-bytes=3000` 输出 `resident=2 resident_bytes=2624 pending=0`，验证 D132 总字节上限；`--lightmap-residency-switch-test` 交替 set0/1，retention=2 输出 `resident=2 creates=2 releases=0`，`--lightmap-resident-retention=0` 输出 `resident=1 creates=6 releases=5`，验证 D133 滞回；`--lightmap-residency-retention-expiry-test` 输出 `resident=1 creates=2 releases=1`，验证 D134 超时驱逐；`--lightmap-residency-reorder-test` 在帧2重排 `[2,1,3,0]`，输出 `resident=2 creates=2 releases=0`，验证 D135 内容迁移。
- CI 新增 `stream-switch-1m-d3d11`/`stream-switch-1m-vulkan`、`stream-pack-d3d11`/`stream-pack-vulkan`、`stream-lightmap-d3d11`/`stream-lightmap-vulkan`、`stream-lightmap-layout-*` 四条 per-set layout 用例、`lightmap-sets-9-*`/`deferred-lightmap-sets-9-*` 四条 >8 set 用例、`lightmap-gpu-cache-*` 两条缓存/hash/预打包用例、`lightmap-gpu-update-*` 两条原位更新/预打包/零拷贝上传用例、`lightmap-gpu-pack-fallback-*` 两条 fallback pack 零拷贝用例、`lightmap-gpu-alias-*` 两条重复内容 GPU alias 用例、`lightmap-gpu-alias-budget-*` 两条 alias 感知字节预算用例、`lightmap-gpu-alias-update-*`/`lightmap-gpu-alias-update-all-*` 四条 alias 原位更新用例、`lightmap-gpu-texture-cache-*` 两条 dormant cache 用例、`lightmap-gpu-texture-cache-eviction-*` 两条有界驱逐用例、`lightmap-gpu-texture-cache-shrink-*` 两条运行时收缩用例、`lightmap-residency-*` 二十六条驻留/LRU/上传数/分帧恢复/恢复预算/字节预算/fit 分帧/增量上传/无进展退避/字节统计/总字节上限/滞回窗口/超时驱逐/重排内容迁移用例及 `deferred-lightmap-sparse-groups-*` 两条空组裁剪用例，并校验上述 asset lease/GPU 回收/lightmap 行。
- D152（2026-12-04）GPU atlas 默认开启并提供跨 atlas LRU dormant cache：`m_lightmapAtlasEnabled` 默认 true，`--no-lightmap-atlas` 仍可回退；smoke 的 `--lightmap-atlas-test` 不再显式开启，D3D11/Vulkan 默认输出 `enabled=1 sets=3 atlases=1`，加 `--no-lightmap-atlas` 输出 `enabled=0 atlases=0 creates=3`。atlas 按 `(width,height,format,capacity)` 进入 4 套/256 MiB 有界 LRU，set 清空或重排后复用旧 texture，复用前重建 layer base/layer hash。新增 `--lightmap-atlas-cache-test`，清空后恢复 3 个 set，D3D11/Vulkan 均输出 `cache_hits=1 creates=1`、`resource-live live=0 leaked=0`；新增 `--lightmap-atlas-cache-evict-test`，cache budget=1 下连续切换 8×8/4×4/2×2 atlas，输出 `cache_sets=1 cache_evictions=1 creates=3 releases=1`，驱逐纹理计入 `lightmapTextureReleases`。smoke 的 cache/update/pack-fallback/alias/residency/texture-cache、>3 set 与 stream-lightmap 等 legacy per-set 用例在未显式指定 atlas 时自动关闭 atlas，继续覆盖原 per-set 路径；默认开启由 `--lightmap-atlas-test` 单独覆盖。
- D153（2026-12-04）atlas layer 上传改为帧分片异步队列：正常 layer 更新先入 `m_lightmapAtlasUploads`，每帧最多 `lightmapAtlasAsyncUploadBudget`（默认 2）个且默认 16 MiB，同一 `(texture,layer)` 合并为最新数据，队列上限 64 层，避免单帧同步上传尖峰和无界积压；`--lightmap-atlas-async` 可启用该路径，`--lightmap-atlas-test` 默认仍同步以保持既有计数。`--lightmap-atlas-test --lightmap-atlas-async --frames=2` D3D11/Vulkan 输出 `pending_uploads=3 deferred_uploads=3`，`--frames=4` 输出 `updates=1 updated_layers=3 pending_uploads=0 deferred_uploads=3`。新 atlas 创建仍由 `createTexture` 同步提交，符合 bgfx render-thread 约束。

**关闭条件**

- 支持分块加载/卸载、重复加载同一块、异步加载失败回滚；1M 实例流式切换后 `resource-live live=0`。
- 异步请求支持 priority/FIFO 调度、pending 取消与 active 结果丢弃；取消/失败不提交实体、资产 lease 或 lightmap。`SceneStreamer` 析构取消 pending 并 join active worker。
- 卸载不触发 use-after-free；batch/slot 回收与 `BatchTable` 稳定性测试组合通过。
- Phase 2 后续：Phase 2E/2F/2G 已让同名 chunk 在 source/signature（含外部 glTF 依赖）变化时替换 cache，最后引用释放时自动降到 dormant，并基于稳定 asset/view ID 增量释放/复用 GPU 资源；Phase 2H 已让 chunk-owned `lodGroups` 随 chunk 加载/卸载并生成 per-instance mask/range；Phase 2I/2L/2M 已让 chunk-owned lightmap 使用 per-chunk set、按内容 hash 去重共享、卸载时压缩 set 并重映射 `LightmapIndex.y`，D114 增加 per-set layout，D115 增加 per-array 分组并解除 8-set 上限，D116 让 GPU packed set 跨 revision 复用，D117 跳过无可见 lightmap 的 deferred 组，D118 预计算并复用 set 内容 hash，D119 对 changed set 原位更新纹理，D121 在资产加载/同步时预打包 CPU 像素，D122 按 active set 动态驻留 GPU 纹理，D123 用 LRU 保留最近活跃 inactive set，D124 首帧/Revision 只上传 resident set，D125 非 active resident 恢复分帧，D126 恢复预算可配置并按 LRU 顺序，D127 恢复字节预算，D128 fit 场景分帧恢复，D129 恢复增量上传，D130 恢复无进展退避，D131 驻留字节统计，D132 驻留总字节上限，D133 重算时 LRU 滞回窗口，D134 滞回超时驱逐，D135 重排时驻留状态按内容迁移，D136 重复内容 set 共享 GPU texture handle，D137 让驻留预算/字节统计按唯一 texture 计数，D138 增加 dormant GPU texture cache，D139 默认 8 套/64 MiB 并有界驱逐，D140 支持运行时收缩/清零，D141 保护 alias 组不被原位更新污染，D142 prepacked 上传零拷贝，D143 fallback pack 零拷贝，D144 cache 实际 GPU 字节计费，D145 resident 字节实际 storage，D146 resident 预算实际 storage，D147 逐 layer 跳过未变化上传；Phase 2J 已提供异步优先级/取消池；Phase 2K 已补 refcount 0 句柄的精确 unregister。槽位数组不压缩、不复用，保留旧句柄失效语义。

### T2-06 完整 Inspector / 材质覆盖编辑 UI

**缺口**

- 原 DebugUI Inspector 只读；材质覆盖编辑只有 JSON + 有限面板，没有完整属性编辑、校验、撤销/重做。
- 不规划 Unity 式 Editor；范围限定为应用内 DebugUI。

**已做（2026-11-24）**

- `MaterialPropertyRegistry` 增加属性名、`overrideable`、writer 可用性查询；lightmap/SH 等内部属性标记为不可编辑。
- 材质覆盖面板改为按 registry 生成内建/自定义属性列表，支持按名添加已注册属性、单值/2–4 分量编辑、未注册/不可写/非法分量数/非有限值可见错误；`validateMaterialPropertyOverride`/`validateMaterialOverrides` 供启动、UI Apply 和 JSON Reload 共用。
- `applyMaterialOverride` 先整体校验再写入；`MaterialOverridePropertyRecord` 记录实际写入的 typeId，`clearMaterialOverrideProperties` 只清记录中的属性，保留 lightmap/SH 等非覆盖属性；重复 Apply 会替换旧覆盖集合。
- `MaterialOverrideHistory` 提供 64 步 undo/redo；面板 Add/Remove/checkbox/值编辑接入历史。
- DebugUI “Entity Inspector” 增加可编辑 Position、RenderFilterSettings、Rendering enabled 与当前实体材质属性（含自定义属性增删）；`ecs::setEntityTranslation`/`setEntityFilter`/`setEntityRenderingEnabled` 走 `registry.patch` 和 DirtyObserver（`DisableRendering` construct/destroy 已接），随后 `extractDirty` + `EcsBatchBuilder::update` + `EcsBatchDrawSource::rebuild`，不做全量 rebuild。
- smoke `--material-overrides-clear` 在初始/运行时覆盖后清除记录并增量迁移；`material-baseline-*` 与 `material-clear-*` D3D11/Vulkan 同 hash `41CB8C00C5355FD057727645101FD9B05BB8847CB802D3EF5F7671771BBAA215`，`ecs_batches=1`。
- 单测覆盖注册/不可写/不可编辑/分量数/非有限值、原子 Apply、只清记录、重复 Apply、自定义属性、history 上限；`ecs_graphics_tests` **254/16603**。

**剩余限制**

- Inspector 只暴露翻译和 Filter/Rendering/材质属性，不编辑完整 Mat4 rotation/scale、父子层级、材质资产替换或 ShaderGraph。
- 自定义属性的 DirtyObserver 仍依赖编辑路径显式 mark slot；未注册 entt 类型无法动态连接 `on_update`。

**参考**

- EG：`EntitiesGraphicsEditorTools.cs`、`EntitiesGraphicsStatsDrawer.cs`、`MaterialOverrideAsset.cs`。
- 本项目：D52/D60，`docs/10-editor-debug-stats.md`。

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
- D154（2026-12-04）GPU bounds：新增 `ecs_deform_bounds.cs.sc`，在 `ECS Deformation` 后按 item 派发 64-thread workgroup，从 GPU deformed position buffer 归约 local min/max（float→ordered uint + shared atomic），结果写入 `Buffer<uint>` 8 word/item；`bgfx::read(BufferRegion)` 异步回读，完成后按 `(objectIndex,meshIndex)` 缓存并回填 `DrawItem.localBounds/worldBounds`，下一帧继续复用缓存 bounds。新增 `ForwardRenderer::setGpuDeformedBoundsEnabled`、smoke `--skin-gpu-bounds`；D3D11/Vulkan 8 帧均输出 `visible_instances=3 skin_bounds=3 gpu_bounds=1 gpu_bounds_readbacks=1`、`resource-live live=0 leaked=0`，无 GPU bounds 时仍走 `--skin-bounds` CPU 精确路径。

**关闭条件**

- 可选 bounds 策略已提供；默认关闭时静态 bounds 路径 0 diff。
- 大变形测试无错误裁剪；1000 实例开销已记录；CPU 路径与 GPU 路径同 hash。
- GPU 端 bounds compute + 异步 buffer readback 已接；仍保留 CPU 精确重算作为可选回退，不完全 GPU-driven culling。


### T2-08 场景视图 draw modes

**状态**

- `frozen`。Unity SceneView/Editor 不在本项目范围（C04/无 Unity Editor）；只保留应用内 debug draw mode 的等价项。
- 不将 Unity SceneView shader/draw mode 写成 TODO；需要时在 DebugUI 增加明确的应用内模式。

## 4. M13+ 系统候选

以下项目已在 `renderer/docs/m12-checklist.md` 登记，不在本清单重复展开；进入第二年时按 A/B 台账的关闭条件执行。

| 台账 ID | 项目 | 目标 |
|---|---|---|
| A04 | Reflection Probe v2：realtime capture/atlas/GPU convolve/planar/hierarchy | Phase 5D source face mip chain + Phase 5E GPU direct + Phase 6A 4 active probe/6-layer packed oct atlas；planar/完整 dynamic allocator/hierarchy 仍 open | M13 |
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

- A04 Phase 1（2026-11-25）：反射探针 `importance` + HDRP `volume/importance` 选择优先级已接。
- A04 Phase 2（2026-11-25）：`weight`/`fadeDistance`/`multiplier`/`roughReflections` 已接，选择按 HDRP 线性距离淡出剔除，有效 intensity 折入 CPU 选择结果。
- A04 Phase 3（2026-11-25）：DebugUI `Reflection probes` 开关与探针列表（priority/volume/visibility/effective intensity/maxMip/array）已接；不含 atlas 像素 overlay。
- A04 Phase 4A（2026-11-25）：sidecar `mode`/`realtimeMode`/`timeSlicing`/`cubeResolution`、HDRP pending/remaining/time-slicing 调度、realtime placeholder layer、六面 cubemap→equirect CPU 转换已接。
- A04 Phase 4B（2026-11-25）：GPU 六面捕获/readback 已接（6× RGBA32F RT + D24S8 depth、HDRP 面顺序、异步 blit/read、time slicing 每帧一面、捕获上限 256）。
- A04 Phase 4C（2026-11-25）：每个 face 从完整 ECS/场景重建 DrawList，并按 face 重选 local lights（forward/far + face frustum range AABB）、上传 face light-data；捕获仍复用主相机 shadow/cookie atlas。
- A04 Phase 4D（2026-11-25）：capture light 按 `Light*` 复用主相机已绑定的 shadow request index 与 cookie tile/scaleOffset；主 shadow manager 无有效 request 时清空 shadow index。主相机未选中的 probe-only cookie light 追加 cookie atlas tile 并上传；DebugUI 增加 shadowed/cookie 计数。
- A04 Phase 4E（2026-11-25）：realtime capture 惰性创建独立 `ShadowManager` 和 directional/punctual/area atlas framebuffer；每个 face 用 capture light builder/face camera 重建 shadow requests，并在颜色 pass 前渲染 atlas；capture forward 绑定该 manager 的 shadow texture/context。probe-only shadow 不再依赖主相机；失败回退 Phase 4D binding。cookie atlas 仍与视角无关并复用全局 tile。完整 cubemap atlas、GPU convolve、planar、完整 hierarchy/streaming 仍 open。
- A04 Phase 5A（2026-11-26）：active probe array 扩为 4 层，layer 0/1 保留 equirect fallback，layer 2/3 存两个 active slot 的 realtime octahedral atlas；`EnvironmentProcessor::buildOctahedralAtlas` 按 HDRP oct 映射从 GGX mip 生成 map，方形 map 放在 2:1 layer 左半，`u_probe_global.w` 控制 x 缩放，`u_probe_params*.w=-1` 标记 atlas。DebugUI 增加 layers/atlas_slots；D3D11 probe-only 日志确认 slot 使用 oct atlas；默认 baked 0 diff；`hbg_tests` 261/35073，D3D11 全量 65 PASS / 28 SKIP / 0 FAIL（`build/ci/a04_phase5a_d3d11_report.txt`）。限制：横向半分辨率、无 HDRP texel/mip padding、CPU 生成、无 GPU convolve、只有 2 active slot。
- A04 Phase 5B（2026-11-26）：octahedral atlas 按 HDRP `RepeatOctahedralUV` 生成镜像 border，`lastValidCubeMip=3`、16 texel base padding（slot 小按 `slot/8` 夹取），mip3 后 padding 翻倍；`u_probe_global.w` 改存 padded content width，shader 按 `LightLoopDef.hlsl:67-76` 采样。默认 baked 0 diff；D3D11/Vulkan probe-only 日志确认 `atlas padding 16/3 texels`；`hbg_tests` 263/40550，D3D11 全量 65 PASS / 28 SKIP / 0 FAIL（`build/ci/a04_phase5b_d3d11_report.txt`）。限制：CPU padding、无 GPU convolve/planar、atlas allocator 仍 open。
- A04 Phase 5C（2026-11-26）：新增 `probe_convolve.cs.sc`，从六个捕获面按 HDRP `IBLFilterGGX`/`IntegrateLD` 的 GGX 方差采样生成 padded oct mip，直接 `IMAGE2D_ARRAY_WO` 写入 active array 的 2/3 层；mip padding 与 Phase 5B CPU 规则共用 `octahedralAtlasPadding`；compute view 3990 先于 capture 4000，下一帧标记 ready；同一 probe 复用 active array。`--no-probe-gpu-atlas` 回退 CPU；compute/imageRW/format/program 不可用时自动回退。默认 baked 0 diff；D3D11/Vulkan realtime 日志 `GPU octahedral atlas queued/ready`、`slot 0 uses octahedral atlas`；`hbg_tests` 264/40556，manifest 812/812，D3D11 全量 65 PASS/28 SKIP/0 FAIL（`build/ci/a04_phase5c_d3d11_report.txt`）。仍保留 capture readback/CPU equirect fallback 预过滤，GPU 源 cubemap 无 mip chain。
- A04 Phase 5D（2026-11-26）：新增 `probe_downsample.fs.sc`，按 HDRP `ReflectionProbeTextureCache.PrepareCubeReflectionProbeTexture` 的 `GenerateMips` 语义为六个 capture face 生成最多 7 级 source mip（fullscreen 4-tap box，独立 mip framebuffer，view 4020..4061，晚于 capture/blit）；`probe_convolve` 的 `sourceLod` 现在受 `u_probeConvolveParams2.z` 限制并采样 source mip。仅 GPU atlas 路径生成，失败回退 source mip0；readback/CPU equirect fallback 不变。默认 baked 0 diff；D3D11/Vulkan 日志 `capture source mips=7 at 128x128`；`hbg_tests` 264/40556，manifest 814/814，D3D11 全量 65 PASS/28 SKIP/0 FAIL（`build/ci/a04_phase5d_d3d11_report.txt`）。
- A04 Phase 5E（2026-11-26）：GPU direct realtime capture，移除 GPU atlas 路径的 capture readback/CPU equirect prefilter。`ForwardRenderer` 在 GPU atlas 启用且 probe 已有 active slot 时进入 `gpuDirect`，只渲染六面并生成 source mip，不再分配 `BGFX_TEXTURE_READ_BACK`、不执行 capture blit/read、不调用 `EnvironmentProcessor::buildFromCubemapFaces`；`ProbeManager::prepareGpuRealtimeProbe` 以捕获分辨率推导 active array（4x/2x，最多 7 mip），不构建 CPU environment，`finishGpuRealtimeProbe` 只更新 runtime/render count（maxMip 在 prepare 设置）；随后原有 `runProbeAtlasConvolve` 直接写 padded oct mip。参考 HDRP `HDRenderPipeline.cs:1928-2100` 的 RenderTexture 捕获和 `ReflectionProbeTextureCache.cs:243-324` 的 `GenerateMips`+`FilterCubemap`，不再把 GPU 源回读为 CPU equirect。GPU prepare/convolve 失败时关闭 GPU atlas 并按原 CPU readback 路径重试；`--no-probe-gpu-atlas` 保持 CPU；非 active probe 等下次选中再捕获。验证：GPU direct D3D11/Vulkan 轨道+sky 截图与 Phase 5D GPU 路径逐字节一致（D3D `4E7FC28F0AC85E5713C7F22C4A59D69B8BF5888BC813239355286FF9DB427DD9`、Vulkan `E2C5D5B8FCE5DE86E2E456F5D9538C20B37D647DF82B8E8FF94C4D3E17717458`），CPU `9BA7D6544F9127194ABE01EA139F9DD0360B7F92C27486C9DB690175A698AE99` 不变；time slicing D3D/Vulkan `1A68CC9B…`/`01AE24A9…` 与 Phase 5D 一致。日志无 `probes.captureReadback*`、`source mips=7`、`active array 512x256`；GPU vs CPU D3D 9414 px/max1、Vulkan 1774 px/max1；`hbg_tests` 264/40556；D3D 全量 65 PASS/28 SKIP/0 FAIL（`build/ci/a04_phase5e_d3d11_report.txt`）；Debug ctest 3/3。
- A04 Phase 6A（2026-11-26）：4 active probe + packed oct atlas。`kMaxActiveReflectionProbes=4`，active array 6 层（4 equirect + 2 oct atlas；每层 2 个 region，slot 0/2 左、1/3 右）；`u_probe_atlas*` 传 layer/x offset，`environment.sc` 混合 4 probe，GPU convolve/CPU upload 写对应 region；`tryStartProbeCapture` 用 round-robin cursor 防止 EveryFrame probe 饥饿。参考 HDRP `LightLoop.cs:1507-1590`、`ReflectionProbeTextureCache.cs:75-100/135-149`。默认 baked 0 diff；`hbg_tests` 265/40575，manifest 814/814，D3D11 65 PASS/28 SKIP/0 FAIL（`build/ci/a04_phase6a_d3d11_report_final.txt`）；单 probe orbit D3D GPU `AA48…`/CPU `BECA…`（1774 px/max1）、Vulkan GPU `E2C5…`/CPU `A0A1…`（1774 px/max1），四 probe D3D GPU `7CED…`/CPU `109B…`（140 px/max1）、Vulkan GPU `57B6…`，time slice no-sky D3D/VK `01AE…`。限制：仍是 4 个固定全局 slot，每层固定 2 region，未做 >4/HDRP dynamic allocator、per-pixel hierarchy/streaming、planar/APV；CPU fallback readback/prefilter 保留。


## 5. 冻结项（不是 backlog）

| ID | 冻结项 | 原因 |
|---|---|---|
| C01 | DXR / RT shadows / RTGI / RTAO / path tracing | bgfx 不暴露 DXR/Vulkan RT |
| C02 | Async compute / async light-list | bgfx 单队列 |
| C03 | HDR output / swapchain sRGB | bgfx/GLFW 无标准路径 |
| C04 | Unity Lightmap/APV/Volume/DecalProjector 资产与烘焙 | 依赖 Unity 编辑器/烘焙；APV 已改为项目自有 `.apv` 格式/烘焙（D120/[17-apv-plan.md](17-apv-plan.md)），C04 只冻结 Unity 资产导入 |
| C05 | bindless / descriptor indexing / mesh shader / VRS / D3D12 | bgfx 抽象不提供 |
| C06 | Disc real-time LTC | HDRP 亦标注 real-time unsupported |
| C07 | GPU shadow atlas packing | HDRP 本身没有 GPU atlas packing |
| C08 | 无条件 29 Lit variants | 依赖 A02，材质未落地前冻结 |

## 6. 建议顺序

1. **T2-01**：Phase 1/2a/2b 已完成，单 layout 上限 16MiB / 1,048,576 自定义 vec4，单页 512MiB；后续只在需要超过 512MiB/batch 时再评估多纹理。
2. **T2-03**：slot/entity index include/exclude、蒙皮拾取/轮廓、框选、逐 submesh、alpha-clip 拾取、可选 GPU ID instancing 与 picking/selection-outline 空 include 语义已接；层级展开由调用方负责。
3. **T2-04**：dense + variable sparse（含 >8）+ CPU fallback 已接；T2-07 可选 deformed bounds 已接。
4. **T2-02**：LPPV Phase 1 已接（AABB/SH 网格、三线性采样、动态更新）；APV Phase A/B/C/D/E 已完成（自有格式/loader/采样/导入、placement/`apv_bake`/常数 SH、直接光/间接光/常量天空/材质 SH、sky occlusion/动态实体/fallback、CPU cell streaming/卸载 fallback/重载重采样单测与 CLI）；Phase F 已接 deferred per-pixel GPU pool、resident-only cell residency/slot 复用/defrag 与基础 forward per-pixel（buffer/4³ probe 8-corner trilinear、base+normal-map 变体、runtime mask/alpha/double-sided），Phase G L2、normal/view bias、sky shading direction、跨 brick/level blend、debug view、bake-time denoise 与 probe occlusion 4 灯已完成，后续按 [17-apv-plan.md](17-apv-plan.md) 继续其余质量项。
5. **T2-06**：应用内 Inspector 与材质覆盖编辑已完成（内建/自定义属性、校验、undo/redo、增量迁移、清除 0 diff）；T2-05 Phase 2A/2B/2C/2D/2E/2F/2G/2H/2I/2J/2K/2L/2M 已接 AssetRegistry 句柄引用计数、chunk-owned glTF assetPacks、运行时资产追加、最后引用自动归还 pack owner、稳定 asset/view ID 增量 GPU 同步、source/signature（含外部 glTF 依赖）缓存失效、dormant cache 重载、GPU 回收 smoke、chunk-owned `lodGroups`、chunk-owned per-`LightMaps` 多数组、内容 hash 去重、D114 per-set layout、D115 per-array 分组、D116 GPU set cache、D117 deferred 空组裁剪、D118 内容 hash 预计算、D119 changed set 原位更新、D121 asset-side CPU 预打包、D122 动态驻留、D123 LRU 驻留、D124 驻留感知上传、D125 驻留恢复分帧、D126 恢复预算与 LRU 顺序、D127 恢复字节预算、D128 fit 场景分帧恢复、D129 恢复增量上传、D130 恢复无进展退避、D131 驻留字节统计、D132 驻留总字节上限、D133 LRU 滞回窗口、D134 滞回超时驱逐、D135 重排内容迁移、D136 重复内容 GPU alias、D137 alias 感知驻留预算、D138 dormant GPU texture cache、D139 默认 8 套/64 MiB 有界驱逐、D140 运行时收缩/清零、D141 alias 感知原位更新、D142 prepacked 上传零拷贝、D143 fallback pack 零拷贝、D144 cache 实际 GPU 字节计费、D145 resident 字节实际 storage、D146 resident 预算实际 storage、D147 逐 layer 跳过未变化上传、异步优先级/取消池与 refcount 0 句柄精确 unregister；T2-08 按内容制作/工具需求继续排期。

## 7. DoD

- 原实现/HDRP 源码 `file:line` 已记录，且与本项目当前实现差异已说明。
- 新功能有开关、fallback、D3D11/Vulkan 验证、资源泄漏检查；关闭时 M12 基线 0 diff。
- 单元测试/截图/性能数据写入 `docs/12-testing-benchmarks.md`；边界状态回填 `renderer/docs/m12-checklist.md`。
- 若关闭 C 类冻结项，先更新 `docs/14-risks-decisions.md`，再开始实现。
