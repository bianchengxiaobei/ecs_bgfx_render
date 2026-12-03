# hdrp-bgfx M12 边界台账与偿还计划

> 工程根：`E:\Learn\hdrp-bgfx`。
> 状态：**M12.0 边界台账首版完成**（2026-11-17）；2026-11-22 manifest 812/812（当前 814/814）、CI 已接入 `shader_build.py --check`；全量 clean O3 仍为 opt-in。
> 前置：M0–M11 主体已完成；M11.5 核心矩阵已跑通，M11.0 全量 clean O3 / fixtures / perf baseline 仍在收口。
> 原则：先读 HDRP / Core / bgfx 源码再实现；文档只做索引，冲突时以源码为准；不把平台不可行项写成 TODO；每个边界必须有 ID、关闭条件、验证矩阵和目标里程碑。

---

## 0. 为什么要有这份台账

M1–M11 的每份 checklist 都有“简化边界/明确不做/已知限制”，但这些信息有三个问题：

1. **分散**：同一个边界可能出现在 M1、M2、M5、M10 多份文档里，读的时候不知道现在还算不算数。
2. **会过期**：M1 写的“LightList 是 CPU 16×16 tile”已被 M6/M7 的 GPU FPTL/cluster 取代；M2 写的“SSGI debug 留到 M2.9”已在 M2.6 实现。
3. **没有关闭条件**：很多条目只写“不做”，没写“做到什么程度算关闭、怎么验证、依赖什么”。

M12.0 的目标是把 M3–M11 的剩余边界收敛成一份**可执行的台账**：

- 每条边界只出现一次，有稳定 ID。
- 每条的现状、HDRP 参考、分类、关闭条件、依赖、目标里程碑、验证方式都写清楚。
- 已关闭的进入 D 类，只做文档回填，不再重复实现。
- 平台不可行的进入 C 类并冻结，不占 M12/M13 的 TODO。
- 后续每个 M12.x 任务只允许关闭 1–2 个 A 类边界，避免“一个里程碑同时改 GBuffer、材质、阴影、后处理”导致无法定位回归。

---

## 1. 分类规则

| 分类 | 含义 | 处理方式 |
|---|---|---|
| **A 架构型** | 改数据契约、资源布局、采样器预算、资产模型或新增底层能力；会污染后续功能与金图基线 | 提前做，独立任务；一旦新功能依赖它，先做它，不并行堆功能 |
| **B 局部增强型** | 单点 shader/CPU 数学或局部效果；不改变主数据契约 | 批量偿还，放进对应里程碑的“边界偿还窗口” |
| **C 平台/数据模型不可行** | bgfx/API 抽象不提供，或依赖 Unity 编辑器/烘焙/资产系统 | 冻结为 out-of-scope；文档保留原因，不写 TODO |
| **D 已关闭** | 已由后续里程碑关闭，但旧文档仍写着“不做” | 只回填旧文档/本台账，不再实现 |

判定规则：

- 边界是否改变 **GBuffer/DBuffer/LightData/ShadowContext/LightList/Probe/History** 的布局？是 → A。
- 边界是否只改一个 shader 的采样/滤波/权重？是 → B。
- 边界是否需要 **DXR / async compute queue / bindless / mesh shader / HDR swapchain / Unity 烘焙数据**？是 → C。
- 边界是否已在后续里程碑的验收记录里出现 `[x]`？是 → D，并核对旧文档是否过期。

---

## 2. 当前基线状态（2026-11-17）

### 2.1 已通过

- Debug 构建：518 shader variants，0 failed；M12.1 新增 `ssaoTemporal`/`ssrTemporal`/`ssgiTemporal`/`debugSsgiRaw` 后全量 O3 518/518、0 zero-byte。
- `ctest` 2/2、`py -3 tools/idl_gen.py --check`、D3D11/Vulkan `--gfx-test` 通过。
- M11.5 核心矩阵（M10 area 36 组、area shadow、M9 64/transparent、cached/mixed、variant、M8.7 base32 复跑）已在 `m11-checklist.md` 记录。
- D3D11 forward cap64 1080p 300 帧复测中位数 **67.0 fps**，过 60 门禁。

### 2.2 未收口

- **M11.0 全量 clean O3**：M12.1 已完成增量重建：518 variants/0 failed/0 zero-byte；forward 单变体约 **600–1000 秒**，全量仍不适合在 600 秒 shell timeout 内一次跑完，必须分批/增量。2026-11-22 当前 manifest 已扩到 **814/814**（补齐 forward/buffer 与 debug 变体），`shader_build.py --check` 为 0 missing；非 forward 旧二进制通过时间戳缓存复用，仍未做 clean 全量重编。
- **M11.0 fixtures/perf baseline**：尚未有仓库内脚本；M10 area 36、area16 flags、M9 64/transparent、M8.7 base32 仍靠手工命令。
- **1080p 性能复测存在波动**：D3D11 deferred cap64 中位数 **59.6 fps**（59.6/62.3/57.9），擦线；Vulkan forward/deferred **51.3/50.8 fps**，明显低于 M11.4 记录的 64.6/63.2，需要排除后台负载、未提交 M11.1c cookie/probe 改动和驱动状态。
- **未提交改动**：工作区包含 M11.1c cookie atlas / probe array / area context 等改动；在 M11.0 验证通过前不应作为 M12 基线。

### 2.3 结论

M12 的第一个任务不是新功能，而是 **M12.0：把构建、fixtures、perf 基线冻结住**；否则 M12.1 之后的优化无法判断是进步还是基线漂移。

---

## 3. 边界总表

> 状态：`open` 未开始；`in-progress` 进行中；`closed` 已关闭；`frozen` 冻结；`verify` 需要复测/回填。
> 目标里程碑是建议值，实施时以依赖和性能门禁为准。

### 3.1 A 类：架构型

