# 09 遮挡、拾取、Lightmap 与探针

## 1. Hi-Z 遮挡剔除（第一年）

### 1.1 选择理由

Entities Graphics 的遮挡是 CPU Burst 软件光栅化（`$EG/Unity.Entities.Graphics/Occlusion/UnityOcclusion.cs:21-481`、`Masked/RasterizeJob.cs`）。移植它需要：

- 三角形裁剪、分箱、软件光栅化、Tile/深度缓冲、测试 job；
- 约 1500+ 行 intrinsics 代码；
- 与 ECS chunk 可见位图耦合。

hdrp-bgfx 已经有 depth pyramid（`ForwardRenderer::addDepthPyramidPasses`，`$HBG/src/render/passes/forward_renderer.cpp`），因此第一年选择 **Hi-Z（hierarchical Z）GPU 遮挡**：

- 复用上一帧 depth pyramid；
- compute 对 batch/实例 AABB 做保守测试；
- 输出与视锥剔除一致的可见位图；
- 功能近似 EG，不追求 occluder 网格裁剪的精确行为。

### 1.2 数据流

```text
上一帧 depth（或当前帧 depth prepass）
  -> depth pyramid（已有）
  -> Hi-Z compute：
       for each batch/instance AABB:
         投影到屏幕
         在 Hi-Z 上做保守遮挡测试
         输出 visible 位图 / 计数
  -> 与视锥可见位图合并
  -> DrawCommand 构建
```

### 1.3 保守测试

- 对 AABB 的 8 个角投影到屏幕，取屏幕包围矩形；
- 选择覆盖该矩形的最高 mip；
- 取矩形内 depth 的 **最小** 值（最远？注意方向）做保守比较；
- 若 AABB 最近深度 > Hi-Z 最大深度（被完全遮挡），标记不可见；
- 否则可见（保守：宁可多画，不可漏画）。
- 参考 EG 文档 `burst-occlusion-culling-overview.md` 的语义；实现按 Hi-Z 标准做法。

### 1.4 组件

```cpp
struct OccluderTag {};       // 参与写入 Hi-Z 的网格（第一年可选）
struct OccludeeTag {};       // 参与遮挡测试
struct OcclusionTest { ... };
struct ChunkOcclusionTest { ... }; // 可选
```

参考 `$EG/Unity.Entities.Graphics/Occlusion/Masked/Dots/OcclusionTest.cs:8-23`、`OccluderMesh.cs:11-434`、`OccluderBaking.cs:14-130`、`OccludeeBaking.cs:12-142`。

### 1.5 第一年限制

- 只对不透明 batch 做遮挡；透明不做。
- 静态/动态都可；动态 AABB 每帧更新。
- 没有 occluder 网格裁剪细节；如果深度来源是当前帧 prepass，则遮挡更准确，但需要等 prepass 完成。
- 已知限制写入 `14-risks-decisions.md`。

### 1.6 调试

- Debug 视图：遮挡可见/被遮挡、Hi-Z mip、AABB 投影。
- 统计：测试数、被遮挡数、耗时。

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

- 第一年只做单选/框选；include/exclude 列表第二年。
- 参考 EG `IncludeExcludeListFilter` 的语义（`EntitiesGraphicsSystem.cs:1343-1392`）。

### 2.4 Inspector

- DebugUI 面板显示选中实体的组件：LocalToWorld、MaterialMeshInfo、filter、LOD、batch、slot、属性。
- 允许编辑：位置/旋转/缩放、材质属性（通过 JSON/直接组件）、filter。
- 不做 Unity 式 Editor/Inspector。

## 3. Lightmap

### 3.1 数据结构

```cpp
struct LightmapSet {
    TextureHandle colors;       // Texture2DArray
    TextureHandle directions;   // 可选
    TextureHandle shadowMasks;  // 可选
    uint32_t sliceCount;
};

struct LightmapIndex { uint16_t value; }; // 0xffff = 无
struct LightmapST { float4 value; };
```

参考：`$EG/Unity.Entities.Graphics/LightMaps.cs:13-114`、`BuiltinMaterialProperties/BuiltinMaterialPropertyUnity_Lightmap*.cs`。

### 3.2 Shader

- 在 lit shader 中采样 lightmap：
  - `uv = lightmapST.xy * uv0 + lightmapST.zw`；
  - `color = texture2DArray(lightmapColors, float3(uv, index))`；
  - 方向贴图/阴影 mask 可选。
- 与 hdrp-bgfx 的 `surface_data.sc`/`lighting/*.sc` 集成。
- 第一年只支持 color + shadowmask；directional 可延后。

### 3.3 导入

- sidecar `lightmaps` 引用贴图文件 + 每实例 ST/index；
- 或从外部烘焙工具导出（不实现烘焙器）。
- 参考 `$EG/Unity.Entities.Graphics/RenderMeshBakingContext.cs:13-270`（理解 EG 的 lightmap 分配，不做 Unity 烘焙）。

## 4. SH 探针

### 4.1 数据

```cpp
struct SHCoefficients { float4 sh[7]; }; // L2
struct CustomProbeTag {};
struct BlendProbeTag {};
struct AmbientProbeTag {};
```

- `CustomProbeTag`：实体自带 SH；
- `BlendProbeTag`：从探针网格插值；
- `AmbientProbeTag`：使用全局 ambient SH（可选）。
- 参考 `$EG/Unity.Entities.Graphics/Probes/LightProbeUpdateSystem.cs:16-142`、`ManageSHPropertiesSystem.cs:14-96`。

### 4.2 更新

- 静态 entity：加载时写入 SH；
- 动态 entity：位置变化时重新插值（第一年可每帧/按需）；
- 探针网格：sidecar 提供位置 + SH；没有 Unity 的 LightProbes 网格格式。
- 参考 EG 的 `CalculateInterpolatedLightAndOcclusionProbes`（Unity API）；C++ 侧实现四面体/最近邻插值，第一年可用最近邻/线性简化。

### 4.3 Shader

- lit shader 增加 SH 环境项：`hbgEvaluateSH(surfaceData.normalWS, sh)`；
- 与 hdrp-bgfx 现有 `hbgEvaluateAmbient`/environment 结合，避免重复。
- 参考 `$HBG/shaders/lighting/environment.sc`。

### 4.4 限制

- 不做 Probe Volume/APV、Light Probe Proxy Volume（T2）。
- 不做 Unity 探针网格资产格式；sidecar 自定义。

## 5. 与剔除/绘制的集成

- Hi-Z 输出与视锥输出合并：`visible = frustumVisible && !occluded`。
- Lightmap/SH 属于属性/材质层，不改变可见性。
- Picking 使用独立 view，不影响主相机可见性。
- 所有新增数据进入 `RenderFilterSettings`/`EntityRenderInfo`/属性布局，保持批次 key 稳定。

## 6. 验收

- Hi-Z：1M 场景中大量被遮挡实例时，DrawCommand/可见数下降；不出现漏画（保守测试）；
- 拾取：点击/框选返回正确实体；Inspector 显示正确；选中轮廓可见；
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
- `$EG/Documentation~/burst-occlusion-culling-*.md`
- `$HBG/src/render/passes/forward_renderer.cpp`（depth pyramid、wireframe、pass 组装）
- `$HBG/src/shader/shader_key.h:8-132`
