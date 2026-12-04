# 09 遮挡、拾取、Lightmap 与探针

## 1. Hi-Z 遮挡剔除（第一年）

### 1.1 选择理由

Entities Graphics 的遮挡是 CPU Burst 软件光栅化（`$EG/Unity.Entities.Graphics/Occlusion/UnityOcclusion.cs:21-481`、`Masked/RasterizeJob.cs`）。移植它需要：

- 三角形裁剪、分箱、软件光栅化、Tile/深度缓冲、测试 job；
- 约 1500+ 行 intrinsics 代码；
- 与 ECS chunk 可见位图耦合。

hdrp-bgfx 已经有 depth pyramid（`ForwardRenderer::addDepthPyramidPasses`，`$HBG/src/render/passes/forward_renderer.cpp`），因此第一年选择 **Hi-Z（hierarchical Z）遮挡**：

- GPU 对上一帧 depth 做低分辨率 max reduction 并异步回读；
- CPU 用 max-depth mip chain 对 batch/实例 AABB 做保守测试；
- 过滤结果直接进入 `EcsBatchDrawSource` 的可见实例压缩与 DrawCommand 构建；
- 功能近似 EG，不追求 occluder 网格裁剪的精确行为。

### 1.2 数据流

```text
当前帧 opaque 绘制完成后的 depth
  -> GPU 8x8 max reduction（160x90 @720p）
  -> blit 到 BGFX_TEXTURE_READ_BACK 纹理
  -> bgfx::read 异步回读（下一帧 polling）
  -> CPU HiZBuffer 构建 max-depth mip chain
  -> EcsBatchDrawSource::prepare：
       for each opaque batch:
         视锥剔除
         对每个存活实例 AABB 做 Hi-Z 保守测试
         被遮挡实例从 compactedSourceIndices 移除
  -> DrawCommand / indirect args 构建
```

- 由于 `prepare` 发生在渲染前，只能使用上一帧 depth；这是至少一帧延迟的近似，不用于透明。
- 现有 `forward.depthPyramid` 是 SSR/SSAO 用的 **min** pyramid，不能复用为遮挡 max pyramid。

### 1.3 保守测试

- 对 AABB 的 8 个角投影到屏幕，取屏幕包围矩形；
- 从 mip0 开始选择第一个使矩形覆盖不超过 2x2 texel 的 mip（最细安全级别），并采样矩形覆盖的所有 texel；
- 取覆盖区域 depth 的 **最大值**（最远表面）做保守比较；
- 若 AABB 最近深度 > Hi-Z 最大深度 + bias（被完全遮挡），标记不可见；
- 否则可见（保守：宁可多画，不可漏画）。
- 透视 AABB 先按 `w >= nearPlane` 裁剪 12 条棱边；`homogeneousDepth` 平台把 NDC z 从 [-1,1] 映射到 depth 纹理的 [0,1]；`originBottomLeft` 平台翻转屏幕 Y 映射。
- 参考 EG `Masked/ComputeBoundsJob.cs` 的 near-plane 裁剪/屏幕包围盒语义与 `Masked/TestJob.cs` 的保守矩形测试；实现按 Hi-Z 标准做法。

### 1.4 组件

```cpp
struct OccluderTag {};       // 参与写入 Hi-Z 的网格（第一年可选）
struct OccludeeTag {};       // 参与遮挡测试
struct OcclusionTest { ... };
struct ChunkOcclusionTest { ... }; // 可选
```

参考 `$EG/Unity.Entities.Graphics/Occlusion/Masked/Dots/OcclusionTest.cs:8-23`、`OccluderMesh.cs:11-434`、`OccluderBaking.cs:14-130`、`OccludeeBaking.cs:12-142`。

当前实现未新增这些 ECS 组件：所有 opaque 绘制结果都写入 depth，所有 opaque 实例都参与 Hi-Z 测试；透明、蒙皮/morph per-instance 路径不参与。

### 1.5 第一年限制

- 只对不透明 batch 做遮挡；透明不做。
- 使用上一帧 depth，存在至少一帧延迟；快速相机运动时可能误挡，当前默认关闭，smoke 用 `--hi-z` 显式启用。
- GPU 只回读 8x8 block 的最大 depth（720p 为 160x90），CPU 在此之上构建 mip chain；block 内细节被保守合并为最远深度。
- 有遮挡数据时，opaque batch 必须走逐实例 compaction（包括 batch AABB 完全在视锥内的情形），会增加 CPU 遍历与可能的 GPU compaction。
- 没有 occluder 网格裁剪细节；不实现 `OccluderTag`/`OccludeeTag` 的网格级裁剪。
- 已知限制写入 `14-risks-decisions.md`。

### 1.6 调试

- Debug 视图：遮挡可见/被遮挡、Hi-Z mip、AABB 投影。
- 统计：测试数、被遮挡数、耗时。
- 当前已实现 Hi-Z max map 全屏视图与 DebugUI tested/occluded/readback 状态；逐实例遮挡着色、AABB 投影、CPU mip 选择仍待做。

### 1.7 当前实现（2026-11-21）