| ID | 边界 | 现状 | 关闭条件 | 依赖 | 目标 | 状态 |
|---|---|---|---|---|---|---|
| **A01** | Temporal SSAO/SSR/SSGI：history、reprojection、depth/normal rejection、temporal denoise | SSAO temporal（RGBA8，`--ssao-temporal`）、SSR temporal（RGBA16F，`--ssr-temporal`）、SSGI temporal（RGBA16F+R32F depth+RGBA8 normal，`--ssgi-temporal`）均已落地，默认 opt-in；raw/history/denoised debug 已补；SSGI 双后端/1080p 门禁已记录 | temporal off 对当前基线 0 diff；temporal on 收敛、无 ghost；显式 resize/scale/开关 reset；1080p 门禁 | M3.4 TAA、M3.6 motion vectors | M12.1 | in-progress |
| **A02** | 材质特性 + 29 Lit variants：clear coat / SSS / transmission / anisotropy / iridescence | 只有 Lit standard + normal/mask/alpha clip/double-sided/light layers；M11.3 已否决无条件 29 variants | 材质模型 + GBuffer 数据 + feature flags 落地；29 variants 只在材质存在后生成 | A03、sampler/RT 预算 | M12.3 | open |
| **A03** | GBuffer/DBuffer 布局扩展：4RT DBuffer per-channel mask、decal layers、额外 MRT | GBuffer 4RT；DBuffer 3RT；decal layers/4RT 未做 | 显式 RT/sampler 预算；`maxFBAttachments`/格式 fallback；M10/M11 基线 off 0 diff | A02、设备 caps | M12.3 | open |
| **A04** | Reflection Probe v2：realtime capture、cubemap atlas、GPU convert/convolve、planar、probe volume/APV、hierarchy/streaming | 最多 8 个 probe、CPU 按 HDRP importance/volume 选 4 个、stage 14 array；Phase 1 importance/priority、Phase 2 weight/fade/multiplier/roughReflections、Phase 3 debug view、Phase 4A realtime mode/scheduling/六面 CPU 转换、Phase 4B GPU 六面捕获/readback、Phase 4C per-face DrawList/light 选择、Phase 4D capture shadow/cookie binding 复用、Phase 4E per-face capture shadow atlas、Phase 5A realtime octahedral atlas、Phase 5B HDRP texel/mip padding、Phase 5C GPU octahedral atlas convolve、Phase 5D GPU source face mip chain、Phase 5E GPU direct realtime capture、Phase 6A 4 active probe/6-layer packed oct atlas 已完成 | capture/atlas/卷积路径 + fallback；APV 单独立项 | A02?、compute、资产管线 | M13 | in-progress |
| **A05** | Volumetric Fog v2：3D VBuffer/froxel、local VFX/clouds、area/box volumetrics、PBR atmosphere | 2D screen-space raymarch + low-res history；无 3D VBuffer | VBuffer/voxelization + lighting/filtering；local VFX 资产 | compute、资产管线 | M13 | open |
| **A06** | 资产管线 v2：skin/morph/animation、Draco、KTX2/BasisU、压缩纹理、sampler wrap/filter、mask 重打包 | glTF 静态网格/材质/贴图/相机/灯光；skin/morph/animation/压缩纹理未接 | loader + 单测 + 真实场景；压缩纹理双后端加载 | glTF/cgltf、bimg | M12.4 | open |
| **A07** | GPU-driven geometry / Hi-Z：opaque/transparent GPU culling、indirect draw、Hi-Z occlusion、meshlet/mesh shader/bindless/VRS/D3D12 | GPU light-list/shadow culling 已完成；GPU-driven geometry 未做 | D3D11 固定 draw + GPU instanceCount、Vulkan indirectCount；Hi-Z compute；无 validation error | compute、A09、M7 buffer 基础 | M12.5 | open |
| **A08** | FrameSettings per-camera / Volume 栈 / FrameSettingsHistory | 只有全局 Camera FrameSettings；无 Volume 混合、per-camera override、DebugMenu 四列 | per-camera FrameSettings + override mask + Volume 优先级混合 | 编辑器/JSON 资产模型 | M13 | open |
| **A09** | Depth Pyramid compute/atlas | `RG32F` min/max + scratch 栅格路径；不是 HDRP `R32F` min-only compute/atlas | compute 单 pass min pyramid；消费者无需改语义；性能/显存记录 | compute | M12.5 | open |
| **A10** | 构建/CI/回归基线：全量 clean O3、fixtures、perf baseline | shader build 工具 v1；全量 O3 仍慢；无仓库内 fixtures | 可重复完成全量 O3；manifest/zero-byte 校验；M10/M9/M8.7/1080p fixtures 入仓 | 无 | M12.0 | in-progress |

### 3.2 B 类：局部增强型

| ID | 边界 | 现状 | 关闭条件 | 目标 | 状态 |
|---|---|---|---|---|---|
| **B01** | 阴影质量 v2：EVSM/VSM/IMS、cached directional/mixed、area+point PCSS 共存、transparent/SSS/cloud shadow | PCSS/tent/contact/cached punctual 已有；EVSM/VSM、cached directional、area+point PCSS 共存未做 | 每项独立开关 + off 0 diff；area 与 point PCSS 可同时开；cached directional 静态 0 diff | M12.2 | open |
| **B02** | Cookie atlas v2：native >256、二叉树 allocator、streaming/async upload/defrag、HDR/彩色 cookie、动态 cookie revision | M11.1c 已做 1024/512/2048 RGBA8、2px padding、mip、largest-first shelf | 每项独立；atlas 满不再只白 fallback；动态编辑可失效 | M13 | open |
| **B03** | Cached area shadow v2：defrag/persistent slot、2048 opt-in、EVSM area、screen-space area | M11.2 all-static + mixed static-first persistent slots | defrag 不破坏 0 diff；2048 opt-in；EVSM/screen-space 单独立项 | M13 | open |
| **B04** | Decals v2：4RT per-channel mask、decal layers、VFX/transparent/forward decals、normal buffer patch、cube mesh/scissor/排序 | 3RT DBuffer、全屏 quad、sidecar box decal | 4RT/layers 依赖 A03；其余每项 off 0 diff | M13 | open |
| **B05** | 后处理 v2：physical DOF/bokeh、MB tile/scattering/transparent MV、Bloom anamorphic/dirt/lens flare、SMAA、distortion/CA/film grain/dithering、grading curves/external LUT、TAAU | M3 v1：manual DOF、单 pass MB、Bloom 基础、FXAA、64³ LUT | 每项独立开关 + 双后端 + off 0 diff；TAAU 依赖 dynamic resolution | M12.6 | open |
| **B06** | Sky/IBL v2：cubemap + BSDF LUT、动态天空/clouds/backplate/distortion/flowmap、specular occlusion/DFG LUT、mip bias | equirect 1024×512×7mip + CPU GGX + SH9 | 每项独立；cubemap/BSDF 与现有 equirect 路径可切换 | M13 | open |
| **B07** | Debug/tooling v2：probe debug、GPU cluster 可视化、shadow overlay、motion arrows、pyramid mip 选择、color picker、RenderDoc | 15 个 debug 模式；ReflectionProbe CPU 参数面板已接（无 atlas overlay）；RenderDoc/F11 未接 | 每项独立；debug 不改变正常路径 | 持续 | open |
| **B08** | 256 lights 容量 | `kMaxGpuLights=128`、16-bit packing；128 为 opt-in，默认 64 | 128 稳定后研究 256；内存/cluster/性能门禁；不默认 | M12.7 | open |
| **B09** | Transparent prepass/MV/distortion | 透明不写深度、无透明 MV、无 distortion pass | 两遍透明 + MV + distortion；透明 forward 路径 0 diff | M12.6 | open |
| **B10** | MSAA deferred / partial prepass | 仅 full prepass、无 MSAA；D32F 无 stencil | MSAA deferred resolve/partial prepass 单独立项；D32F 保持 fallback | M13 | open |
| **B11** | Dynamic resolution 调度 | 只有 scale API，无帧时反馈 | 帧时反馈 + scale 控制 + history reset；TAA/后处理尺寸正确 | M12.6 | open |
| **B12** | Light layers for env/probe；shadow mask | punctual/directional/透明 light layers 已有；env/probe 未接；shadow mask 无 | env/probe layer 过滤；shadow mask 依赖烘焙（C04） | M13 | open |
| **B13** | Shadow request/atlas packing | HDRP 也是 CPU/Burst culling + dynamic/cached atlas；本项目 CPU request/atlas packing | **不作为 HDRP 对齐项**；只记录性能优化 | — | closed |

### 3.3 C 类：平台/数据模型不可行（冻结）

