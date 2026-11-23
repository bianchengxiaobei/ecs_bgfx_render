# 14 决策记录与风险

## 1. 已确定决策

| 编号 | 决策 | 来源 |
|---|---|---|
| D1 | 功能对齐 Entities Graphics 1.0.16 运行时，不做 Unity API/Shader/Editor 兼容 | 用户确认 |
| D2 | 渲染后端使用 hdrp-bgfx；允许修改 renderer/shader | 用户确认 |
| D3 | ECS 使用 entt 3.13.0（本地 `E:\Learn\entt`） | 用户确认 + 环境 |
| D4 | 场景总实体 1M；同屏可见通常远小于 1M | 用户确认 |
| D5 | 目标主流桌面 GPU / 1080p60；D3D11+Vulkan | 用户确认 |
| D6 | 输入 glTF + sidecar；1M 实例用二进制实例组 | 用户确认 |
| D7 | 单人开发；12 个月 beta，15–18 个月完整 | 用户确认 |
| D8 | 第一年覆盖全部 T1：蒙皮/BlendShape/Lightmap/SH/遮挡/拾取/编辑器/冻结/材质覆盖/调试 | 用户确认 |
| D9 | 遮挡第一年用 Hi-Z，不移植 EG masked rasterizer | 本文档决策 |
| D10 | 逐实例属性第一年 128B attribute + 纹理 fallback | 本文档决策 |
| D11 | 透明第一年逐 item 排序；大规模透明后置 | 本文档决策 |
| D12 | 渲染器 fork 到 `renderer/`，旧 RenderScene 路径保留 | 本文档决策 |
| D13 | 不做 URP/Built-in 材质属性；只实现 HDRP 常用属性 | 本文档决策 |
| D14 | 不做 deep HLOD；单层 LOD | 本文档决策 |
| D15 | 变形第一年 dense 4-bone + ≤8 BlendShape target | 本文档决策 |
| D16 | 本机使用 `vs2022-local` 预设复用已缓存依赖；`vs2022` 保留 FetchContent 路径 | M0 实施决策 |
| D17 | 本机默认 `HBG_BUILD_SHADERS=OFF`，使用 `renderer/shaders/build` 预生成 shader；M11.0 再解决 O3 工具链 | M0 实施决策 |
| D18 | M2 上传先用 CPU staging + `bgfx::update`，不移植 `ThreadedSparseUploader` compute 上传；60fps 不达标时再切 compute | M2 实施决策 |
| D19 | entt 脏检测用 `on_update` + `registry.patch` 和显式 `DirtyTracker::markEntity`；不模拟 ECS chunk version | M2 实施决策 |
| D20 | `BatchTable` 通过 `BatchAllocationPolicy` 解耦 GPU；`InstanceStoreBatchAllocator` 放在 `ecs_gpu`，保持 `ecs_core` 不依赖渲染资源 | M2 实施决策 |
| D21 | ECS source 接管 forward opaque、prepass、GBuffer/deferred、motion vectors、shadow caster 与透明；`m_gbufferDrawList` 非空时启用 deferred，否则回退 forward | M2/M3 实施决策 |
| D22 | M2 增量 builder 按 slot 处理新增/迁移/脏 transform；旧 slot 通过 `retiredBatchSlots` 释放并写零矩阵，batch bounds 只重算受影响批；source 在结构变化后重 build | M2 实施决策 |
| D23 | source 模式暂时关闭 GPU shadow culling/indirect，shadow 走 CPU per-request 剔除 + persistent `ShadowInstanced`；避免 GPU caster 数据要求每实例 world 矩阵。后续 M4/M5 已启用 GPU shadow；property batch 使用 5 vec4 compact instance（见 D32） | M2 实施决策 |
| D24 | prepass/GBuffer instanced 复用 `forward_instanced.vs.bin`：三者片元输入相同（`v_worldPos/v_normal/v_tangent/v_bitangent/v_texcoord0`），只新增 `PrepassInstanced`/`GBufferInstanced` program 选择与 manifest 条目，避免新增 VS 和 DXBC 重编译 | M3 实施决策 |
| D25 | source deferred 只在 `m_gbufferDrawList` 非空时启用；否则回退 forward。deferred 的 forward-only 补绘制依赖 `m_forwardOpaqueDrawList`，unlit 使用 `ForwardUnlit`/`ForwardUnlitInstanced` | M3 实施决策 |
| D26 | 持久实例布局固定为 128B：`i_data0..3` 当前 world、`i_data4..7` 上一帧 world；`motion_vectors_instanced.vs` 复用 `motion_vectors.fs`。当前所有 opaque batch 都参与 MV，静态 batch 过滤留作后续优化 | M3 实施决策 |
| D27 | 透明 source 将 batch 按 RenderWorld slot 展开为单实例 `DrawItem`，每个 item 绑定持久 buffer 的单个 instance range，保持逐 item back-to-front 排序；后续大规模透明改为 batch 内排序/上传 | M3 实施决策 |
| D28 | Unlit/ForwardOnly 使用独立 `forward_unlit.fs`（baseColor/alpha + alpha clip），复用 `forward.vs`/`forward_instanced.vs`；`forwardProgramPass` 按 `material.type` 选择 `ForwardUnlit`/`ForwardUnlitInstanced`，覆盖 reference/source、forward/deferred 与透明 unlit | M3 实施决策 |
| D29 | `RenderFilterSettings` 在 `BatchTable` 内去重为 `BatchFilterSettings` 表，`BatchKey.filterIndex` 固定；`DrawItem` 携带 light layer/shadow/motion/receive/static flags，reference 与 source 共用 pass mask 裁剪规则 | M3 实施决策 |
| D30 | M5 属性模式使用 256B stride：world 后 `i_data4` 放 16B packed HDRP 属性块（half BaseColor、RGBE Emissive、UNORM8 metallic/smoothness/alphaCutoff、mask）；属性 batch 不写 prevWorld 并跳过 MotionVectors。SoA `propertyStreams` 保留为容量/元数据；renderer 通过 `instancePropertyMask` 选择 forward/unlit/GBuffer/deferred/alpha-clip property pass，prepass/shadow 的属性 alpha-clip 使用独立 property variant，property-only 更新写 `instanceOffset+64` 的 16B raw 区间。material normal/mask/double 位经 `instancePropertyVariant` 压成 8 个 property fragment 变体；Metallic/Smoothness 与 mask B/G 相乘。由于本机 Vulkan 对更多 active instance attribute 不稳定，property VS 只声明 `i_data0..4` | M5 实施决策 |
| D31 | MaterialOverride JSON 按 EG Baker 语义处理：`baseMaterial` 仅校验存在、实体保留 base material，`properties` 按 EG `GetTypeFromAttrs` 语义查 `MaterialPropertyRegistry`，写入对应 typed 组件；默认重载使用内建五属性，自定义重载支持任意已注册组件；未注册属性 skip；JSON 可 round-trip。smoke 用 `--material-overrides=path` 自动启用属性路径并按实体轮转 | M5 实施决策 |
| D32 | 9–1,048,576 vec4 属性走 per-batch RGBA32F `InstancePropertyTexture`（T2-01 Phase 1/2a/2b；原 9–32）：width 固定 2048，slot 索引写入 `i_data4.x`，texel 0–4 固定五属性、5+ 存自定义属性；Phase 2b 把 layout 预算提升到 16MiB / 1,048,576 自定义 vec4、1,048,591 texels，并用 `maxCapacityFor`/`maxEntitiesForBatch` 按 `width*height/texels` 限制 batch capacity（最大 layout 为 31）；stage 15 复用 cookie 槽，fallback shader 关闭 cookie；forward fallback 暂只编译 variant 0；fallback shader 使用 O2 以避开 D3D O3 编译爆炸；GPU shadow compact instance 改为 5 vec4 保留属性/index；纹理更新按 dirty 行区间调用 `updateTexture2D`；forward texture fallback 的 normal/mask/double 全变体暂未合入（D3D `shaderc -O2` 单 alpha/buffer variant 可超过 900s），当前保留 variant 0 | M5 实施决策 |
| D33 | 内建 instance property texel offset 由 `config/instance_properties.idl` 生成 C++/shader 常量；C++ 与 shader 不再各自硬编码 0–4。生成文件为 `src/ecs_render/generated/instance_properties.h`、`renderer/shaders/include/generated/instance_properties.sc`，`--check` 覆盖。D3D forward lit texture fallback 的 `shaderc` O1/O2 在 D3DCompile 内部失败，当前 D3D 二进制以 O0 重编译且截图 hash 与 O2 参考一致（9D343132…）；后续应拆分该 shader 或优化编译路径 | M5 实施决策 |
| D34 | M7 蒙皮保留 **vertex-shader dense 4-bone LBS** 作为默认路径：`asset::Skin` 保存 jointWorld/inverseBind/matrices，ECS `SkinAssetHandle` 指向 AssetRegistry；skinned entity 展开为 per-instance draw，`u_skinMatrices[64]` 每 draw 上传。该路径覆盖 forward/unlit/prepass/GBuffer/shadow/MV；代价是逐实例 draw、无 deformed bounds、骨骼上限 64。`--skin-compute` 提供 opt-in 的 Dense1/2/4 compute deformation 路径，输出与 vertex LBS 逐字节一致；compute MotionVectors 复用上一帧 position-only 双缓冲，不再回退 vertex LBS。 | M7 实施决策 |
| D35 | 本机 `shadercDebug.exe` 生成的 shader 二进制 header version 与当前 bgfx runtime 不兼容，`bgfx::createShader` 失败；重编 skin VS 必须用 release `shaderc.exe`（本机为 `E:\Learn\hdrp-bgfx\build\...\RelWithDebInfo\shaderc.exe`），不要用 debug 版。 | M7 实施决策 |
| D36 | Vertex MotionVectors 的上一帧蒙皮使用 `asset::Skin::previousMatrices`；该 uniform 仅在 `HBG_SKIN_PREVIOUS` 的 `motion_vectors.vs` 中声明，避免给 forward/shadow VS 增加 64 个 mat4。动画更新方负责在改写 `matrices` 前保存上一帧 palette；空 palette 回退当前值，保证静态 bind pose 正确。Compute MotionVectors 使用 `MotionVectorsCompute`：stream 0 为当前 deformed position，stream 1 为上一帧 position-only 双缓冲（`TexCoord4`），`DrawItem` 记录上一帧 deformed offset；首个无效帧回退当前 position。 | M7 实施决策 |
| D37 | Compute deformation 的 source/deformed 使用 `StorageVertex`，skin matrix 使用 `Storage`，position-only 输出使用 `TexCoord4`/3-float `StorageVertex` 双缓冲；`MeshVertex` stride 为 26 floats，不能按 vec4 索引，因此 shader 使用 `BUFFER_RAW_*` + float index。矩阵 buffer 的 `Storage` count 必须按 16 floats/matrix 分配。compute dispatch 必须在 `buildDrawLists` 之后生成，否则 `DrawItem` 的 deformation offset 会被重建清空；默认 `m_skinComputeEnabled=false`，仅 smoke `--skin-compute` 启用。上一帧 offset 由 `EcsBatchDrawSource` 按 RenderWorld slot 维护；compute motion 用第二个 vertex stream 读 position buffer，避免依赖 vertex-stage raw SRV 绑定。 | M7 实施决策 |
| D38 | 对齐原 `SkinningDeformationSystem.cs:98-110` 的 kernel 选择：按顶点 `skinWeights` 的最大非零影响数选择 Dense1/2/4，同一 `ecs_deform_skin.cs.sc` 以 `SKIN_INFLUENCES=1/2/4` 编译三个 compute program；Dense1/2 在 CPU 将非零权重/关节压到前 N 槽，Dense4 保留原序。dense 选择以 `MeshVertex.skinWeights` 为准，保证 compute 与 vertex LBS 读取同一数据；sparse 5+ 使用可变 `Mesh::skinInfluences/skinInfluenceRanges`，并以 `skinInfluenceCount > 4` 选择 `EcsDeformSkinSparse`；`--skin-one-bone`/`--skin-four-bone`/`--skin-sparse` 用于 smoke 覆盖 Dense1/Dense4/Sparse。 | M7 实施决策 |
| D39 | GPU deformation buffer 容量对齐 EG `MeshBufferManager.cs:38-68` / `SkinningBufferManager.cs:21-49`：2048 chunk 滞回，`current <= required` 或 `current - required > 2048` 时重分配为 `((required / 2048) + 1) * 2048`，否则复用；只重分配当前 active 的 deformed/position 双缓冲，`activeIndex ^ 1` 的 previous position buffer 保留下一个 MotionVectors 帧读取；source buffer 也按 capacity 复用并上传当前 `required` 范围，避免每帧顶点数变化导致反复 destroy/create；source 按 mesh 共享（`DeformationLayout::sourceOffsetFor`，key 为 meshIndex+1），同 mesh 实例只保留一份 source。smoke `--skin-instances=N` 用于 1000 实例压力/基准。 | M7 实施决策 |
| D40 | Compute skinning dispatch 对齐 EG `SkinningDeformationSystem.cs:80-114`：原实现按 deformation batch 设置 `g_VertexCount`/`g_SkinMatricesStartIndex`/`g_InstanceCount`，每个 shared mesh batch 只 dispatch 一次；`SkinningComputeShader.compute` 的 grid-stride 用 `i / g_VertexCount` 取 instance、`i % g_VertexCount` 取 shared vertex。本实现将 source 按 mesh 共享，按相邻 DrawItem 分组：同 `meshIndex`/`sourceVertexOffset`/`deformedVertexCount`/`skinBoneCount`/`skinInfluenceCount`，且 deformed、skin-matrix range 连续时合并，shader 已有的 `u_deformParams.z`/instance 索引直接生效；1000 个同 mesh 实例从 1000 dispatch 降到 1，source 上传也从 6001 个顶点降到 7 个（含保留 index 0）。 | M7 实施决策 |
| D41 | M8 compute morph 对齐 EG `BlendShapeDeformationSystem.cs:11-105` 与 `BlendShapeComputeShader.compute`，但不增加独立 pass：`buildMorphData` 将每 mesh 的稀疏 target delta 压成 per-vertex `MorphRange` + 10-float delta（targetIndex/pos/normal/tangent），range/delta 按 source mesh 共享，每实例固定 8 个权重槽；`ecs_deform_skin.cs.sc` 在 LBS 后应用 morph，morph-only 用 identity skin，因此保持“先 skin 后 morph”的 EG 视觉顺序且复用同一 dispatch 分组。`BlendShapeWeights` 组件按实体覆盖 glTF 默认权重；权重为 0–1（不套用 Unity 的 0–100 缩放）。超过 8 target 的 glTF 导入告警并禁用 morph；morph 改变 position 时同步写 position-only 双缓冲，MotionVectors 不需要额外路径。 | M8 实施决策 |
| D42 | M9 lightmap 沿用 EG 的 per-instance `LightmapST/Index` 语义，但为避免占用已满的 forward sampler stage，新增独立的 `ForwardLightmapTextureInstanced`：`unity_LightmapST/Index` 作为 ECS 材质属性强制进入 `InstancePropertyTexture`（固定 texel 5/6），packed color/direction/shadowMask array 绑定 stage 12，属性纹理仍在 stage 15；FS 先从 `hbgEvaluateLightLoop` 减去 ambient diffuse，再加 `lightmap * baseColor * (1-metallic)`，保留环境 specular。direction 用 `direction.xyz - 0.5` 与 `direction.w` 做 HDRP `SampleDirectionalLightmap` 的 half-Lambert；shadowMask 用同一 `lmUV` 在 light loop 前采样，per-light `occlusionMaskChannel`（light-data texel 6.w，channel+1）构造 one-hot selector，按 HDRP ShadowMask 模式与动态阴影 `min`/`shadowDimmer` 合并。当前只支持 forward lit、UV1；alpha-clip/double-sided lightmap variant 和第二套 UV 生成延后。deferred 场景下 lightmap batch 由 `EcsBatchDrawSource` 改走 `ForwardOnly` pass，不在 GBuffer 中存储 lightmap。 | M9 实施决策 |
| D43 | M9 SH 探针对齐 `BuiltinMaterialPropertyUnity_SHCoefficients` 的 8 vec4 布局（7 SH + `ProbesOcclusion`），注册为 `unity_SHCoefficients` 并固定 texel 7–14；因 SH 超出 packed attribute，强制 batch 走 `InstancePropertyTexture`，mask bit 6。`ProbeSet` 支持 sidecar packed/raw 系数、四面体 barycentric 与最近探针回退；`custom/blend/ambient` 通过 tag + 可选 SH 组件表达，动态 blend 由 `updateBlendProbeEntities` 按 `LocalToWorld` 重算。Shader 在 `useAmbientSH` 时用实例 SH 替换 `hbgSampleSH9` 的 ambient diffuse，不乘 sky intensity，保留环境 specular；非 lightmap 的 forward texture shader 将 texel 14 `ProbesOcclusion` 写入 `SurfaceData.shadowMask`，由 per-light selector 应用到直接光；仅 forward lit。deferred 场景下 SH batch 走 `ForwardOnly` pass。 | M9 实施决策 |
| D44 | M9 deferred 属性路由：GBuffer 不增加 per-instance SH/lightmap 附件。`EcsBatchDrawSource` 对带 `unity_Lightmap*` 或 `unity_SHCoefficients` 的 opaque property batch 移除 `Forward`/`GBuffer`、添加 `ForwardOnly`，使 deferred 场景的这些 batch 在 deferred lighting 后按 forward shader 绘制；普通 batch 继续 GBuffer/deferred，全部 opaque 都是属性 batch 时 `m_gbufferDrawList` 为空、deferred 自动关闭。前提是属性只存在于 opaque lit material；这些 forward-only batch 不参与 SSAO/SSR/decal，alpha-clip/double-sided lightmap 和真正 GBuffer SH/lightmap 存储仍未实现。 | M9 实施决策 |
| D45 | M9 lightmap aux 采用单 Texture2DArray packed 布局，而不是像 EG `LightMaps` 那样使用三个独立 `Texture2DArray`：每层顺序为 color、direction、shadowMask，`u_pass_lightmapParams.x` 为 stride（1/2/3），`y/z` 为 direction/shadowMask 存在位。这样只占 stage 12，不覆盖 stage 13 的 area-shadow depth、14 的 reflection probe array 或 15 的 cookie/instance-property；sidecar 中 aux 文件必须全有或全无。混合 RGBA8/RGBA32F 时渲染器统一转换到目标格式。shadowMask 在 light loop 前按同一 UV 采样；per-light `occlusionMaskChannel` 以 channel+1 存入 light-data texel 6.w（0=none），shader 构造 one-hot selector，避免额外 stage/texel。只实现 HDRP ShadowMask 模式（动态阴影取 `min`），Distance ShadowMask 模式留到后续。 | M9 实施决策 |
| D46 | M10 Hi-Z 遮挡使用独立的 max-depth pyramid，不复用现有 `forward.depthPyramid`：后者为 SSR/SSAO 构建 **min** depth，无法证明 AABB 完全被遮挡；遮挡测试需要覆盖区域的最远 surface。首批 `ecs_occlusion::HiZBuffer` 在 CPU 上构建 max chain，mip 尺寸向上取整以避免奇数宽高丢边，透视 AABB 按近平面裁剪后投影，从 mip0 选择第一个矩形映射不超过 2x2 texel 的 mip（最细安全级别），并用 `nearestDepth > maxDepth + bias` 做保守判定；GPU 数据链与 ECS 可见性合并见 D47。 | M10 实施决策 |
| D47 | M10 GPU 数据链采用“低分辨率 max reduction + 异步回读”，而不是在 GPU 上维护完整 Hi-Z 并做 compute 遮挡：`depth_pyramid_max.fs.sc` 每次对 source depth 的 8x8 block 取最大 depth（720p 输出 160x90），`ForwardRenderer::addHiZPasses` 在 opaque 绘制后执行；bgfx 禁止 `BGFX_TEXTURE_READ_BACK` 纹理同时作为 render target，因此 max map 先写入 transient RG32F，再 blit 到独立 readback 纹理。CPU 在下一帧 `pollHiZReadback` 后构建 max chain 并在 `EcsBatchDrawSource::prepare` 测试实例；有至少一帧延迟，快速相机运动可能产生误挡，故 `setEcsOcclusionEnabled` 默认关闭，smoke 用 `--hi-z` 启用。readback 在途时跳过新的 max pass，避免覆盖 pending 数据；有 Hi-Z 时 opaque batch 强制逐实例 compaction（包括 batch 完全在视锥内的情形）。 | M10 实施决策 |
| D48 | Hi-Z 调试视图不能直接采样 `BGFX_TEXTURE_READ_BACK` 纹理（bgfx 将其视为 CPU-only），因此 max pass 的 transient 结果同时 blit 到可采样的 `ecs.hiZDebug`；调试模式复用 `debug_depth.fs.sc` 并以点采样显示线性化深度。当前只显示 GPU 8x8 max map（低分辨率），CPU mip chain 未上传为可切换 mip，避免为调试复制整条 CPU Hi-Z。 | M10 实施决策 |
| D49 | M10 picking 采用简单 slot-ID pass：`EcsBatchDrawSource` 输出 `EcsPickInstance`（slot/mesh/world/index range），`Picking` 以非 jitter `ViewState::nonJitteredViewProj` 和主 depth `LEQUAL` 绘制到全分辨率 `RGBA8`，ID 编码为 `slot+1` 的 24-bit RGB（0=空）。copy pass 只 blit 点击像素到 1x1 `BGFX_TEXTURE_READ_BACK`，异步回读后下一帧返回 `PickResult`；框选复用同一 ID target，把选区 blit 到 N×M readback 后去重排序。这样避免全屏 readback，但当前仍为逐实例 draw，未按 mesh 合并 instancing。参考 EG `BatchCullingViewType.Picking`/HDRP `BRGPicking.shader` 的 `unity_SelectionID` 语义；2026-11-23 已补 slot 级与 ECS entity index 级 include/exclude（空 include 全拒绝）、compute/CPU deformation 的 deformed vertex picking 以及框选；alpha-clip 和默认 vertex-LBS 的蒙皮拾取仍有明示限制。 | M10 实施决策 |
| D50 | M10 选中轮廓使用 `SelectionOutline` wireframe pass 直接写入场景 color，而不是 stencil 扩张或法线外扩：复用 mesh wireframe index buffer、非 jitter picking VP 和深度测试，`PT_LINES` + alpha blend；优点是无需额外全屏 target/stencil，缺点是显示三角剖分线；compute/CPU deformation 使用 deformed vertex buffer，默认 vertex-LBS 仍按 bind pose。`GpuMesh` 为每个 submesh 生成独立 wireframe index range，选中轮廓只画 `EcsPickInstance.subMeshIndex` 的索引。调试视图下不保证可见。参考 `$HBG` wireframe pass 与 HDRP SelectionOutline 的第一年简化语义。 | M10 实施决策 |
| D51 | M11 冻结静态对齐 EG 的 scene-optimization 语义但按本项目的 SoA 管线简化：`freezeStaticRenderScene` 只标记 `StaticTag + LocalToWorld + MaterialMeshInfo` 的实体，补建初始 bounds，并强制 `MotionVectorGenerationMode::Camera`；`freezeStaticLODObjects` 移除静态实体的 `MeshLODComponent`/`MeshLODGroupComponent`/`LODGroupWorldReferencePoint`；`importInstanceGroup` 对 `group.isStatic` 同样在导入时强制 Camera。bounds/LOD/motion 系统同时排除 `FrozenRenderSceneTag` 与已有 `DontUpdate*` tag，`RenderEntityFlag::Frozen` 让逐实例 draw source 清除 MotionVectors。冻结后不再接受系统级 transform/bounds/LOD 更新；如运行时才冻结，需要重新 `extractAll` 刷新 `RenderWorld`。 | M11 实施决策 |
| D52 | M11 材质覆盖编辑采用“JSON 数据 + DebugUI 面板 + DirtyTracker 增量迁移”：`saveMaterialOverrides` 提供文件导出；`--stats-ui --material-editor` 面板编辑内建五属性并调用现有 `applyMaterialOverride`/`clearMaterialOverrideProperties`；应用后显式把实体 slot 标记为 `Property | Structural`，走 `extractDirty` + `EcsBatchBuilder::update`，由 batch key/layout 变化迁移 GraphicsArchetype/batch 并上传 instance property，随后 `EcsBatchDrawSource::rebuild`。不调用全量 `rebuild`，避免释放/重建所有 GPU batch；smoke 每帧执行 `BatchTable::endFrame/collectGarbage` 回收迁移后的空 batch。`--material-overrides-runtime` 用于跳过导入期应用、在首次 extraction 后验证同一路径。与 EG 一致，不克隆或替换 base material，不自动生成 shader 变体；当前 variant 仍由 base material 状态决定，面板不做 ShaderGraph/custom shader 编辑。 | M11 实施决策 |
| D53 | M11 多视图剔除采用“共享提取数据、每 view 独立可见位图”：`cullViews` 对同一份 `RenderWorld`/`BatchTable` 依次构建主相机、4 个方向光 cascade、point/spot face 与 probe cube face 的 `CullingView`，只用一个 `CullingPipeline`，因此 LOD 状态在首个 view 计算后复用；每个 view 结果写入独立 `ViewVisibility`，可直接生成各自 DrawCommand。对应 EG 的 `CullingSplits`/`BatchCullingContext` 与 HBG `shadow_cull.cs.sc` 的 source instance buffer 复用。当前渲染侧主视图仍为单相机，shadow 仍由现有每 request pass 绘制，probe 只做 IBL 采样；`--multi-view` 是 culling/可见列表验证路径，不新增 cubemap 渲染。 | M11 实施决策 |
| D54 | T2-04 CPU skinning fallback 复用 GPU 的 dense1/2/4 语义：`skinMeshCpu` 按权重和归一化并应用 morph，写完整 `MeshVertex` 与 position-only；CPU 模式 deformed/position buffer 用 `BGFX_BUFFER_NONE` 允许 `updateBuffer`，`ForwardRenderer` 跳过 compute 但仍绑定 CPU deformed buffer。D3D11/Vulkan 截图与 GPU 路径逐字节一致（skin `8B0C…`、skin+morph `8BF8…`）；代价是每帧 CPU 顶点开销，仅作强制 fallback，默认仍走 GPU/vertex LBS。variable sparse（含 >8）已接。 | T2 实施决策 |
| D55 | T2-04 Phase 2/4 对齐 EG `SkinWeights.Unlimited` 的 sparse 路径：`asset::BoneWeight` 保留前 8 作为兼容数据，glTF 将 `JOINTS_0..N/WEIGHTS_0..N` 写入可变 `Mesh::skinInfluences/skinInfluenceRanges`；`buildSparseSkinData` 为每顶点生成 `(first,last)` range 和 `(float weight, float joint)` 对，`DeformationLayout::allocateSparse` 按 source mesh 共享 range/influence buffer。`ecs_deform_skin.cs.sc` 以 `SKIN_SPARSE=1` 编译 `EcsDeformSkinSparse`，不新增 dense8 kernel；1–4 influence 仍走 Dense1/2/4。CPU fallback 与 GPU 对 8/12 influence 做同样的权重和归一化与 morph 顺序，D3D11/Vulkan 稀疏截图同 hash `628C0D…`/`681119…`。当前 variable sparse 支持任意数量（含 >8），默认 vertex-LBS 仍只读前 4；变形后 bounds 已由 D56 的可选 CPU 重算覆盖。 | T2 实施决策 |
| D56 | T2-07 不改变 EG 的默认静态 bounds 语义：EG `SkinnedMeshRendererBaking.cs:69` 使用 `authoring.localBounds`，`RenderBoundsUpdateSystem.cs:134-158` 仅做 local→world 变换，`mesh_deformations.md:64-66` 明确不随 deformation 更新。本项目提供可选 CPU 精确重算：`DeformationFrame::push(..., computeBounds=true)` 用 `skinMeshCpu` 的最终 position（含 LBS/morph）扫描每实例 AABB，`EcsBatchDrawSource::setDeformedBoundsEnabled` 写 DrawItem local/world bounds；`ForwardRenderer` 把 deformation 更新提前到 draw-list 构建之前。启用时禁用 batch command path，默认关闭保持 0 diff；只更新渲染 culling bounds，不回写 `WorldRenderBounds`，GPU bounds readback 未做。 | T2 实施决策 |
| D57 | T2-04 Phase 4 将“任意 influence”从固定 8 扩展为 variable sparse：`asset::Mesh` 的 `skinInfluences`/`skinInfluenceRanges` 由 `ecs_deform::loadInfluences` 统一读取，`maxSkinInfluences` 与 `DeformationLayout::allocate` 不再 cap 到 8；GPU sparse kernel 已按 range 遍历，无需新 shader 变体。smoke `--skin-sparse-12` 验证 12 influence 的 D3D11 GPU/CPU/Vulkan 同 hash。 | T2 实施决策 |
| D58 | T2-01 Phase 2b 不为“多纹理”而多纹理，而是对齐 EG `MaxBytesPerBatch` 的“每 batch 连续预算”语义：`InstancePropertyLayout` 单 layout 上限 16MiB / 1,048,576 自定义 vec4，`InstancePropertyTexture` 使用单张 `2048x16384` RGBA32F 页（512MiB），`maxCapacityFor`/`maxEntitiesForBatch` 按 `2048*16384/texels` 收紧 batch capacity（最大 layout 为 31）。EG raw buffer 每 batch 为 16MiB，本项目单页阈值更高，因此 16MiB layout 无需拆页；超过 16MiB layout 或 512MiB 页、或单属性超过 uint16 `gpuSize` 时拒绝并打印原因。`byteOffset`/`byteSize`/`vec4Count`/texel 索引改为 32-bit，shader 仍用现有 2048 宽/动态 texels，无新变体。 | T2 实施决策 |
| D59 | T2-03 Phase 5 框选沿用 Picking ID target：`requestBoxPick` 把归一化矩形转成像素区域，copy pass blit 到 N×M `BGFX_TEXTURE_READ_BACK`，`bgfx::read` 后对非零 24-bit slot ID 去重排序，`PickResult.slots` 返回可见 slot 集合，`slot` 为排序后的首个用于 Inspector/轮廓；框选走同一 `EcsPickInstance` include/exclude 路径，不引入 CPU bounds 近似。逐 submesh 由 `EcsRenderSceneBridge::ensureMeshView` 的 `(mesh, material, submesh)` 单 submesh view 保证 picking index range；`GpuMesh` 额外生成 per-submesh wireframe ranges，SelectionOutline 使用 `EcsPickInstance.subMeshIndex` 只画选中 submesh。限制是 alpha-clip 像素未裁剪、ID instancing 未合并、层级 include/exclude 未传播。 | T2 实施决策 |