- `src/ecs_occlusion/hi_z.*` 提供 CPU 版 `HiZBuffer`：从 0=near、1=far 的 depth 构建 max-depth mip chain；mip 尺寸向上取整，保证奇数宽高/边角像素不被丢弃。
- `projectBounds` 支持透视/正交；透视时按 `w >= nearPlane` 裁剪 12 条 AABB 棱边，再取屏幕矩形与最近 NDC depth；跨近平面或退化/背后的 AABB 保守返回可见；`homogeneousDepth` 时先把 NDC z 映射到 [0,1]，`originBottomLeft` 时翻转 Y 到纹理行。
- `test` 从 mip0 开始选择第一个使屏幕矩形覆盖不超过 2x2 texel 的 mip（最细安全级别），采样至多 2x2 texel 并取最大 depth；仅当 AABB 最近 depth > 最大 depth + `depthBias` 时返回 `Occluded`，因此不会因 mip 或投影误差漏画。
- GPU 路径新增 `renderer/shaders/passes/depth_pyramid_max.fs.sc`：对 source depth 的 8x8 block 取最大 depth；`ForwardRenderer::addHiZPasses` 在 opaque 绘制后执行，生成低分辨率 max map，再 blit 到 `BGFX_TEXTURE_READ_BACK` 纹理。bgfx 不允许 READ_BACK 纹理同时作为 render target，因此必须使用独立的 blit 目标。
- `bgfx::read` 异步回读为 `RG32F`（或 fallback `RGBA32F`），下一帧 `pollHiZReadback` 提取 R 通道并构造 CPU `HiZBuffer`；readback 未完成时会跳过新的 max pass，避免覆盖在途数据。
- `EcsBatchDrawSource::setOcclusionData` 接收低分辨率 max map 与上一帧 view/projection；`prepare` 对有遮挡数据的 opaque batch 强制逐实例 compaction，在视锥测试后再做 Hi-Z 测试，被遮挡实例不进入 `compactedSourceIndices`、DrawCommand 或 indirect args。透明、蒙皮/morph per-instance 路径不受影响。
- `ForwardRenderer` 通过 `setEcsOcclusionEnabled` opt-in；smoke 提供 `--hi-z` 与用于验证的 `--hi-z-scene`（大遮挡体 + 后方立方体）。诊断字段包括 `ecs_hiz_active`、`pending`、`size`、`tested`、`occluded`。
- 调试视图新增 `DebugDisplayMode::HiZ`（显示 “Hi-Z Max Depth”）：将 GPU max map 额外 blit 到可采样的 `ecs.hiZDebug` 纹理（READ_BACK 纹理是 CPU-only，不能采样），复用 `debug_depth.fs.sc` 做线性深度 remap；支持 `--debug-view=hi-z`、`--hi-z-view`，DebugUI 增加 “Hi-Z occlusion” 开关与 tested/occluded/readback 状态。当前只显示 GPU max map，尚未把 CPU mip chain 上传为可切换 mip。参考 HDRP `FullScreenDebugMode.DepthPyramid`、`DebugFullScreen.shader` 的 depth remap 语义。
- 参考：`$EG/Unity.Entities.Graphics/Occlusion/Masked/ComputeBoundsJob.cs`、`Masked/TestJob.cs`；`$HBG/src/render/passes/forward_renderer.cpp:4073-4132`、`shaders/passes/depth_pyramid_downsample.fs.sc`。

## 2. 拾取与选中

### 2.1 Entity ID pass

- 新增 `Picking` PassId（`$HBG/src/shader/shader_key.h`）。
- 渲染可见实例到 `R32_UINT`/`RGBA8` 目标，输出实体 ID（或 batch/slot 编码）。
- 鼠标/射线拾取：读取像素 → entity → DebugUI Inspector。
- 参考 EG 的 picking 语义（`EntitiesGraphicsSystem.cs:1343-1392`、`BatchCullingViewType.Picking/SelectionOutline`）。

### 2.2 选中轮廓

- 第二遍绘制选中实体，使用 stencil/描边 shader；
- 第一年可以简单用高亮颜色/线框，不追求 HDRP SelectionOutline 的完整效果。
- 参考 hdrp-bgfx 现有 wireframe pass（`$HBG/src/render/passes/forward_renderer.cpp:5564-5603`）。

### 2.3 Include/Exclude

- 第一年只做单选/框选；include/exclude 列表第二年。当前已接 slot 级 include/exclude（T2-03 Phase 1）。
- 参考 EG `IncludeExcludeListFilter` 的语义（`EntitiesGraphicsSystem.cs:1343-1392`）：include 启用时先要求命中，exclude 启用时命中即拒绝；`EntityPassesFilter` 本身对空 include 视为“启用但全部拒绝”，但 wrapper 对 Picking 把空列表改成未启用、对 SelectionOutline 保留为空启用（`:1359-1373`）。本项目 Phase 8 按 picking/selection outline 两种路径区分；slot 过滤 key 仍为 `RenderWorld` slot。

### 2.4 Inspector

- DebugUI 面板显示选中实体的组件：LocalToWorld、MaterialMeshInfo、filter、LOD、batch、slot、属性。
- 允许编辑：位置/旋转/缩放、材质属性（通过 JSON/直接组件）、filter。
- 不做 Unity 式 Editor/Inspector。

### 2.5 当前实现（2026-11-22）