| ID | 边界 | 原因 | 处理 |
|---|---|---|---|
| **C01** | DXR / RT shadows / RTGI / RTAO / path tracing | bgfx 不暴露 DXR/Vulkan RT；HDRP `useScreenSpaceShadows` 本身是 ray tracing only | 冻结；不写 TODO；需要时换后端/自写平台层 |
| **C02** | Async compute / async light-list | bgfx 单队列；`--async-gpu-light-list` 只能 experimental | 冻结；不计入性能门禁 |
| **C03** | HDR output / swapchain sRGB | bgfx/GLFW 无标准 HDR swapchain 路径 | 冻结 |
| **C04** | Unity Lightmap / shadow mask / APV / Volume / DecalProjector 资产导入 | 依赖 Unity 编辑器/烘焙/Lightmap 数据；glTF 无对应数据 | 冻结 Unity 资产导入；APV 改为项目自有 `.apv` 格式/烘焙（Phase A/B/C/D/E/F 已接，含 resident-only GPU residency/slot 复用，D120，见 [17-apv-plan.md](../../docs/17-apv-plan.md)） |
| **C05** | bindless / descriptor indexing / mesh shader / VRS / D3D12 | bgfx 抽象不提供；D3D11 为当前后端 | 冻结 |
| **C06** | Disc real-time LTC | HDRP jobs 中 disc 亦标注 real-time unsupported | 冻结；sidecar 标 unsupported/近似 |
| **C07** | GPU shadow atlas packing | HDRP 本身没有 GPU atlas packing；本项目 CPU atlas 已对齐语义 | 冻结，不作为差距 |
| **C08** | 无条件 29 Lit variants | 当前没有 SSS/transmission/anisotropy/clearcoat/iridescence 材质；复制只会得到死变体 | 依赖 A02；在材质落地前冻结 |

### 3.4 D 类：已关闭项（只做文档回填）

| ID | 旧边界 | 关闭里程碑 | 需要回填的旧文档 |
|---|---|---|---|
| **D01** | per-request shadow cull、alphaMask caster、PCSS、contact shadows、cached punctual、per-light dimmer/fade/tint | M5.0–M5.3 | `m1-checklist.md` 已知限制、`m5-checklist.md` |
| **D02** | CPU LightList 16×16/64×64、GPU light screen AABB/big-tile/FPTL/cluster、GPU shadow culling/indirect | M6、M7 | `m1-checklist.md:214/338/355`、`m2-checklist.md:279` 附近 |
| **D03** | 64/128 capacity、16-bit packed FPTL、layered cluster offset、category/feature flags、light layers、cookies/IES | M8、M9 | `m8-checklist.md`、`m9-checklist.md` 旧问题列表 |
| **D04** | area rectangle/tube、area shadow、LTC、128 shadow requests/4096 atlas | M9.6、M10 | `m10-checklist.md` 开放决策 |
| **D05** | cookie atlas v1/v2、cached area shadow、variant strategy、1080p cap64 >60 fps | M11.1–M11.5 | `m10-checklist.md` 已知限制、`m11-checklist.md` |
| **D06** | histogram exposure、Bloom/ColorGrading/TAA/DOF/MB/FXAA、volumetric fog/local fog、contact shadows | M3、M4、M5 | `m1-checklist.md` 已知限制、`m2-checklist.md` 已知限制 |
| **D07** | M9.7 1080p 性能门禁 | M11.4（当前复测需复核） | `m9-checklist.md:188/414`，`m10-checklist.md:479/492` |
| **D08** | SSGI debug “留到 M2.9” | M2.6 已实现 SSGI debug | `m2-checklist.md:383` |

> 注意：D07 的“关闭”只表示 M11.4 记录过 60fps；本轮 2026-11-17 复测 D3D11 deferred 中位数 59.6、Vulkan 51.3/50.8，需要先完成 M11.0 的安静环境复测，再决定 D07 是否重新打开。
>
> ReflectionProbe debug 的 CPU 参数面板已在 A04 Phase 3 接入；atlas 像素 overlay 仍随 capture/atlas 留在 B07。

---

## 4. A 类详解

### A01 Temporal SSAO/SSR/SSGI（M12.1）

> 实现清单：`docs/m12.1-checklist.md`（SSAO + SSR + SSGI temporal 与 raw/history debug 已落地；显式 resize 与 M11.5 full-post 门禁待补）。

**现状**

- SSAO：半分辨率 `ssao -> ssao_blur -> ssao_temporal -> ssao_upsample`，RGBA8 双缓冲 history，`--ssao-temporal` opt-in。
- SSR：全分辨率 `ssr_trace -> ssr_temporal -> ssr_composite`，RGBA16F 双缓冲 history，`--ssr-temporal` opt-in；temporal off 保持 M11.5 路径。
- SSGI：半分辨率 32 rays × 8 steps + 9×9 空间去噪/upsample，`ambientBias=0.5` 部分扣除 ambient。
- TAA 已有 jitter/history/motion reprojection；`HistoryBuffer<T>` 和 resize/scale reset 已存在。

**HDRP 参考**

- SSAO：`Runtime/Lighting/ScreenSpaceLighting/HDRenderPipeline.AmbientOcclusion.cs:147-188/204-250/253-312/410-450`；`GTAO.compute`、`GTAOCommon.hlsl`、`GTAOBlurAndUpsample.compute`。
- SSR：`Runtime/RenderPipeline/HDRenderPipeline.LightLoop.cs:1118-1450`；`ScreenSpaceReflections.compute:139-227/279-460/640-671`；`ScreenSpaceTracing.hlsl:36-...`。
- SSGI：`Runtime/Lighting/ScreenSpaceLighting/ScreenSpaceGlobalIllumination.compute:26-329`；`RayMarching.hlsl:5-139`；`HDRenderPipeline.ScreenSpaceGlobalIllumination.cs:172-313/400-468/470-517`；`RayMarchingFallbackHierarchy.cs:9-30`；`GlobalIllumination.cs:21-151`。

**关闭条件**

1. 每个效果有独立 history（SSAO `R8`/`RGBA8`，SSR/SSGI `RGBA16F`），首帧 `invalid` 时写当前帧，resize/render-scale/开关变化 reset。
2. 重投影使用 TAA 的 `sourceUv - (motion.x, -motion.y)` 语义；depth/normal rejection 防止 ghost；不做 vertex velocity history。
3. temporal off 对 M11.5 当前基线逐像素 0 diff；temporal on 双后端可见收敛，静态 16 帧稳定，orbit 无持续大面积 ghost；SSR v1 无 hit-point motion 的边缘 ghost 记录在 `m12.1-checklist.md`。
4. 1080p 300 帧 full post 不超过当前基线 +10%（先记录，不承诺一次达标）。
5. `--ssao-temporal/--ssr-temporal/--ssgi-temporal` 或 profile 字段 + off 回归；Debug view 仍可看 raw/history。

**非目标**

- 不做 RTGI/RTAO/RT shadows（C01）。
- 不做 SSR 的 color pyramid/Hi-Z 全逻辑；Hi-Z 归 A09/M12.5。
- 不做透明 SSR/透明 SSAO；透明路径保持 M2 边界。
- 不做 TAAU/dynamic resolution 时间放大；B11 单独做。

**验证矩阵**

- 场景：boxes/corner（SSAO/SSGI）、Uffizi smooth metal（SSR）、`m28_blend_view`（probe fallback）。
- 后端：D3D11/Vulkan；模式：forward/deferred；尺度：1.0/0.5。
- 对比：temporal off vs 当前基线、temporal on vs 参考收敛图、history reset 用例。

### A02/A03 材质特性 + GBuffer/DBuffer（M12.3）

**现状**