## 2. 风险登记

### 高风险

| 风险 | 触发信号 | 影响 | 缓解 |
|---|---|---|---|
| M2 的持久实例 buffer/上传路径不达 60fps | Gate A 失败 | 整个 12 个月计划失效 | 先做 spike；优先 CPU 可见压缩；准备模式 B（compute compaction/indirect） |
| 逐实例属性 shader 面太大 | M5 延期 | 全 pass 返工 | 先固定 128B 布局 + 生成 offset；只改必要 pass；纹理 fallback 保底 |
| 1M CPU 剔除超预算 | Gate B 失败 | 帧率不达标 | 两级剔除、chunk/batch AABB、SIMD、并行；LOD grace 缓存 |
| 变形（skinning/blendshape）工作量被低估 | M7/M8 延期 | T1 不完整 | dense 1/2/4 + variable sparse（含 >8）已接；BlendShape 限 8 target；变形 bounds 可选 CPU 重算已接 |
| 单人 12 个月覆盖全 T1 不现实 | 任何月份 >1.5 倍延期 | 质量下降/延期 | 明确简化项；Gate 优先级；必要时把 M10/M11 部分功能推后 |
| DXBC `forward.fs -O 3` 单变体约 8 分钟，全量构建会阻塞开发 | `hbg_shaders` 构建超时/占用 CPU | 每次 C++ 构建被拖慢数十分钟 | M0 使用预生成 shader + `HBG_BUILD_SHADERS=OFF`；只改 shader 时按需重编译；M11.0 优化 shader 工具 |