- `EcsBatchDrawSource::collectPickInstances` / `fillPickInstance` 从 `RenderWorld` 生成 `EcsPickInstance`（slot、mesh、index range、world、skinned/transparent、deformed vertex range）；跳过 `RenderEntityFlag::Disabled` 与 `BatchShadowMode::ShadowsOnly`，ID 使用 `slot + 1`。参考 EG 的 picking 过滤语义（`EntitiesGraphicsSystem.cs:1343-1392`）。2026-11-23 已接 slot 级 include/exclude：`setPickIncludeSlots`/`setPickExcludeSlots`/`clearPickFilters`，空 slot include 启用时全部拒绝；entity include 的空列表按 Phase 8 区分 `collectPickInstances`（Picking，不过滤）与 `fillPickInstance`（SelectionOutline，全部拒绝）。
- 2026-11-23 Phase 4 增加 entity index include/exclude：`setPickIncludeEntities`/`setPickExcludeEntities` 用 `entt::to_entity`（只取 ECS index，不含 version）对齐 EG `IncludeExcludeListFilter::EntityPassesFilter`（`EntitiesGraphicsCulling.cs:592-608`）；`EntityPassesFilter` 对空 include 全部拒绝，但 EG wrapper 的 Picking/SelectionOutline 差异由 Phase 8 补：Picking 空 include 不过滤、SelectionOutline 空 include 全部拒绝；空 exclude 两者均不过滤，和 slot filter 取交集。smoke 参数为 `--pick-include-entity=ID` / `--pick-exclude-entity=ID`。
- 2026-11-23 Phase 5 增加框选：`ForwardRenderer::requestBoxPick(x0,y0,x1,y1)` 复用 Picking ID target，将归一化选区转换为像素矩形并 blit 到 N×M `BGFX_TEXTURE_READ_BACK`，下一帧异步回读所有像素，对非零 24-bit slot ID 去重排序后写入 `PickResult{box=true, slot=首个 slot, slots}`；框选仍走 `EcsPickInstance` 的 slot/entity include/exclude 过滤，空选区返回空列表。smoke 参数为 `--pick-box=x0,y0,x1,y1`。
- `Picking` PassId 在 opaque/transparent/decal 之后、postprocess 之前执行：绑定主 depth texture 做 `LEQUAL` 深度测试，颜色目标为全分辨率 `RGBA8`，每实例输出 24-bit slot ID（RGB 三字节，0 = 空）；使用 `ViewState::nonJitteredViewProj`，避免 TAA jitter 使鼠标坐标偏移。默认走逐实例 fallback；启用 `--pick-instancing` 后静态/非 deformed 实例按 mesh/index range/material 合并为 instanced ID pass，compute/CPU deformation 激活时仍绑定 deformed vertex buffer 逐实例绘制，默认 vertex-LBS 仍按 bind pose。
- 2026-11-24 Phase 6 alpha-clip picking：`EcsPickInstance` 增加 `materialIndex`、`alphaClip`、有效 `baseColorFactor`/`alphaCutoff`；`EcsBatchDrawSource` 从 scene material 取默认值，并通过 `EcsBatchBuilder::readPickInstanceProperties` 读取该 slot 的 `_BaseColor`/`_AlphaCutoff` 覆盖（含 packed / instance-property-texture 两条路径）。`renderPickingPass` 对 `AlphaMode::Mask` 实例改用 `PickingAlphaClip` program：采样 `s_baseColorMap.a * baseColorFactor.a`，按有效 cutoff `discard`，再写 24-bit ID。语义对齐 HDRP `Lit.shader:354-390` 的 `ScenePickingPass`（复用 depth-only、`LitData.hlsl:238-247` 的 alpha test、`ShaderPassDepthOnly.hlsl:113-114` 输出 selection ID）；base texture alpha 和 per-instance cutoff 都影响点选/框选。
- 2026-11-25 Phase 7 GPU ID instancing：`ForwardRenderer::setPickInstancingEnabled(true)`（smoke `--pick-instancing`）把可见的静态/非 deformed 实例按 `(meshIndex,indexOffset,indexCount,alphaClip?materialIndex:UINT32_MAX)` 分组，实例数据为 world 4×vec4 + `(idR,idG,idB,alphaThreshold)`；`PickingInstanced`/`PickingAlphaClipInstanced` 一次 draw 输出多个 ID，alpha 变体按 `texture.a < alphaThreshold` 裁剪（等价于 `texture.a * baseColor.a < cutoff`）。逐实例 deformed range 或缺失 alpha texture/instanced program 时自动回退；`pick_draws` 记录 instanced/fallback 数量。
- 2026-11-25 Phase 8 空 include view 语义：`EcsBatchDrawSource::buildPickInstance` 增加 `PickFilterMode`；`collectPickInstances` 走 `Picking`，空 entity include 视为未启用（不过滤）；`fillPickInstance` 走 `SelectionOutline`，空 entity include 保持启用（全部拒绝）。对齐 EG `GetPickingIncludeExcludeListFilterForCurrentCullingCallback` 的 `:1360-1373` 分支与 `IncludeExcludeListFilter` 的 `:547-549/592-607`。单测同时断言 `collect` 返回全部、`fill` 返回 false；smoke `--pick-include-entity=empty`，CI `picking-empty-include-d3d11`/`outline-empty-include-d3d11` 分别验证 picking 仍命中、SelectionOutline 无轮廓。
- `ForwardRenderer::requestPick(normalizedX, normalizedY)` / `requestBoxPick(...)` 记录点击/框选，本帧通过 `addPickingPass` 绘制 ID；copy pass 把目标像素或选区 blit 到 1x1 或 N×M `BGFX_TEXTURE_READ_BACK`，`bgfx::read` 异步回读，下一帧 `pollPickReadback` 解码为 `PickResult{slot|slots}`。readback 在途时新请求进入队列，避免覆盖。
- 选中轮廓使用独立 `SelectionOutline` PassId：复用 mesh wireframe index buffer 与 `u_pickViewProj`/`u_pickModel`，以 `BGFX_STATE_PT_LINES` 和 alpha blend 直接写入场景 color；深度测试防止被前物体遮挡。`GpuMesh` 按 submesh 生成 wireframe index range，轮廓只画 `EcsPickInstance.subMeshIndex` 对应的索引，不再对所有 submesh 重复画整网格线。第一版仍是 wireframe 高亮，不是 stencil 扩张/法线外扩描边；compute/CPU deformation 激活时绑定 deformed vertex buffer，默认 vertex-LBS 仍按 bind pose。
- smoke 提供 `--pick=x,y`（归一化坐标）、`--select=slot` 与鼠标左键点击；`describeEntity` 生成 DebugUI “Entity Inspector” 独立窗口，显示 slot/entity、LocalToWorld position、WorldRenderBounds、MaterialMeshInfo、RenderFilterSettings、LOD、skin 和 static/per-instance-culling/depth-sorted/disabled tag。当前 Inspector 只读，不做属性编辑。
- 参考：EG `EntitiesGraphicsSystem.cs:878-884/1009-1013/1343-1392`、`DrawCommandGeneration.cs` 的 picking view；HDRP `Lit.shader:354-390`/`LitData.hlsl:238-247`/`ShaderPassDepthOnly.hlsl:113-114` 的 ScenePickingPass + alpha test；`BRGPicking.shader`（无 ScenePickingPass shader 的 fallback，`unity_SelectionID` 输出）与 `PickingSpaceTransforms.hlsl`（picking 使用自定义 VP/非 jitter 矩阵）。
- 限制：alpha-clip 路径覆盖 `_BaseColorMap.a * _BaseColor.a` 与 `_AlphaCutoff`，并支持 HDRP `_AlphaRemapMin/Max`（picking/outline CPU 预映射阈值；forward/unlit/prepass/GBuffer/shadow 通过 MaterialSystem 编码进现有 uniform，ECS 实例 `_BaseColor`/`_AlphaCutoff` 覆盖由 `EcsBatchBuilder` remap lookup 同步调整（D99 起 `EcsBatchDrawSource` 构造时自动安装），不新增 shader uniform）与每材质 CullMode（sidecar `cullMode`，负缩放时同步翻转 winding）；shadow cutoff、tessellation/displacement 仍未实现；选中轮廓仍是 wireframe，但 alpha-clip 材质已按 base map alpha 与 remap 阈值 discard。GPU ID instancing 合并已接但默认关闭，deformed 实例和缺失 alpha texture/program 的实例回退逐实例；include/exclude 只匹配传入的精确 entity index，层级展开由调用方负责（EG 的 `HandleUtility.GetPickingIncludeExcludeList` 在 Editor 内完成层级展开，不在 filter 内；本项目无通用 parent/child 组件）；ID 上限 24-bit；默认 <=4 influence 且 <=64 bones 的 vertex-LBS 拾取/轮廓仍按 bind pose，>4 influence 或 >64 bones 由 D96/D97 自动进入 compute/CPU 并使用 deformed 顶点。smoke 支持 `--pick=x,y`、`--pick-box=x0,y0,x1,y1`、`--pick-instancing`、`--pick-include=slot`、`--pick-exclude=slot`、`--pick-include-entity=ID`、`--pick-exclude-entity=ID`、`--alpha-clip-alpha=N`、`--alpha-clip-transparent-texture`；`--alpha-clip` 与 `--material-properties` 组合覆盖实例 `_BaseColor`/`_AlphaCutoff`，`--skin-bounds-test --skin-bounds --pick`/`--select` 覆盖蒙皮拾取/轮廓。后续若需要 HDRP 完整语义，再增加 selection outline view type 与 stencil/描边 pass。