- 只有 Lit standard 材质；16 个 opaque material mask；normal/mask/alpha clip/double-sided/light layers。
- GBuffer 4RT（RGBA8×3 + RGBA16F）+ D24S8；DBuffer 3RT；没有 SSS/transmission/anisotropy/clearcoat/iridescence 数据通道。
- M11.3 已否决“先做 29 个变体”；结论是变体必须跟着材质特性走。

**HDRP 参考**

- `Runtime/Material/Lit/Lit.hlsl:98-170`（29 个 `kFeatureVariantFlags`）、`Lit.shader:477-485/877-889`。
- `Runtime/Lighting/LightLoop/LightLoop.cs.hlsl:63-67`（`NUM_FEATURE_VARIANTS`、material/light feature mask）。
- GBuffer/DBuffer：`HDRenderPipeline.Prepass.cs:721-793/827-855/1321-1341/1356-1447`；`Material/Decal/Decal.cs.hlsl:33-47`；`Decal.shader:116-155`；`DecalNormalBuffer.shader:56-128`。

**关闭条件**

1. 先做材质模型（clear coat/SSS/transmission/anisotropy/iridescence 至少选 1–2 个），再做 GBuffer 通道；不允许先铺 29 个空变体。
2. GBuffer/DBuffer 扩展有显式预算：`maxFBAttachments`、格式、sampler、显存；不满足时 fallback 旧路径并打印一次原因。
3. 新材质 off 时 M11.5 基线 0 diff；on 时双后端截图有差异且无 NaN/黑块。
4. 29 variants 只在对应材质/feature flag 真实存在后生成；变体数量、编译时间、manifest 记录。
5. 29 variants 不能减少 mixed category 的 per-tile 分支；如果仍是 view-wide 变体，保留 runtime tile gating。

**非目标**

- 不做 fabric/eye/hair/AxF（除非先立材质模块）。
- 不做 lightmap/shadow mask/APV（C04）。
- 不做 29 个变体的无条件编译爆炸。

### A04 Reflection Probe v2（M13）