### 中风险

| 风险 | 缓解 |
|---|---|
| bgfx 图形阶段无 storage buffer，属性只能 attribute/纹理 | 已写入设计；当前五属性已走 16B packed 实例 attribute；GBuffer/deferred、prepass/shadow alpha clip 与 NormalMap/MaskMap/DoubleSided property variant 已接入；9–1,048,576 vec4 纹理 fallback 已接入（T2-01 Phase 1/2a/2b，2026-11-22/23），但 forward fallback 仅 variant 0 且不支持 cookie |
| 6MiB transient 限制 | 持久 buffer；禁止每帧 transient 打包 1M |
| 旧 DrawList 架构每 pass 复制 | M3/M4 改为共享可见列表；禁止每 pass DrawItem |
| 材质绑定 draw 数过多 | 按材质分批；材质数据 buffer/图集（M6+） |
| 透明排序成本 | 第一年逐 item；透明数量控制；后续 batch 内排序/上传 |
| hdrp-bgfx 工作区有未提交改动 | M0 记录 diff；fork 固定基线；回归 |
| enkiTS/taskflow 引入复杂度 | 先用简单线程池/`std::for_each`；M4 再换 |
| 1M 实体 entt 内存/创建时间 | 批量创建、预分配、sidecar 二进制、避免逐实体结构变更 |
| 截图回归跨 GPU 差异 | 阈值/PSNR；双后端分别基线；关键功能用像素/单元测试 |
| CPU staging + `bgfx::update` 多一次拷贝 | 统计每帧上传字节/区间；M3/M5 视瓶颈切 compute 上传 |