## 3. Lightmap

### 3.1 数据结构

```cpp
struct LightmapSet {
    std::vector<ImageAsset> colors;       // 每 lightmap 一个 slice
    std::vector<ImageAsset> directions;   // 可选；有则必须与 colors 等长
    std::vector<ImageAsset> shadowMasks;  // 可选；有则必须与 colors 等长
    uint32_t layerCount() const;
    uint32_t layerStride() const;         // 1/2/3
    uint32_t textureLayerCount() const;   // layerCount * layerStride
};

struct LightmapIndex { uint16_t value; }; // 0xffff = 无
struct LightmapST { float4 value; };
```

参考：`$EG/Unity.Entities.Graphics/LightMaps.cs:13-114`、`BuiltinMaterialProperties/BuiltinMaterialPropertyUnity_Lightmap*.cs`。

### 3.2 Shader

- 在 lit shader 中采样 lightmap：
  - `uv = uv1 * lightmapST.xy + lightmapST.zw`；
  - packed base = `index * layerStride`，layer 0 为 color；
  - 有 direction 时 layer 1 为 `RGB=direction.xyz`、`A=directionality`，按 HDRP `SampleDirectionalLightmap` 的 `halfLambert / direction.w` 解码；
  - shadowMask 可选，packed layer 位于 direction 之后（`base + layerStride - 1`），用同一 `lmUV` 采样；在 light loop 前写入 `SurfaceData.shadowMask`。
  - 每盏 mixed light 的 `occlusionMaskChannel` 写入 light-data texel 6.w（`channel + 1`，0 表示无）；shader 构造 one-hot selector 并做 `dot(shadowMask, selector)`。方向光/点光/聚光要求 `NdotL > 0`，area light 与 HDRP 一样不检查 `NdotL`。
  - 动态阴影同时存在时支持两种 HDRP 模式：ShadowMask `mix(staticMask, min(staticMask, dynamicShadow), shadowDimmer)`；Distance ShadowMask `mix(staticMask, dynamicShadow, shadowDimmer)`，由 `Light.useShadowMask`/sidecar `shadowMaskMode` 选择。