- 现状：sidecar 最多加载 8 个 probe（含 baked/custom equirect 与 realtime），CPU 选 4 个，stage 14 array；Phase 4B/4C/4D/4E/5A/5B/5C/5D/5E/6A 已接 GPU 六面捕获/异步 readback + CPU convert/convolve、per-face DrawList/light 选择、capture shadow/cookie binding 复用、per-face capture shadow atlas、realtime octahedral probe atlas、HDRP texel/mip padding、GPU octahedral atlas convolve、GPU source face mip chain、GPU direct realtime capture（GPU 路径无 capture readback/CPU prefilter）与 4 active probe/6-layer packed oct atlas（每层 2 region、shader 混合 4 probe、round-robin capture）；planar/APV、完整 dynamic allocator/per-pixel hierarchy、CPU fallback 预过滤收口仍未接。
- Phase 1（2026-11-25）：sidecar probe 增加 `importance`（0..32767，默认 1）；选择按 HDRP `CalculateProbePriority` 的 `volume + inverted importance` 排序，相等时用相机距离/声明序稳定排序。对应 `HDProbe.cs:730-731`、`LightLoop.cs:1554/1582/1852-1872`。最多加载 8 个、Phase 1 时 shader 只混合 2 个（Phase 6A 已扩到 4），未做 per-pixel hierarchy/streaming。
- Phase 2（2026-11-25）：sidecar probe 增加 `weight`（0..1）、`fadeDistance`（默认 10000，0 视为禁用）、`multiplier`、`roughReflections`；选择阶段按 HDRP `ComputeWeightedLinearFadeDistance`/`ComputeLinearDistanceFade` 剔除已淡出的 probe，`multiplier * weight * distanceFade` 折入探针有效 intensity，关闭 `roughReflections` 时 maxMip=0。对应 `HDProbe.cs:730-745`、`ProbeSettings.cs:126-147`、`HDUtils.cs:969-995`、`LightLoop.cs:1052-1053/1494-1497`。未改 shader，默认参数对既有路径 0 diff；weight 折入 intensity，不复刻 HDRP 的每探针归一化细节。
- Phase 3（2026-11-25）：DebugUI 增加 HDRP `showReflectionProbe` 等价开关和探针列表，显示每个已加载探针的 active slot、importance、priority、volume、contains/visibility/influence、effective intensity、maxMip、fade/weight/multiplier/rough/blend，以及当时的 2-layer array 尺寸/mip/sky fallback。数据由 `ProbeManager::debugInfo()` 归档到 `FrameDiagnostics::probes`，不是 atlas 像素 overlay。对应 HDRP `DebugDisplay.cs:1249/1323-1327/1384/1716-1731`、`LightingDebug.cs:323-340`；`HDRenderPipeline.Debug.cs:1148-1150` 的 atlas overlay 未实现。
- Phase 4A（2026-11-25）：sidecar 增加 `mode`（baked/custom/realtime）、`realtimeMode`（EveryFrame/OnEnable/OnDemand）、`timeSlicing`、`cubeResolution`（HDRP 0/128/256/512/1024/2048/4096）；`ReflectionProbeRuntimeState` 与 `probeRequiresRealtimeUpdate`/`probeNextRenderSteps`/`probeSetIsRendered`/`probeRequestRenderNextUpdate` 移植 `HDProbe.cs:295-318/346-365/840-870` 的 pending/remaining steps、每帧一次和 time-slicing 语义。realtime probe 允许无 texture，以 1×1 placeholder 参与 array；`ProbeManager::updateRealtimeProbe` 接收六面 cubemap，`EnvironmentProcessor::buildFromCubemapFaces` 按 +X/-X/+Y/-Y/+Z/-Z 面方向生成 equirect 并复用 GGX/ SH 卷积。DebugUI 显示 mode/realtime/cube/timeSlice/render count 与 capture due/steps。Phase 4A 阶段 GPU 六面捕获、readback 与 atlas 仍未接（Phase 4B 已补捕获/readback），默认 baked 路径 0 diff。
- Phase 4B（2026-11-25）：GPU 六面捕获/readback 已接。`ForwardRenderer` 为每个 realtime probe 建 6 个 RGBA32F 2D RT + 共享 D24S8 depth，按 `reflectionProbeFaceView` 的 HDRP +X/-X/+Y/-Y/+Z/-Z 面方向、90° FOV 复用 `renderSkyPass`/`renderForwardPass`；颜色先异步 `bgfx::blit` 到 `READ_BACK` texture，再 `bgfx::read`，读回后组装 `ImageAsset` 六面并调用 `ProbeManager::updateRealtimeProbe` 重建 equirect/GGX array。调度沿用 `probeRequiresRealtimeUpdate`/`probeSetIsRendered`/`probeNextRenderSteps`：非 time slicing 一帧渲染六面，time slicing 每帧一面；每面捕获分辨率上限 256（超出告警并夹取），捕获/readback 失败只告警并停止该路径。DebugUI 显示 capture probe/分辨率/已完成面数/readback pending。默认 baked 路径与截图 hash 不变；限制：复用主相机已剔除的 forward DrawList（无 HDRP per-face culling/light selection），time slicing 仍是整组六面更新，未做 cubemap atlas/GPU convolve/planar/APV。参考 `HDRenderPipeline.cs:1917-2100`、`HDUtils.cs:216-285`、`ProbeSettingsUtilities.cs:26-115`。
- Phase 4C（2026-11-25）：捕获不再复用主相机已剔除的 DrawList。每个 cubemap face 用该 face 的 `ViewState` 从完整 `EcsDrawSource`（非 ECS 时从 `RenderScene`）重建 opaque/transparent `DrawList`，`renderForwardPass` 增加可选 list override；因此 probe 能看到主相机背后的物体。每个 face 另用 `LightBuilder` 以 face position/forward/far + face frustum 重新选择 local lights（local light range AABB 做 frustum 剔除），上传 face 局部 light-data，并临时关闭 tile/cluster light list（shader 走 light-data fallback），捕获结束恢复主相机 light-data。DebugUI 增加 `face culling: opaque/transparent/lights` 计数。参考 HDRP `HDRenderPipeline.cs:1928-2100` 的 per-face `TryCull`、`HDRenderUtilities.cs:238-286` 的六面 camera settings 与 `HDProbe.cs:295-318`。仍复用主相机的 shadow atlas/directional shadow、cookie atlas 与全局 probe 数组；没有 per-face shadow/cookie 重绘，light 选择用 range AABB 近似 HDRP 的 per-face light culling（spot/area 仍以 range sphere 保守处理）。
- Phase 4D（2026-11-25）：capture 的 `LightBuilder` 在按 face 重选 local lights 后，通过 `copyShadowAndCookieBindingsFrom` 按 `Light*` 复制主相机已绑定的 shadow request index 与 cookie tile/scaleOffset；仅当主 `ShadowManager` 有有效 request 时复制 shadow，否则清空 index。主相机未选中的 probe-only cookie light 追加到 `CookieAtlas` 并上传一次；DebugUI 增加 `face culling: ... shadowed/cookie` 计数。手动 area shadow probe 验证 `shadowed=1`（D3D11），point cookie probe 验证 `cookies=1`（D3D11/Vulkan）。该阶段仍不做完整 per-face shadow/cookie 重绘；probe-only shadow 需要独立 caster culling/draw list（Phase 4E 已补 shadow atlas）。
- Phase 4E（2026-11-25）：realtime capture 增加独立 per-face shadow atlas。`ForwardRenderer` 惰性初始化第二个 `ShadowManager`（关闭 cached punctual/area），为 directional/punctual/area 建独立 framebuffer；每个 face 用 capture `LightBuilder`、face `ViewState`/`Camera` 重建 shadow requests，在颜色 pass 前用 `m_shadowDrawList` 渲染；capture forward 通过 `activeForwardShadowManager()` 绑定该 manager 的 texture/context/shadow uniforms，结束后恢复主相机。主相机 shadow request 为 0 时 probe-only shadow 仍可生成（手动 point probe：main `requests=0`、capture `shadowRequests=6`、`shadowed=1`、caster 在 face 内时 `drawn=2`，D3D11/Vulkan）；独立 atlas 初始化失败时回退 Phase 4D binding。cookie atlas 与视角无关，仍复用全局 tile，不另建 per-face cookie atlas。DebugUI 增加 `shadowReq`。默认 baked 路径 0 diff；额外 shadow atlas 约 52MB，capture 仍走 CPU shadow draw list，不启用 GPU shadow culling/indirect。
- Phase 5A（2026-11-26）：realtime probe 增加 octahedral atlas，active array 扩为 4 层。layer 0/1 保留 CPU 预卷积的 equirect mip，用于 baked 和 atlas 失败 fallback；layer 2/3 存两个 active slot 的 realtime oct map。`EnvironmentProcessor::buildOctahedralAtlas` 按 HDRP `Packing.hlsl:57-84` 的 oct 编码反向映射，从已有 GGX mip 生成方形 map；为兼容 2:1 array，方形 map 放在层左半，`u_probe_global.w = height/width`，shader 用 `octUV.x * w` 采样。`u_probe_params*.w=-1` 标记 atlas、1.0 标记完整 equirect；默认 baked 保持原采样结果。DebugUI 增加 `layers`/`atlas_slots`；手动 probe-only D3D11 日志确认 `active probe array 512x256 (7 mips, 4 layers)` 与 slot 使用 oct atlas。`hbg_tests` **261/35073**，D3D11 全量 **65 PASS / 28 SKIP / 0 FAIL**（`build/ci/a04_phase5a_d3d11_report.txt`）。限制：方形 map 横向半分辨率、无 HDRP texel/mip padding、CPU 生成/卷积、无 GPU convolve、只 2 active slot。
- Phase 5B（2026-11-26）：octahedral atlas 增加 HDRP texel/mip padding。`EnvironmentProcessor::buildOctahedralAtlas` 用 `Common.hlsl:1715` 的 `RepeatOctahedralUV` 生成镜像 border；默认 `lastValidCubeMip=3`、16 texel base padding（slot 小按 `slot/8` 夹取），mip3 后 padding 每级翻倍。`u_probe_global.w` 改存 padded content width；shader 按 `LightLoopDef.hlsl:67-76` 的 `padding *= 2^max(lod-mipPadding,0)` 采样。默认 baked 0 diff；手动 D3D11/Vulkan probe-only 日志确认 `active probe array 512x256 (7 mips, 4 layers, atlas padding 16/3 texels)`；`hbg_tests` **263/40550**，D3D11 全量 **65 PASS / 28 SKIP / 0 FAIL**（`build/ci/a04_phase5b_d3d11_report.txt`）。仍无 GPU convolve/planar/atlas allocator。
- HDRP：`HDProbe.cs:295-318/346-365/735-803/840-870`、`ProbeSettings.cs:141-175/283-298`、`HDUtils.cs:969-1011`、`VolumeProjection.hlsl:8-115`、`ReflectionProbeTextureCache.cs:126-135/243-329/594-636`、`LightEvaluation.hlsl:779-821`、`Lit.hlsl:1912-2007`、`HDRenderPipeline.cs:1928-2100/3304-3350`、`HDRenderUtilities.cs:238-286`。
- Phase 5C（2026-11-26）：新增 `probe_convolve.cs.sc`，从六个捕获 RGBA32F 面按 HDRP `IBLFilterGGX.FilterCubemap`/`GGXConvolve.shader` 的 `IntegrateLD` 做 GGX 方差采样（mip0 直接采样，mip1..6 为 21/34/55/89/89/89 样本），直接把 padded oct mip 写入 stage 14 active probe array 的 layer 2/3（`IMAGE2D_ARRAY_WO`），不新增 sampler/texture。mip padding 复用 `EnvironmentProcessor::octahedralAtlasPadding`；compute view 3990 在 capture view 4000 前执行，`pollProbeCaptureReadback` 下一帧才标记 ready；同一 probe 连续捕获复用 active array。`--probe-gpu-atlas`/`--no-probe-gpu-atlas` 控制路径，compute/imageRW/RGBA32F image write/program 不可用时回退 Phase 5B CPU atlas。默认 baked 0 diff；D3D11/Vulkan realtime 日志 `GPU octahedral atlas queued/ready`、`slot 0 uses octahedral atlas`（`build/ci/a04_phase5c_manual_d3d11.log` / `..._vulkan.log`）；带 sky 金属场景 GPU vs CPU 每后端 **7414 px/max2（D3D11）**、**7504 px/max3（Vulkan）**；`hbg_tests` **264/40556**，manifest **812/812**，D3D11 全量 **65 PASS / 28 SKIP / 0 FAIL**（`build/ci/a04_phase5c_d3d11_report.txt`）。限制：capture readback 与 equirect/CPU fallback 预过滤仍保留；GPU 源 cubemap 无 mip chain；planar/atlas allocator 仍 open。render-test/Application shutdown 前 drain 2 帧，避免 pending capture/readback/compute 与资源销毁竞争。
- Phase 5D（2026-11-26）：按 HDRP `ReflectionProbeTextureCache.PrepareCubeReflectionProbeTexture` 的 `GenerateMips` 语义，新增 `probe_downsample.fs.sc` fullscreen 4-tap box，将六面捕获颜色 mip1..N 写入独立 mip framebuffer（view 4020..4061，晚于 capture/blit；最多 7 级，128² 为 7 级（更小分辨率按 floor(log2)+1 减少））。`probe_convolve.cs.sc` 用 `u_probeConvolveParams2.z` 限制 `sourceLod` 并采样 source mip；仅 GPU atlas 路径生成，mip RT/program 不可用时回退 mip0。capture readback 仍只读 mip0，CPU equirect fallback 预过滤不变。默认 baked 0 diff；D3D11/Vulkan 日志 `capture source mips=7 at 128x128`、`GPU octahedral atlas queued/ready`，manifest 814/814；`hbg_tests` 264/40556，D3D11 全量 65 PASS/28 SKIP/0 FAIL（`build/ci/a04_phase5d_d3d11_report.txt`）。
- A04 Phase 5E（2026-11-26）：GPU direct realtime capture，移除 GPU atlas 路径的 capture readback/CPU equirect prefilter。`ForwardRenderer` 在 GPU atlas 启用且 probe 已有 active slot 时进入 `gpuDirect`，只渲染六面并生成 source mip，不再分配 `BGFX_TEXTURE_READ_BACK`、不执行 capture blit/read、不调用 `EnvironmentProcessor::buildFromCubemapFaces`；`ProbeManager::prepareGpuRealtimeProbe` 以捕获分辨率推导 active array（4x/2x，最多 7 mip），不构建 CPU environment，`finishGpuRealtimeProbe` 只更新 runtime/render count（maxMip 在 prepare 设置）；随后原有 `runProbeAtlasConvolve` 直接写 padded oct mip。参考 HDRP `HDRenderPipeline.cs:1928-2100` 的 RenderTexture 捕获和 `ReflectionProbeTextureCache.cs:243-324` 的 `GenerateMips`+`FilterCubemap`，不再把 GPU 源回读为 CPU equirect。GPU prepare/convolve 失败时关闭 GPU atlas 并按原 CPU readback 路径重试；`--no-probe-gpu-atlas` 保持 CPU；非 active probe 等下次选中再捕获。验证：GPU direct D3D11/Vulkan 轨道+sky 截图与 Phase 5D GPU 路径逐字节一致（D3D `4E7FC28F0AC85E5713C7F22C4A59D69B8BF5888BC813239355286FF9DB427DD9`、Vulkan `E2C5D5B8FCE5DE86E2E456F5D9538C20B37D647DF82B8E8FF94C4D3E17717458`），CPU `9BA7D6544F9127194ABE01EA139F9DD0360B7F92C27486C9DB690175A698AE99` 不变；time slicing D3D/Vulkan `1A68CC9B…`/`01AE24A9…` 与 Phase 5D 一致。日志无 `probes.captureReadback*`、`source mips=7`、`active array 512x256`；GPU vs CPU D3D 9414 px/max1、Vulkan 1774 px/max1；`hbg_tests` 264/40556；D3D 全量 65 PASS/28 SKIP/0 FAIL（`build/ci/a04_phase5e_d3d11_report.txt`）；Debug ctest 3/3。
- A04 Phase 6A（2026-11-26）：4 active probe + packed oct atlas。`kMaxActiveReflectionProbes=4`，active array 6 层（4 equirect + 2 oct atlas；每层 2 个 region，slot 0/2 左、1/3 右）；`u_probe_atlas*` 传 layer/x offset，`environment.sc` 混合 4 probe，GPU convolve/CPU upload 写对应 region；`tryStartProbeCapture` 用 round-robin cursor 防止 EveryFrame probe 饥饿。参考 HDRP `LightLoop.cs:1507-1590`、`ReflectionProbeTextureCache.cs:75-100/135-149`。默认 baked 0 diff；`hbg_tests` 265/40575，manifest 814/814，D3D11 65 PASS/28 SKIP/0 FAIL（`build/ci/a04_phase6a_d3d11_report_final.txt`）；单 probe orbit D3D GPU `AA48…`/CPU `BECA…`（1774 px/max1）、Vulkan GPU `E2C5…`/CPU `A0A1…`（1774 px/max1），四 probe D3D GPU `7CED…`/CPU `109B…`（140 px/max1）、Vulkan GPU `57B6…`，time slice no-sky D3D/VK `01AE…`。限制：仍是 4 个固定全局 slot，每层固定 2 region，未做 >4/HDRP dynamic allocator、per-pixel hierarchy/streaming、planar/APV；CPU fallback readback/prefilter 保留。