### 低风险

| 风险 | 缓解 |
|---|---|
| bgfx 间接绘制在某些驱动不可用 | 回退模式 A（CPU 可见压缩 + 普通实例化） |
| glTF skin/morph 解析问题 | 先用最小测试 glTF；cgltf 版本固定 |
| Lightmap/SH 与 hdrp-bgfx 环境项重复 | 明确优先级/开关；截图对比 |
| DebugUI Inspector 拖慢主线程 | 仅选中时更新；采样/节流 |

## 3. 第一年简化（再次确认）

1. 遮挡：Hi-Z，不做 EG 软件光栅化精确行为。
2. 蒙皮：dense 1/2/4 + variable sparse（含 >8）；默认 vertex-LBS 只读前 4。
3. BlendShape：≤8 target；超出限制/报错。
4. Lightmap：预烘焙 color + direction + shadowMask；shadowMask 按 per-light selector 参与直接光；不做 Distance ShadowMask；不烘焙。
5. SH：per-instance + ambient/blend；custom 网格插值简化；不做 APV/Probe Volume。
6. 编辑器：DebugUI Inspector + JSON；不做 Unity Editor。
7. 拾取：单选/框选 + 简单轮廓；include/exclude 第二年。
8. 属性：128B attribute + 纹理 fallback；超大自定义属性集第二年。
9. 材质：按 batch 绑定；不做 bindless。
10. 资产：sidecar 二进制实例；glTF 扩展作为补充。