- 非 lightmap 实体的静态遮蔽来自 `unity_SHCoefficients` texel 14 的 `ProbesOcclusion`，按同一 per-light selector 应用；lightmap 实体始终优先使用 `unity_ShadowMasks` 数据，不用 `ProbesOcclusion`。
- 与 hdrp-bgfx 的 `surface_data.sc`/`lighting/*.sc` 集成。
- 参考：EG `RenderMeshBakingContext.cs`（`unity_Lightmaps`/`unity_ShadowMasks`）、HDRP `BuiltinGIUtilities.hlsl:218-252`、`LightEvaluation.hlsl:295-322/520-594`、`HDGpuLightsBuilder.Jobs.cs:292-312`。

### 3.3 导入

- sidecar `lightmaps` 引用贴图文件 + 每实例 ST/index；
- 或从外部烘焙工具导出（不实现烘焙器）。
- 参考 `$EG/Unity.Entities.Graphics/RenderMeshBakingContext.cs:13-270`（理解 EG 的 lightmap 分配，不做 Unity 烘焙）。

### 3.4 当前实现（M9 color/direction/shadowMask）

- `asset::LightmapSet` 保存同尺寸的 color slices，以及可选 direction/shadowMask slices；sidecar 格式：

```json
{
  "ecs": {
    "lightmaps": [
      { "name": "lm0", "file": "lightmaps/lm0.png",
        "direction": "lightmaps/lm0_dir.png",
        "shadowMask": "lightmaps/lm0_mask.png" }
    ],
    "instanceGroups": [{
      "mesh": "rock",
      "material": "rock_mat",
      "count": 10,
      "transforms": "rocks.ecsinst",
      "lightmap": { "index": 0, "st": [1, 1, 0, 0] }
    }]
  }
}
```