- 关闭条件：realtime capture（cubemap RT + GPU 六面捕获 + GPU direct/CPU fallback + convolve）、完整 HDRP-style cubemap atlas（动态 slot/allocator）、probe hierarchy/streaming；每项 off 0 diff。Phase 4A/4B/4C/4D/4E/5A/5B/5C/5D/5E/6A 已关闭 realtime 数据/调度、基础 GPU 六面捕获/readback、per-face DrawList/light 选择、capture shadow/cookie binding 复用、per-face capture shadow atlas、realtime octahedral atlas、HDRP texel/mip padding、GPU octahedral atlas convolve、GPU source face mip chain、GPU direct realtime capture 与 4 active probe/packed atlas；debug view 已在 Phase 3 关闭（不含 atlas overlay）；importance/priority 与 fade/lighting settings 已在 Phase 1/2 关闭，但不等于完整 hierarchy；planar/APV、完整 dynamic allocator/hierarchy/streaming 与 CPU fallback prefilter 收口仍 open；GPU direct 路径不再 capture readback。
- 非目标：APV 单独立项；不做 Unity 资产导入。

### A05 Volumetric Fog v2（M13）

- 现状：2D screen-space raymarch + low-res history + local box/sphere + 2D mask；无 3D VBuffer/froxel。
- HDRP：`Fog.cs:17-72/207-273`、`VolumeVoxelization.compute:51-99`、`VolumetricLighting.compute:157-290/574-774`、`AtmosphericScattering.hlsl:241-333`、Core `VolumeRendering.hlsl:128-193/271-304`。
- 关闭条件：VBuffer voxelization + lighting/filtering + opaque/transparent 采样；local VFX/clouds 资产；area/box light volumetrics；PBR atmosphere 单独立项。
- 非目标：不做 froxel 可见性缓冲的完整 HDRP 调度；不做体积云材质。

### A06 资产管线 v2（M12.4）

- 现状：cgltf 静态网格/材质/贴图/相机/`KHR_lights_punctual`；MikkTSpace；sidecar。
- 未做：skin/morph/animation、Draco、`KHR_texture_basisu`/KTX2、压缩纹理、sampler wrap/filter、mask 重打包、Sponza 完整贴图。
- 关闭条件：每项 loader + 单测 + 真实场景；压缩纹理双后端加载；sampler wrap/filter 与 glTF 一致。
- 非目标：不做 Unity 资产导入；不做完整 glTF 扩展宇宙。

### A07/A09 GPU-driven / Hi-Z / Depth Pyramid（M12.5）