## 4. 已知限制（必须写进最终 README）

- 不支持 Unity Shader/HDRP 资产直接复用；需要移植/重写 shader。
- 不支持 Unity Editor/SubScene/Baker/Companion 组件。
- 变形后 bounds 默认不自动更新（与 EG 一致）；T2-07 提供可选 CPU 精确重算。
- 透明大规模实例性能不保证。
- Lightmap 首版仅 forward lit；color/direction/shadowMask 已接入，shadowMask 只支持 HDRP ShadowMask 模式，Distance ShadowMask 未实现；deferred 场景走 `ForwardOnly` fallback（GBuffer 不存储 lightmap），alpha-clip/double-sided lightmap 变体未支持。
- SH 探针首版仅 forward lit；deferred 场景 SH batch 走 `ForwardOnly` fallback，其余物体仍 deferred/全局 ambient；custom/blend/ambient 可用，`ProbesOcclusion` 已存储/插值并应用到非 lightmap 的 forward 直接光。
- 1M 是总实体；同屏可见目标 100k 级；可见 1M 不保证 60fps。
- 仅 Windows D3D11/Vulkan。

## 5. 开放问题（有默认值，不阻塞）

| 问题 | 默认 |
|---|---|
| 线程库选 enkiTS 还是 taskflow | enkiTS（轻量） |
| 1M 实例 sidecar 用 `.ecsinst` 还是扩展 `.hdrp.json` | 独立 `.ecsinst` + `.ecs.json` 引用 |
| LOD fade 是否需要 | 第一年做基础 fade；完整 cross-fade 第二年 |
| 透明是否第一年实例化 | 是；逐 item 排序 + 单实例持久 range；大规模透明后置 |
| 是否支持 glTF `EXT_mesh_gpu_instancing` | 可选；sidecar 优先 |
| 是否支持多相机 | 第一年主相机 + 阴影；多相机第二年 |

## 6. 变更流程

1. 任何范围/架构变化先改本文档 + `00-scope.md`。
2. 影响 Gate 的变化必须明确“延期/降级/新增时间”。
3. 实现与文档不一致时，以文档为准；先改文档再改代码。
4. 不允许静默改变数据布局/性能目标；必须记录到 `docs/`。