- `BuiltinMaterialPropertyUnity_LightmapST`/`Index` 是普通 ECS 材质属性；因为 ST/index 超出 16B packed attribute，lightmap 属性 batch 强制使用 `InstancePropertyTexture`，texel 5/6 固定为 ST/index。
- `ForwardRenderer` 将每个 set 的 color/direction/shadowMask 按固定顺序打包进独立 `s_lightmapColor` Texture2DArray；D114 前 `u_pass_lightmapParams = (stride, hasDirection, hasShadowMask, colorLayers)` 要求所有 set 同布局，D114 后每 set 的 `u_pass_lightmapSetParams[i]` 记录布局，Forward/GBuffer 按 item 上传、DeferredLightmap 按 G-buffer set 选择；D115 起 `u_pass_lightmapGroupParams` 记录 deferred pass 的 base/count，每 8 个 set 一组，超过 8 个 active set 时重复 additive fullscreen pass；D117 只为本帧 GBuffer 中实际有 lightmap 写入的组调度 pass，空组跳过；RGBA8 aux 与 RGBA32F color 混合时统一转换到 float 或 RGBA8。
- `forward_lightmap_instanced.fs.sc`：`lmUV = uv1 * st.xy + st.zw`，`layerStride` 来自 `u_pass_lightmapParams.x`；先从 ambient 中减去 diffuse（保留环境 specular），再加 `lightmap * baseColor * (1-metallic)`；direction 存在时再乘 `halfLambert / directionality`。shadowMask 在 light loop 前采样，`occlusionMaskChannel` 通过 light-data texel 6.w 接入；正值表示 ShadowMask 模式，负值表示 Distance ShadowMask 模式；`ProbesOcclusion` 在非 lightmap 的 `forward_basecolor[_alpha]_texture` 中写入 `SurfaceData.shadowMask`。
- T2-05 Phase 2I/2L 起，`SceneChunk.lightmaps` 可在 worker 内加载；D112 起每个 chunk 保留独立 `LightmapSet`（可不同尺寸/格式/layout），D113 按内容 hash 去重共享，卸载时压缩 set 数组并对存活实例 patch `BuiltinMaterialPropertyUnity_LightmapIndex`。bridge 通过 `lightmapRevision` 让 `ForwardRenderer` 复用未变化 set、只重建新增/变更 packed array；D114 起 per-set metadata 让不同 direction/shadowMask 布局的 set 共存；D115 起 streamer 不再限制唯一 active set 数，renderer 按 8-set 分组采样；D116 起同内容 set 跨 revision 复用 Texture2DArray handle；D117 起 deferred 只为有可见 lightmap 写入的组调度 pass；D118 起内容 hash 在加载/同步时预计算，renderer 缓存匹配不再重复扫描像素；D119 起同 shape 的 changed set 直接更新旧 Texture2DArray；D121 起合并像素在资产加载/同步时预打包，renderer 仅上传；D122/D123 起 draw list 后按 active set + LRU 动态驻留 GPU 纹理，D124 起首帧/Revision 只上传驻留集，D125 起非 active resident 恢复每帧最多 2 个，D126 起恢复预算可配置并按 LRU 顺序选择，D127 起默认 64 MiB 字节预算，D128 起 `totalSets <= budget` 也分帧恢复，D129 起 pending 恢复帧只增量创建缺失纹理，D130 起无法推进的恢复暂停重试，D131 起输出 resident/pending 字节统计，D132 起支持驻留总字节上限，D133 起支持重算时 LRU 滞回窗口，D134 起支持滞回超时驱逐，D135 起在重排时按内容 hash 迁移驻留状态，D136 起对重复内容 set 复用同一 GPU texture handle 并按 handle 去重释放，D137 起驻留预算/字节统计按唯一 texture 计数，D138 起 dormant GPU texture cache 跨 active 切换复用被驱逐/移除的 packed texture，D139 起默认 8 套/64 MiB（0 关闭），D140 起运行时收缩/清零预算下一帧生效，D141 起 D119 原位更新保护 exact-reuse/alias handle，D142 起 prepacked 数据经 `bgfx::makeRef` 零拷贝上传，D143 起 fallback pack 也使用 owner 零拷贝，D144 起 cache 按实际 GPU storage 字节计费，D145 起 resident 字节统计也优先实际 storage，D146 起 resident 预算选择也优先实际 storage，D147 按 packed layer hash 只上传变化 layer。
- 限制：D107 起 lightmap-only batch 走 GBuffer + `DeferredLightmap` pass；D109/D110 起 SH batch 也保留在 GBuffer，由 `GBufferLightmap` 双附件写 SH irradiance 与 ProbesOcclusion，再由 `DeferredLighting` 应用 static mask、`DeferredSHAmbient` 应用 SH ambient；deferred direct light 的 static shadowMask 已由 D108 接入（方向光 PCSS 时跳过），混合场景的其余物体仍走 deferred；shadowMask 支持 HDRP ShadowMask 与 Distance ShadowMask 两种模式；D108 重编 deferred lighting 后 lightmap forward 与 deferred 均启用距离模式，其他 forward/basecolor 消费者仍需下一次全量 shader build；lightmap 属性 batch 的 forward texture shader 已覆盖 alpha-clip 与 double-sided（D87），normal/mask map 已由 D104 提供 4 个 forward lightmap 变体（deferred 由 D107 支持）；UV1 优先使用 mesh 自带数据；D100 起缺失 UV1 的 mesh view 由 `Mesh::generateLightmapUVs()` 生成：D101 对多面 mesh 逐 face 网格 unwrap，D102 扩到 skinned/morph 并统一 texel density，D103 改为 shelf packing；其余按 bounds 两个最大轴投影，均非完整 lightmap unwrap。D111 起场景层 `lightmapSets` 可由渲染器绑定多个数组；D112 起 chunk-owned 流式 lightmap 也拆成 per-chunk `LightmapSet` 数组；D113 起相同内容按 hash 去重共享 set，卸载最后一个引用时压缩 set 数组并重映射 `LightmapIndex.y`；D114 起 `lightmapSetParams[8]` 按 set 提供 stride/direction/shadowMask 布局，不同布局的 set 可共存，等价接入 EG 的 per-array `LightMappedMaterial` flags；D115 起 `gbufferLightmap.a=0.5` 表示 SH、`1+set` 表示 lightmap，deferred 按 8 个 set 一组绑定并重复 additive pass，streamer/renderer 不再使用 8 个 active set 上限；D116 起 revision 变化只重建新增/变更 set，未变化 packed array 复用，`--lightmap-cache-test` 覆盖 append/删除后的复用与释放；D117 起空组不再产生 deferred additive pass，`--lightmap-sparse` 覆盖 `lightmap_groups=2/lightmap_active_groups=1`；D118 起 `LightmapSet` 保存预计算内容 hash，`--lightmap-cache-test` 覆盖 `lightmap_hash computes=0 reuses=10`；D119 起 changed set 原位更新，`--lightmap-update-test` 覆盖 `creates=3 updates=1 reuses=2`；D121 起 cache/update smoke 均覆盖 `lightmap_pack computes=0 reuses=4`；D122 新增 `--lightmap-residency-test`，覆盖 `resident=1 budget=1`；D123 新增 `--lightmap-residency-lru-test`，覆盖 `resident=3 budget=3`；D124 覆盖 `lightmap_resident_uploads creates=1/3 releases=0`；D125 新增 `--lightmap-residency-restore-test`，覆盖 `resident=3 pending=1` 后补齐 `resident=4 pending=0`；D126 覆盖 `--lightmap-restore-budget=1` 的 `resident=2 pending=2`；D127 覆盖 `--lightmap-restore-bytes=1` 的 `resident=1 pending=3`；D128 覆盖 `--lightmap-residency-restore-fit-test` 的 frames1 `resident=3 pending=1` 与 frames4 `resident=4 pending=0 incremental=1`；bytes=1 frames4 覆盖 `pending=3 incremental=0 restore_stalled=1` 与 bytes `1024/7632`。