- 现状：GPU light-list/cluster/shadow culling/indirect 已完成；GPU-driven opaque/transparent、Hi-Z、meshlet/mesh shader/bindless/VRS/D3D12 未做；depth pyramid 仍是 `RG32F` min/max + scratch 栅格。
- 平台事实：D3D11 `indirectCount=false`，Vulkan `indirectCount=true`（gfx-test caps）；D3D11 需要固定 draw 数 + GPU instanceCount。
- HDRP：`DepthPyramid.compute`、`MipGenerator.cs:62-118`；GPU-driven 参考 HDRP culling/indirect 路径（实施时补 file:line）。
- 关闭条件：D3D11/Vulkan 各自路径；Hi-Z occlusion 有 off 0 diff；depth pyramid compute 语义与现有消费者一致；性能/显存记录。
- 非目标：C05 的 bindless/mesh shader/VRS/D3D12。

### A08 FrameSettings/Volume（M13）

- 现状：全局 Camera FrameSettings；无 per-camera override、FrameSettingsHistory、Volume 混合。
- HDRP：`FrameSettings.cs:107/429/455/508/658/820`、`FrameSettingsDefaults.cs:7/92/149`、Core `VolumeManager.cs`。
- 关闭条件：per-camera FrameSettings + override mask + Volume 优先级混合；JSON/调试面板；sanitize 不变。
- 非目标：完整 Unity Volume 资产/编辑器。

### A10 构建/CI/回归基线（M12.0）

- 现状：shader build 工具 v1；全量 O3 慢；无仓库内 fixtures；perf 复测有波动。
- 关闭条件：
  1. 全量 O3 可重复完成（按输出分组、断点续跑、单变体超时、失败报告），manifest/zero-byte 校验。
  2. `tools/regression.py`（或等价工具）+ fixtures：M10 area 36、area16 flags、M9 64/transparent、M8.7 base32、1080p perf。
  3. 1080p cap64/cap128、D3D11/Vulkan、forward/deferred 的 5–7 次中位数和方差入文档。
  4. M11.1c 未提交改动验证后提交；M11.0/M11.5 状态更新。
- 非目标：不在 CI 里跑 1 小时的全量 O3；CI 用增量 + 关键变体。

---

## 5. M12 里程碑拆分

| 里程碑 | 主题 | 关闭边界 | 出口标准 |
|---|---|---|---|
| **M12.0** | 边界台账 + 构建/CI/基线 | A10、D08；冻结 C 类 | 台账评审通过；全量 O3 可重复；fixtures/perf 入仓；M11.5 基线复核 |
| **M12.1** | Temporal screen-space | A01 | temporal off 0 diff；on 双后端收敛；resize/scale reset；性能记录 |
| **M12.2** | 阴影质量 v2 | B01（+B03 可并入） | EVSM/VSM、cached directional、area+point PCSS 共存；每项 off 0 diff |
| **M12.3** | 材质 + GBuffer/DBuffer | A02、A03 | 至少 1–2 个新材质；GBuffer 预算明确；旧基线 off 0 diff；29 variants 有前提 |
| **M12.4** | 资产管线 | A06 | skin/morph/anim/压缩纹理/sampler 至少完成一组；真实场景 |
| **M12.5** | GPU-driven / Hi-Z / Depth Pyramid | A07、A09 | D3D11 固定 draw + GPU instanceCount；Vulkan indirectCount；Hi-Z/depth pyramid 语义一致 |
| **M12.6** | 后处理/透明/动态分辨率 | B05、B09、B11 | 每项独立开关；TAA/后处理尺寸正确；off 0 diff |
| **M12.7** | 256 lights 研究 | B08 | 128 稳定；256 压力场景；不默认 |
| **M13** | Probe/Volumetric/Decal/Sky v2 | A04、A05、B02、B04、B06 | 按子项验收；Unity APV/lightmap 资产导入仍冻结；APV Phase A/B/C/D/E/F 自有格式/placement/光照/sky occlusion/动态/fallback/CPU cell streaming/deferred per-pixel/resident-only GPU residency/slot 复用/基础 forward per-pixel（buffer/4³ probe 8-corner trilinear，base+normal-map 变体、runtime mask/alpha/double-sided、Phase G L2、normal/view bias、sky shading direction、cross-brick/level blend、debug view、bake-time denoise 与 4 灯 probe occlusion）已接，GPU maxBricks/maxPoolBytes 预算门禁已接，后续阶段见 [17-apv-plan.md](../../docs/17-apv-plan.md) |

顺序理由：

- M12.1 先做：复用 TAA/history，改动集中在屏幕空间 pass，不碰 GBuffer/材质/阴影契约。
- M12.2 与 M12.1 独立，可并行；但同一时间只允许一个主任务，避免双后端矩阵互相污染。
- M12.3 是最大的契约变更，放在 temporal/shadow 稳定之后；否则 GBuffer 一改，所有金图失效。
- M12.4 资产管线可以更早，但它不阻塞渲染边界；按内容需求提前。
- M12.5 是性能/规模化，放在视觉边界之后；依赖 compute 和 A09。
- M12.6/M12.7 作为局部偿还；M13 是大系统（probe/volumetric/decal/sky）。

---

## 6. 每个任务的 DoD

1. **源码**：实现前读 HDRP/Core/bgfx 对应源码，任务记录实际 `file:line`；不以旧文档替代源码。
2. **契约**：改数据布局/采样器/RT 时，先写预算和 fallback；不满足 caps 时打印一次原因并回退。
3. **开关**：新增功能必须有 CLI/FrameSettings/profile 开关；off 时对上一里程碑基线 0 diff。
4. **测试**：CPU reference/单测覆盖数学边界；GPU 路径用双后端截图矩阵。
5. **验收**：D3D11/Vulkan、forward/deferred、buffer/texture/CPU（适用时）、0/1/2/4/8/16 灯或对应场景规模。
6. **性能**：记录 1080p 300 帧中位数、CPU submit、GPU frame、pass/draw；不以单次峰值当结论。
7. **文档**：回填 checklist、`implementation-plan.md`、README；旧文档的过期边界一并修正。
8. **不回归**：`hbg_tests`、`ctest`、`hbg_idl_check`、双后端 `--gfx-test`、`git diff --check`。

---

## 7. 文档回填清单（M12.0 内完成）

- `docs/m1-checklist.md`：
  - `:214` LightList 仍写“CPU 屏幕空间 AABB v1，不是 HDRP GPU compute/cluster”；M6/M7 已关闭，改为“已由 M6/M7 GPU light-list/cluster 关闭；剩余 256 lights/async”。
  - `:338` “LightCluster 是 16×16 屏幕空间 LightList tile”；M2.3/M6 已升级为 64×64×32 CPU + GPU cluster，修正。
  - `:355` 已知限制重复旧 LightCluster 描述；改为指向本台账 A01/B08。
- `docs/m2-checklist.md`：
  - `:383` SSGI debug “M2.9 统一接入”；M2.6 已实现，修正。
  - `:484` ReflectionProbe debug “M2.9 若需要再补”；仍未实现，保留并登记为本台账 B07。
  - `:279-281` cluster 边界保留；补充“M6.2 已 GPU cluster，M9 已 layered/category/layers”。
- `docs/m5-checklist.md` / `m6-checklist.md` / `m7-checklist.md`：
  - 把“明确不做”中已由 M7/M8/M9/M10/M11 关闭的项加“closed by Mx”或删除。
- `docs/m9-checklist.md` / `m10-checklist.md`：
  - M9.7 性能门禁改为“M11.4 记录通过，2026-11-17 复测需复核”；不直接写 `[x]`。