## 4. SH 探针

### 4.1 数据

```cpp
struct SHCoefficients { float4 sh[8]; }; // L2 + ProbesOcclusion
struct CustomProbeTag {};
struct BlendProbeTag {};
struct AmbientProbeTag {};
struct ProxyVolumeProbeTag { uint32_t volumeIndex; };
```

- `CustomProbeTag`：实体自带 SH；
- `BlendProbeTag`：从探针网格插值；
- `AmbientProbeTag`：使用全局 ambient SH（可选）；
- `ProxyVolumeProbeTag`：从 `LightProbeVolume`（LPPV AABB + SH 网格）按实体原点采样；`volumeIndex` 指向导入时的 volume 表。
- 参考 `$EG/Unity.Entities.Graphics/Probes/LightProbeUpdateSystem.cs:16-142`、`ManageSHPropertiesSystem.cs:14-96`。

### 4.2 更新

- 静态 entity：`importInstanceGroup` 导入时写入 SH；
- 动态 entity：`ecs_lighting::updateBlendProbeEntities` 按实体位置重新插值，并只 patch 变化的 SH（触发 `DirtyFlags::Property`）；
- LPPV：`LightProbeVolume{name,min,max,resolution,sh[]}` 是世界空间 AABB + 非均匀 SH 网格；导入/移动时 `sampleLightProbeVolumeSH` 做三线性插值，`updateProxyVolumeProbeEntities` 只 patch 变化实体。
- 探针网格：sidecar 提供位置 + packed/raw SH + 可选四面体；没有 Unity 的 LightProbes 网格格式。
- 参考 EG 的 `CalculateInterpolatedLightAndOcclusionProbes`（Unity API）；当前 C++ 实现四面体 barycentric 插值，无四面体或点在网格外时回退最近探针。LPPV 参考 HDRP `BuiltinGIUtilities.hlsl:108-126` 与 core RP `EntityLighting.hlsl:42-64` 的 `SampleProbeVolumeSH4`。

### 4.3 Shader

- `hbgEvaluateAmbientSH` 在 `useAmbientSH` 时用 per-instance SH 替换全局 `hbgSampleSH9` 的 ambient diffuse，保留环境 specular；
- `forward_basecolor_texture`、`forward_basecolor_alpha_texture` 与 `forward_lightmap_instanced` 的 SH 分支读取 `unity_SHCoefficients` texel 7–14；texel 14 的 `ProbesOcclusion` 写入 `SurfaceData.shadowMask`，lightmap 实体随后用 shadowMask texture 覆盖它。LPPV 在 CPU 侧采样后复用同一 per-instance SH texel，不新增 `unity_ProbeVolumeSH`/sampler；这与 HDRP per-pixel 3D volume 路径是有意差异（DOTS instancing 没有 `unity_ProbeVolumeParams`）。
- 与 hdrp-bgfx 现有 `hbgEvaluateAmbient`/environment 结合，避免重复。
- 参考 `$HBG/shaders/lighting/environment.sc`、HDRP `BuiltinUtilities.hlsl:82-102`。

### 4.4 限制

- 不做 Unity Probe Volume/APV 资产导入；APV Phase A/B/C/D/E 已接项目自有 `.apv` 格式/loader/采样/导入、placement/`apv_bake`、直接光/间接光/常量天空/材质 SH 烘焙、sky occlusion/动态实体/fallback 与 CPU cell streaming，Phase F 核心已接 deferred per-pixel GPU pool/Texture3D、resident-only GPU cell residency streaming（free-list slot 复用、紧凑重建/defrag）与基础 forward per-pixel（buffer/4³ probe 8-corner trilinear，base+normal-map 变体、runtime mask/alpha/double-sided；D120，见 [17-apv-plan.md](17-apv-plan.md)），Phase G L2、normal/view bias、sky shading direction、cross-brick/level blend、APV debug view、bake-time denoise、probe occlusion 4 灯与性能压力入口 `--apv-stress` 已接、完整动态 allocator 与其余质量项待做；LPPV Phase 1 只在实体原点采样，不是逐像素 3D texture 采样。
- 不做 Unity 探针网格资产格式；sidecar 自定义 AABB/SH 网格或四面体探针。
- D109/D110 起 SH ambient 与 `ProbesOcclusion` 都进入 deferred：`GBufferLightmap` 双附件写 SH irradiance 与 ProbesOcclusion/lightmap shadowMask；`DeferredLighting` 在 stage 12 读取 static mask，additive `DeferredSHAmbient` pass 用 RT0 alpha=0.5 应用 SH/global ambient 差值并保留环境 specular。SH+lightmap 像素以 lightmap 优先，方向光 PCSS 时跳过静态 aux；lightmap 已由 D107 支持 deferred color/direction，D108 起 static shadowMask 也进入 deferred direct light。

### 4.5 当前实现（M9 + T2-02 LPPV）

- `src/ecs_lighting/probes.*`：`ProbeSet`、`LightProbeVolume`、`makeConstantSH`、`packUnitySHCoefficients`、`validateProbeSet`/`validateLightProbeVolume`、`interpolateProbeSH`/`sampleLightProbeVolumeSH`、`updateBlendProbeEntities`/`updateProxyVolumeProbeEntities`。
- `sidecar` 支持 `ecs.probes { positions, sh, tetrahedra }`、`ecs.probeVolumes[]` 与 `instanceGroups[].probe`；`custom` 写 `BuiltinMaterialPropertyUnity_SHCoefficients`，`blend` 写插值结果，`proxyVolume` 写三线性采样结果 + `ProxyVolumeProbeTag`，`ambient` 仅标记。
- `unity_SHCoefficients` 注册为 instance property，texel 7–14；`kInstanceSHPropertyMask = 1 << 6`；SH batch 强制 `InstancePropertyTexture`。
- `--probe=ambient|custom|blend|volume` smoke：custom 使用固定 `(0.55,0.80,0.65)` ambient SH；blend 使用 8 个立方体角探针 + 6 个四面体；volume 使用 2×2×2 LPPV 网格。D3D11/Vulkan 截图一致。
- deferred 路由：`EcsBatchDrawSource` 不再把 SH batch 改成 `ForwardOnly`；SH batch 保留 `Forward`/`GBuffer`，在 deferred 下由 `GBufferLightmap` 的双附件写 SH irradiance 与 ProbesOcclusion，`GBuffer Static Lighting Clear` 负责无数据像素的 0/1 初值，`DeferredLighting` 通过 stage 12 读取 static mask，`DeferredSHAmbient` 处理 SH ambient 差值。lightmap-only batch 已由 D107 保留在 GBuffer，并由 `DeferredLightmap` 叠加 baked color/direction；不增加 sampler 或第五个 GBuffer MRT。

## 5. 与剔除/绘制的集成

- Hi-Z 输出与视锥输出合并：`visible = frustumVisible && !occluded`。
- Lightmap/SH 属于属性/材质层，不改变可见性。
- Picking 使用独立 color target 与 1x1 readback，不改变主相机可见性；SelectionOutline 直接叠加场景 color。
- 所有新增数据进入 `RenderFilterSettings`/`EntityRenderInfo`/属性布局，保持批次 key 稳定。

## 6. 验收

- Hi-Z：1M 场景中大量被遮挡实例时，DrawCommand/可见数下降；不出现漏画（保守测试）；
- 拾取：单选点击/框选返回正确实体集合；Inspector 显示首个选中实体；选中轮廓可见；框选尊重 include/exclude。
- Lightmap：预烘焙场景亮度正确；无 lightmap 实体不受影响；
- SH：自定义/混合探针颜色正确；动态实体移动时 SH 更新；
- 所有功能在 D3D11/Vulkan 截图一致。

## 7. 参考代码

- `$EG/Unity.Entities.Graphics/Occlusion/UnityOcclusion.cs:21-481`
- `$EG/Unity.Entities.Graphics/Occlusion/Masked/RasterizeJob.cs`、`TestJob.cs`
- `$EG/Unity.Entities.Graphics/Occlusion/Masked/Dots/OccluderMesh.cs:11-434`
- `$EG/Unity.Entities.Graphics/Occlusion/Masked/Dots/OccluderBaking.cs:14-130`
- `$EG/Unity.Entities.Graphics/Occlusion/Masked/Dots/OccludeeBaking.cs:12-142`
- `$EG/Unity.Entities.Graphics/LightMaps.cs:13-114`
- `$EG/Unity.Entities.Graphics/BuiltinMaterialProperties/BuiltinMaterialPropertyUnity_Lightmap*.cs`
- `$EG/Unity.Entities.Graphics/BuiltinMaterialProperties/BuiltinMaterialPropertyUnity_SHCoefficientsAuthoring.cs`
- `$EG/Unity.Entities.Graphics/Probes/LightProbeUpdateSystem.cs:16-142`
- `$EG/Unity.Entities.Graphics/Probes/ManageSHPropertiesSystem.cs:14-96`
- `E:\Learn\Graphics\Packages\com.unity.render-pipelines.high-definition\Runtime\Material\BuiltinGIUtilities.hlsl:108-126`（LPPV `unity_ProbeVolumeParams`/`SampleProbeVolumeSH4`）
- `E:\Learn\Graphics\Packages\com.unity.render-pipelines.core\ShaderLibrary\EntityLighting.hlsl:42-64`（LPPV SH4 三线性采样）
- `$EG/Documentation~/burst-occlusion-culling-*.md`
- `$HBG/src/render/passes/forward_renderer.cpp`（depth pyramid、wireframe、pass 组装）
- `$HBG/src/shader/shader_key.h:8-132`