- `docs/m11-checklist.md`：
  - M11.0/M11.5 保持 `[~]`，直到全量 O3/fixtures/perf 收口。
- `README.md` / `docs/implementation-plan.md`：
  - 增加 M12 台账入口和“平台不可行冻结”说明；不复制台账全文。

---

## 8. HDRP/Core 源码索引

本台账引用的主要源码（任务实施时补实际 `file:line`）：

- 材质/GBuffer：`Runtime/Material/Lit/Lit.hlsl:98-170`、`Lit.shader:477-485/877-889`、`Lighting/LightLoop/LightLoop.cs.hlsl:63-67`、`RenderPipeline/HDRenderPipeline.Prepass.cs:721-793/827-855/1321-1341/1356-1447`。
- SSAO：`Runtime/Lighting/ScreenSpaceLighting/HDRenderPipeline.AmbientOcclusion.cs:147-188/204-250/253-312/410-450`、`GTAO.compute`、`GTAOCommon.hlsl`、`GTAOBlurAndUpsample.compute`。
- SSR：`Runtime/RenderPipeline/HDRenderPipeline.LightLoop.cs:1118-1450`、`Lighting/ScreenSpaceLighting/ScreenSpaceReflections.compute:139-227/279-460/640-671`、`ScreenSpaceTracing.hlsl:36-...`。
- SSGI：`Runtime/Lighting/ScreenSpaceLighting/ScreenSpaceGlobalIllumination.compute:26-329`、`RayMarching.hlsl:5-139`、`HDRenderPipeline.ScreenSpaceGlobalIllumination.cs:172-313/400-468/470-517`、`RayMarchingFallbackHierarchy.cs:9-30`、`GlobalIllumination.cs:21-151`。
- Probe：`Runtime/Lighting/Reflection/HDProbe.cs:735-803`、`Utilities/ProbeSettings.cs:141-175/283-298`、`Lighting/Reflection/VolumeProjection.hlsl:8-115`、`ReflectionProbeTextureCache.cs:126-135/243-329/594-636`、`LightEvaluation.hlsl:779-821`、`Lit.hlsl:1912-2007`。
- Fog：`Runtime/Lighting/AtmosphericScattering/Fog.cs:17-72/207-273`、`VolumeVoxelization.compute:51-99`、`VolumetricLighting.compute:157-290/574-774`、`AtmosphericScattering.hlsl:241-333`、Core `VolumeRendering.hlsl:128-193/271-304`。
- Shadow：`Runtime/Lighting/Shadow/HDShadowAlgorithms.hlsl:36-144`、`HDShadowManager.cs:872-890/1420-1565`、`HDCachedShadowAtlas.cs:23-83/342-467`、`HDCachedShadowManager.cs:41-52/127-143`、`HDDynamicShadowAtlas.cs:206-270`、`HDShadowUtils.cs:45-71/121-141/161-...`。
- Cookie：`Runtime/Lighting/LightCookieManager.cs:37-62/242-321/382-430`、`CookieSampling.hlsl:29-55`、`LightEvaluation.hlsl:16-113/233-257/380-435`、Core `PowerOfTwoTextureAtlas.cs:26/108-109`、`Texture2DAtlas.cs:606-665`。
- Light list/容量：`Runtime/RenderPipeline/HDRenderPipeline.LightLoop.cs:665-697`、`Lighting/LightLoop/LightLoop.cs:101-110/558-565/635-653/871-874/1921-1954`、`LightLoopDef.hlsl:245-330`、`lightlistbuild.compute:57`、`lightlistbuild-clustered.compute:256-500`、`Packages/com.unity.render-pipelines.high-definition-config/Runtime/ShaderConfig.cs:129-151`。
- 后处理：`Runtime/RenderPipeline/HDRenderPipeline.PostProcess.cs:802/1455-1585`、`PostProcessing/Shaders/Exposure.compute:15-153`、`FinalPass.shader:170-205`、Core `Color.hlsl:608-786`、`PhysicalCamera.hlsl:12-74`。
- FrameSettings：`Runtime/RenderPipeline/Settings/FrameSettings.cs:107/429/455/508/658/820`、`FrameSettingsDefaults.cs:7/92/149`、Core `Runtime/Volume/VolumeManager.cs`。
- Sky：`Runtime/Sky/HDRISky/HDRISkyRenderer.cs:90-161`、`HDRISky.shader`、`Sky/SkyUtils.hlsl:14-39`、`Sky/AmbientProbeConvolution.compute:51-215`、`Material/GGXConvolution/IBLFilterGGX.cs:129-194`、`GGXConvolve.shader`。
- Debug：`Runtime/Debug/DebugDisplay.cs:55-139`、`Runtime/Debug/DebugFullScreen.shader:230-475`。
- Async：`Runtime/RenderPipeline/Settings/FrameSettings.cs:393-407/599-606`、`HDRenderPipeline.LightLoop.cs:677`。
- RT-only screen-space shadow：`Runtime/Lighting/HDAdditionalLightData.cs:622-638`。

---

## 9. 下一步

1. **M12.0**：manifest 814/814 与 CI `--check` 已完成；剩余 A10 的 clean 全量 O3 与 1080p perf 中位数复核，作为 opt-in 收口。
2. **M12.1**：SSAO + SSR + SSGI temporal 与 raw/history debug 已完成；下一步补显式 resize 与 M11.5 1080p full-post 门禁。
3. 每个 M12.x 完成后，更新本台账状态列，不把新模块写回旧 checklist。

---

## 10. 变更记录

- 2026-11-17：创建 M12 边界台账；核对 M3–M11 的“明确不做/已知限制”；登记 A/B/C/D 类边界；记录 M11.0/M11.5 未收口项和 2026-11-17 性能复测波动。
- 2026-11-17：M12.1 temporal SSAO 落地：RGBA8 双缓冲 history、TAA 语义重投影、depth rejection、`--ssao-temporal` opt-in；全量 O3 512/0 zero-byte；详见 `docs/m12.1-checklist.md`。
- 2026-11-17：M12.1 temporal SSR 落地：RGBA16F 双缓冲 history、surface motion 重投影、depth 拒绝、current-dominant 0.1、`--ssr-temporal` opt-in；D3D11/Vulkan 静态/orbit/TAA/0.5 scale 0 diff；全量 O3 514/0 zero-byte；详见 `docs/m12.1-checklist.md`。
- 2026-11-17：M12.1 temporal SSGI 落地：RGBA16F RGB+sample-count history、R32F depth、RGBA8 normal、MRT、surface motion、depth/normal 拒绝、`--ssgi-temporal` opt-in；1080p TAA+DOF+MB 双后端 >100 fps；全量 O3 516/0 zero-byte；详见 `docs/m12.1-checklist.md`。
- 2026-11-17：M12.1 raw/history debug 落地：SSAO/SSR/SSGI 增加 `-raw` / `-history` / `-denoised`；history 显示上一帧 temporal buffer；D3D11/Vulkan 1280x720 `--no-shadows` 验证；SSGI 新增 `debug_ssgi_raw.fs.sc`；Shader 518/0 zero-byte。
- 2026-11-22：补齐 `forward.fs.2..7`、`forward_buffer.fs.1..5` 与全部 debug DXBC/SPIR-V；manifest 798/798；新增 `shader_build.py --check` 并接入 `tools/ci_regression.ps1`；D3D11+Vulkan 全量 CI（含 1M benchmark）通过。T2 backlog 见 `docs/16-t2-backlog.md`。
