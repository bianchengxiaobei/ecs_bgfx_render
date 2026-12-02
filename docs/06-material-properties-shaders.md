# 06 逐实例材质属性与 Shader

## 1. 目标

支持 Entities Graphics 的核心能力：**同一材质/网格的多个实体，可以有不同的材质属性值**（颜色、自发光、裁剪、平滑度等），并在所有 pass（Forward/Deferred/Prepass/Shadow/MotionVectors/Transparent）中正确生效。

## 2. bgfx 约束与方案选择

### 2.1 约束

- 图形阶段没有 storage buffer：`bgfx::setBuffer` 只用于 compute（`$HBG/src/gfx/encoder.cpp:241-268`）。
- 每实例最多 16 个 vec4 attribute（`BGFX_CONFIG_MAX_INSTANCE_DATA_COUNT = 16`，bgfx `config.h:604-606`）；本机 Vulkan 实测在 property shader 声明更多 active instance input 时会丢失/设备丢失，因此 M5 property shader 固定只声明 `i_data0..4`。
- 属性模式使用 256B / 实例：`i_data0..3` world，`i_data4` 为 16B packed 属性块；非属性 batch 的 `i_data4..7` 仍是 prevWorld。
- 需要更大属性集时，只能在片元/顶点着色器用纹理 `texelFetch`（`InstancePropertyTexture`）或拆分 draw。

### 2.2 方案

| 属性规模 | 方案 |
|---|---|
| ≤ 8 vec4（32 floats） | 打进实例 vertex attributes（首选） |
| 9–1,048,576 vec4 | 属性走 per-batch `InstancePropertyTexture`（RGBA32F 2D，按 slot 索引 texelFetch；单 layout 16MiB） |
| 极端情况 | 超过 16MiB layout 或单页 512MiB 时拒绝；如需更大再拆多纹理/batch |

第一年要求：

- 内置常用属性全部走 attribute；
- 属性集 ≤8 vec4 / 128B 走 attribute；
- 属性集 9–1,048,576 vec4 / 16MiB 走纹理 fallback（至少能跑通，不要求最优）；
- 超过 16MiB layout 或单页 512MiB 拒绝，并打印明确错误；单属性仍受 `gpuSize` uint16（≤64KiB）限制；更大预算再拆多纹理/batch。

参考 EG 的 `MetadataValue` 机制（`$EG/Unity.Entities.Graphics/EntitiesGraphicsSystem.cs:2139-2149`）与 `GraphicsArchetype`（`GraphicsArchetype.cs:40-115`）：EG 用结构化 buffer + metadata 寻址；本项目用“变体专用 attribute 布局 + uniform 常量 + 可选纹理”达到行为等价。

## 3. 属性注册

### 3.1 注册表

```cpp
struct MaterialPropertyType {
    uint32_t typeId;
    uint32_t nameId;
    uint16_t cpuSize;
    uint16_t gpuSize;
};

class MaterialPropertyRegistry {
public:
    template <typename T>
    bool registerProperty(std::string_view name, int gpuSizeOverride = -1);
    const MaterialPropertyType* findByType(uint32_t typeId) const;
    const MaterialPropertyType* findByName(uint32_t nameId) const;
};
```

参考：`$EG/Unity.Entities.Graphics/EntitiesGraphicsSystem.cs:1037-1115`、`MaterialPropertyAttribute.cs:9-29`。

规则：

- 一个 CPU 类型只能绑定一个属性名；多个类型可以绑定同一个属性名（后者覆盖）。
- `gpuSize` 可以与 `cpuSize` 不同（如矩阵 3x4 vs 4x4）。
- 注册在启动时完成；运行期新增属性需要显式重建布局。
- 未注册的属性组件不参与 GPU 数据；shader 中对应属性为零填充（与 EG 行为一致）。

### 3.2 内置属性

第一年实现（映射到 hdrp-bgfx 的材质/全局 uniform）：

| EG 属性 | 本项目 | 说明 |
|---|---|---|
| `unity_ObjectToWorld` | `world` | 实例矩阵，已在 attribute |
| `unity_WorldToObject` | 派生 | 可在 shader 求逆或提供 3x4 |
| `unity_MatrixPreviousM` | `prevWorld` | 运动矢量 |
| `unity_MatrixPreviousMI` | 派生 | 逆矩阵 |
| `unity_LightmapST` | `lightmapST` | per-instance（M9 color 已接入） |
| `unity_DynamicLightmapST` | `dynamicLightmapST` | per-instance（后续） |
| `unity_LightmapIndex` | `lightmapIndex` | per-instance（M9 color 已接入） |
| `unity_LODFade` | `lodFade` | per-instance（D105 forward lightmap；D106 basecolor property texture） |
| `unity_SpecCube0_HDR` | 全局/材质 | 环境反射 |
| `unity_ProbeVolumeParams/Min/SizeInv/WorldToObject` | 全局/材质 | 探针体积（T2） |
| `unity_ProbesOcclusion` | `sh[7]` | 探针遮蔽（与 SH 同组件） |
| `unity_SHCoefficients` | `sh[8]` | per-instance SH（M9 custom/blend/ambient 已接入） |

参考：`$EG/Unity.Entities.Graphics/BuiltinMaterialProperties/**`、`BuiltinMaterialPropertyUnity_SHCoefficientsAuthoring.cs`、`LightMaps.cs`。

### 3.3 HDRP 属性组件映射

当前实现与本项目 hdrp-bgfx 材质匹配的五属性：

| 组件 | 属性名 | GPU 大小 | 映射 |
|---|---|---|---|
| `HDRPMaterialPropertyBaseColor` | `_BaseColor` | 16 | base color factor/mask |
| `HDRPMaterialPropertyEmissiveColor` | `_EmissiveColor` | 12 | emissive factor/mask |
| `HDRPMaterialPropertyAlphaCutoff` | `_AlphaCutoff` | 4 | alpha cutoff/mask |
| `HDRPMaterialPropertyMetallic` | `_Metallic` | 4 | metallic/mask |
| `HDRPMaterialPropertySmoothness` | `_Smoothness` | 4 | smoothness/mask |

参考：`$EG/Unity.Entities.Graphics/HDRPMaterialProperties/**`、`URPMaterialProperties/**`（URP 不实现）。

## 4. 属性布局

### 4.1 每材质变体

```cpp
struct InstancePropertyLayout {
    uint32_t layoutId;
    uint16_t attributeVec4Count;
    uint16_t textureTexelCount;
    std::array<uint16_t, 16> offsets;
};
```

- 只有该材质 shader 实际使用的属性才进入布局；当前实现按实体组件生成 `InstanceProperty` 集合。
- 属性按 `nameId/typeId` 排序，`layoutId` 为稳定 FNV 哈希，进入 `BatchKey.propertyLayoutId`。
- 不同属性集不能合批；`GraphicsArchetypeRegistry` 对布局去重。

### 4.2 当前 attribute 打包

- `GraphicsArchetype` 保留 SoA `propertyStreams` offset 作为容量/元数据；实际 shader 读取固定 16B attribute。
- `InstancePropertyLayout` 固定从 `byte 64`（`i_data4`）开始，属性块 16B。
- 16B packed 块：
  - word0：`half(BaseColor.rg)`；
  - word1：`half(BaseColor.b)` + alpha8；
  - word2：Emissive RGBE；
  - word3：metallic8/smoothness8/alphaCutoff8/mask8。
- mask bit：BaseColor=1、Emissive=2、AlphaCutoff=4、Metallic=8、Smoothness=16。
- 属性 batch 不写 prevWorld，并清除 MotionVectors pass。

### 4.3 纹理 fallback（当前实现）

`InstancePropertyLayout` 现在同时校验 **128B attribute 预算**与 **16MiB / 1,048,576 vec4 纹理预算**；`fitsAttributeBudget()` 只在 `byteSize <= 128` 时为真。属性集超过 8 vec4 时 batch 自动走纹理路径。

`src/ecs_render/instance_property_texture.*`：

```cpp
class InstancePropertyTexture {
    static constexpr uint16_t kDefaultWidth = 2048; // shader 固定 width/shift
    static constexpr uint16_t kMaxHeight = 16384;
    static constexpr uint32_t kMaxTexelsPerInstance = 1'048'591u; // 含内建 texel 余量

    // RGBA32F；width=2048，height=ceil(capacity * texels / 2048)
    // 每实例连续 texelsPerInstance 个 vec4
};
```

- `EcsBatchBuilder` 在 `vec4Count > 8` 时创建 per-batch `RGBA32F` 纹理，并把 `i_data4.x` 写成 batch 内 slot 索引；`i_data4.yzw` 不再承载 packed 属性。
- 纹理 texel 0–4 固定为 `BaseColor` / `Emissive` / `AlphaCutoff` / `Metallic` / `Smoothness` 的完整 float 值，texel 5/6 固定为 `unity_LightmapST` / `unity_LightmapIndex`，texel 7–14 固定为 `unity_SHCoefficients`（`SHAr..SHC` + `ProbesOcclusion`），texel 15 固定为 `unity_LODFade`；自定义属性按 archetype 顺序从 texel 16 开始，每个属性按 `ceil(gpuSize/16)` 个 vec4 连续存放。实际 `texelsPerInstance` 按 archetype 使用的最大 texel 计算（lightmap-only 为 7，SH 为 15，带 LODFade 为 16），上限 1,048,592；单页 `2048x16384` RGBA32F 为 512MiB，batch capacity 按 `2048*16384/texels` 收紧，最大 layout 为 31。
- C++ offset 表：`InstancePropertyLayout::textureTexelIndex(nameId)` 返回 0–4 内建属性或 5+ 自定义 texel；`EcsBatchBuilder::instancePropertyTexel(batchId, nameId)` 走 batch 的 archetype layout。自定义属性顺序来自已按 `nameId` 排序的 archetype properties，测试覆盖 9 vec4 布局的 5–10 slot。
- 内建 texel offset 由 `renderer/config/instance_properties.idl` 单一来源生成：`renderer/tools/idl_gen.py` 同时输出 `src/ecs_render/generated/instance_properties.h` 和 `renderer/shaders/include/generated/instance_properties.sc`；C++ 打包/查询与 `instance_properties.sc` 的 texelFetch 全部使用生成常量。`py -3.9 renderer/tools/idl_gen.py --root renderer --check` 校验生成文件。
- shader 用 `texelFetch(s_instancePropertyTexture, ivec2(flat & 2047, flat >> 11), 0)` 读取，`HBG_INSTANCE_PROPERTY_TEXTURE_WIDTH=2048` 与 C++ 的 `kDefaultWidth` 同步；`flat = instanceIndex * texelsPerInstance + propertyIndex`。
- uniform `u_instance_propertyTextureParams = (width, texelsPerInstance, height, instancePropertyMask)`；mask 仍与 attribute 路径一致。
- 更新：初始化上传整张纹理；之后 `setSlot`/`setTexel` 记录 dirty min/max 行并跳过未变化数据，flush 只调用 `updateTexture2D(x=0,y=firstRow,height=rows)` 更新脏行区间。该策略参考 EG `EntitiesGraphicsChunkUpdate` 只上传变化 chunk/property 的 `GpuUploadOperation` 语义。
- 生命周期：`EcsBatchBuilder::update` 在批次迁移后释放 `liveCount == 0` 批次的纹理，避免属性布局变化导致纹理累积；`rebuild` 仍整体释放。
- lightmap 属性（`unity_LightmapST/Index`）和 SH 属性（`unity_SHCoefficients`）都会强制 batch 使用纹理 fallback；color lightmap array 绑定 stage 12，与 instance property stage 15 分离。`forward_lightmap_instanced.fs.sc` 使用同一 `hbgFetchInstanceProperty` 读取 ST/index，并可用 texel 7–14 的 SH 替换 ambient diffuse。
- SH mask bit 为 `HBG_INSTANCE_PROPERTY_SH`（64）；forward property texture FS 在 mask 命中时用 `hbgSampleInstanceSH9` 采样 7 个 vec4，替代全局 `hbgSampleSH9` 的 ambient diffuse，同时保留环境 specular。D109/D110 起 SH batch 保持 Forward/GBuffer，不再改走 `ForwardOnly`；`GBufferLightmap` 以双颜色附件写入 SH irradiance（RT0 alpha=0.5）和 SH 的 `ProbesOcclusion`（RT1），lightmap 分支则写 UV/index（alpha=1+set）与 `unity_ShadowMasks`。`DeferredLighting` 从 stage 12 读取 static shadow mask；新增 additive `DeferredSHAmbient` pass 用 RT0 alpha=0.5 选择 SH 像素并应用 SH/global ambient 差值，从而同时保留 ProbesOcclusion 语义。lightmap 已由 D107 支持 deferred：GBuffer 只写 lightmap UV/index 到独立附件，`DeferredLightmap` pass 在 deferred lighting 后应用 baked color/direction；SH+lightmap 像素仍以 lightmap 优先。
- 纹理绑定到 stage 15；该 stage 原本是 cookie atlas。fallback shader 在 `HBG_INSTANCE_PROPERTY_TEXTURE` 下关闭 cookie 采样（返回 1），因此 fallback batch 暂不支持 light cookie。GBuffer/prepass/shadow fallback 不绑定 cookie，无冲突。
- 当前 forward texture fallback 只编译 variant 0（不含 NormalMap/MaskMap/DoubleSided）；GBuffer/prepass/shadow 已编译完整 0..7 / alpha 变体。lightmap FS 已由 D104 编译 normal/mask 4 个变体；alpha-clip/double-sided 已在 FS 内用 `u_object_lightLayerMask.y` 与 `gl_FrontFacing` 处理（D87）。
- GPU shadow 的 compact instance buffer 改为 **5 vec4**（world + property/index），`EcsShadowCull` 用 `u_shadowCullParams.y = sourceStrideVec4` 读取源 store stride；无属性 batch 仍拷贝 prevWorld 占位但 shader 不使用。
- 当前仍不自动按材质变体裁剪属性集；MaterialOverride 仍只映射 HDRP 五属性。

## 5. Shader 生成与变体

### 5.1 变体

```cpp
struct ProgramKey {
    PassId pass;
    uint64_t materialKey;
    uint64_t pipelineKey;
    uint32_t propertyLayoutId;
};
```

当前属性 shader 不需要按 `propertyLayoutId` 编译不同 offset；五属性固定编码，normal/mask/double 通过 compact variant 选择：

- `shader::instancePropertyVariant(materialKey)`：normal/mask 保留 bit0/1，double bit3 映射到 bit2，返回 0..7。
- `kInstancePropertyVariantCount = 8`。
- 每个 property pass 生成 8 个 fragment：`*.fs.0..7.bin`。

### 5.2 属性声明

当前实现采用手写 shader include + 固定 offset：

```hlsl
#include "material/instance_properties.sc"

InstancePropertyValues properties = hbgUnpackInstanceProperties(v_propertyWords);
```

- `instance_properties.sc` 手写 half 解码、RGBE 解码和 16B word 解包。
- `v_propertyWords` 必须声明为 `flat`（`nointerpolation`），否则插值会破坏 packed bits。
- C++ 侧的 `packInstanceProperties` 与 shader 解包必须同步；单元测试校验 packed word 的精确 bit 值。

### 5.3 现有 hdrp-bgfx shader 修改

- `forward_basecolor_instanced.vs.sc`：只声明 `i_data0..4`，输出 `flat v_propertyWords`，避免 Vulkan active instance input 过多。
- `forward_basecolor.fs.sc` / `forward_basecolor_alpha.fs.sc`：属性 lit/alpha 路径；alpha 路径无条件执行 property cutoff。
- `forward_unlit_basecolor*.fs.sc`：unlit 属性路径，忽略 normal/mask，仅使用 BaseColor/Emissive/AlphaCutoff/Metallic/Smoothness 中适用的字段。
- `gbuffer_property.fs.sc`：GBuffer/deferred property，含 `ALPHA_CLIP` 与 `HAS_LIGHT_LAYERS` 组合。
- `gbuffer_lightmap.fs.sc`：只写 `unity_LightmapST/Index` 派生的 `(lmUV, index, valid)` 到独立 `gbufferLightmap`；`gbuffer_lightmap_instanced.vs.sc` 额外输出 UV1。
- `prepass_property.fs.sc`：prepass property alpha。
- `shadowcaster_property.vs/fs.sc`：shadow property alpha，VS 单独声明 `i_data0..4`。
- `surface_data.sc`：normal/mask/double-sided 与材质属性合并；Metallic/Smoothness 作为 glTF factor 乘 mask B/G。

参考现有 instanced VS：`$HBG/shaders/passes/forward_instanced.vs.sc`、`shadowcaster_instanced.vs.sc`、`varying_instanced.def.sc`。

## 6. 材质覆盖

### 6.1 运行时组件

- 用户实体可添加 `BaseColor`、`EmissiveColor` 等组件；注册后自动进入属性布局。
- `addRenderComponents` 时根据材质变体生成所需的属性集合；如果实体没有属性组件，使用材质默认值。

### 6.2 材质覆盖资产

```json
{
  "materialOverrides": [
    {
      "name": "MetalRed",
      "baseMaterial": "Metal",
      "properties": {
        "_BaseColor": [1, 0, 0, 1],
        "_Metallic": 1.0,
        "_Smoothness": 0.8
      }
    }
  ]
}
```

- 加载时生成属性集合；实体保留 `baseMaterial`，覆盖值写成 typed per-instance 组件（与 EG `MaterialOverrideBaker` 一致），不克隆材质、不改变 `MaterialMeshInfo`。
- JSON + CLI 仍可批量导入/导出；`--stats-ui --material-editor` 提供 DebugUI 覆盖编辑。
- 参考：`$EG/Unity.Entities.Graphics/MaterialOverride.cs`、`MaterialOverrideAsset.cs`、`$EG/Editor/MaterialOverrideAssetEditor.cs`、`MaterialOverrideEditor.cs`。

当前实现（2026-11-20）：

- `src/ecs_asset/material_override.*` 读取 `materialOverrides`；校验非空 `name`/`baseMaterial`、唯一 override/property 名称、1–4 分量 number/array 值；`materialOverridesToJson` 可 round-trip。
- 支持 HDRP 五属性：`_BaseColor`/`_EmissiveColor`/`_AlphaCutoff`/`_Metallic`/`_Smoothness`；默认重载下未知属性保留在解析结果中但应用时忽略（对应 EG `GetTypeFromAttrs` 找不到类型时 skip）。
- `validateMaterialOverrides` 校验 `baseMaterial` 存在于 `AssetRegistry`。默认 `applyMaterialOverride` 使用内建五属性 registry；带 `MaterialPropertyRegistry` 的重载按属性名查注册表并写入任意已注册组件，行为对应 EG Baker 的 `GetTypeFromAttrs` + typed component，未注册名称 skip。`clearMaterialOverrideProperties` 同样支持传入 registry 清除自定义组件。
- `ecs_render_smoke --material-overrides=path` 自动启用属性路径，按实体 round-robin 应用覆盖；示例 `config/material_overrides.json`、`config/material_overrides_mixed.json`。
- `saveMaterialOverrides` 支持 JSON 导出；smoke `--material-overrides-out=path` 启动时导出，DebugUI `Save JSON`/`Reload JSON` 支持交互 round-trip。
- DebugUI 编辑面板对应 EG `MaterialOverrideAssetEditor` 的 override 列表和 `MaterialOverrideEditor` 的应用/清除语义：可增删 override、编辑五属性、应用到选中/全部实体或清除。
- 应用后标记 slot `Property | Structural`，走 `extractDirty` + `EcsBatchBuilder::update` + `EcsBatchDrawSource::rebuild`；属性增删通过 batch key/layout 变化迁移并重新生成 GraphicsArchetype、batch 和 instance property layout，不做全量 rebuild。smoke 每帧 `BatchTable::endFrame/collectGarbage` 回收迁移后的空 batch。`--material-overrides-runtime` 用于跳过导入期应用并在 extraction 后验证该路径。
- JSON 属性集不同会产生不同 `propertyLayoutId`；`config/material_overrides_mixed.json` 在 D3D11/Vulkan 均拆成 `ecs_batches=3`，导入期应用与运行时应用的截图一致（`B3217CB9...`）。

## 7. 属性更新与上传

- 修改属性组件必须 `markPropertyDirty`；extraction 只拷贝脏 slot 的属性字节。
- 属性字节按 `InstancePropertyLayout` 打包到实例数据 buffer；同一 batch 的属性流连续。
- 属性流可以：
  - 与 world/prev 一起放在同一实例 stride 中（AoS，适合 attribute）；
  - 或独立 SoA buffer（适合纹理 fallback/批量上传）。
- 第一年用 AoS stride（attribute 需要）；纹理 fallback 用独立 texture。
- 上传复用 `04-batching-gpu-memory.md` 的 `UploadRange` 机制。

当前实现（2026-11-20）：

- 属性模式 `InstanceStore` 使用 256B stride：`i_data0..3` world、`i_data4` 为 16B packed HDRP 属性块；非属性 batch 的 `i_data4..7` 仍是 prevWorld。
- `GraphicsArchetype` 仍维护 SoA `propertyStreams` offset 作为容量/元数据；实际 shader 读取固定 16B attribute。
- 属性 batch 的 `instancePropertyMask` 选择 `ForwardBaseColorInstanced` / `ForwardUnlitBaseColorInstanced`；AlphaClip 材质选择 `Forward(Unlit)PropertyAlphaClipInstanced`。
- GBuffer/deferred 已新增 `GBufferPropertyInstanced` / `GBufferPropertyAlphaClipInstanced`，包括 light-layer fragment 变体；属性 shader 在写入 GBuffer 前应用五属性，alpha pass 使用 property cutoff（缺失时回退材质 cutoff）。
- D107/D110 的 GBuffer lightmap/SH 使用单独的 depth-EQUAL pass，避免修改所有 GBuffer property 变体；deferred 的 lightmap 采样在独立 additive pass 完成，SH ambient 在 `DeferredSHAmbient` 中用 `gbufferLightmap.a=0.5` 选择，ProbesOcclusion/lightmap shadowMask 则由 `GBufferLightmap` 第二附件写入并送入 deferred lighting。D111 起 `RenderScene.lightmapSets` 可提供多个 lightmap Texture2DArray：Forward/GBufferLightmap 按 batch 的 `lightmapSet` 绑定，`DeferredLightmap` 用 `gbufferLightmap.a=1+set` 解码 set；D114 起 `u_pass_lightmapSetParams[8]` 为每个 set 记录 stride/direction/shadowMask，Forward/GBuffer 按 item 上传，DeferredLightmap 按像素 set 选择，因此各 set 不再要求相同布局。D115 起每个 deferred pass 只绑定 8 个 set（`u_pass_lightmapGroupParams` 记录 base/count），超过 8 个唯一 set 时按组重复 additive fullscreen pass，不设 active-set 上限；G-buffer alpha 用 `0.5` 表示 SH、`1+set` 表示 lightmap。D116 起 renderer 按内容 hash 复用未变化 set 的 packed Texture2DArray，只重建新增/变更 set，shader 与 manifest 不变；D117 起 deferred additive pass 只为当前 GBuffer 中实际有 lightmap 写入的 8-set 组调度，空组跳过；D118 起内容 hash 在加载/同步时预计算，renderer 使用已有 hash 做缓存匹配；D119 起同尺寸/格式/层数的 changed set 直接原位更新旧 Texture2DArray；D121 起 color/direction/shadowMask 合并像素在资产加载/同步时预打包，renderer 仅上传；D122/D123 起非 active set 的 GPU Texture2DArray 按 resident budget 做 LRU 驻留，active 时从 packed 数据重建；D124 起首帧/Revision 只上传驻留集，D125 起非 active resident 恢复每帧最多 2 个，D126 起恢复预算可配置并按 LRU 顺序选择，D127 起默认 64 MiB 字节预算，D128 起 fit 场景也按预算分帧恢复，D129 起 pending 恢复帧只增量创建缺失纹理，D130 起无进展恢复暂停重试，D131 输出 resident/pending 字节统计，D132 支持驻留总字节上限，D133 支持重算时 LRU 滞回窗口，D134 支持滞回超时驱逐，D135 在重排时按内容迁移驻留状态，D136 对重复内容 set 复用同一 GPU texture handle，D137 让驻留字节预算按唯一 texture 计数，D138 缓存被驱逐/移除的 packed texture，D139 默认 8 套/64 MiB（0 关闭，LRU 驱逐），D140 运行时收缩/清零下一帧生效，D141 alias handle 不被原位更新覆盖，D142 prepacked 数据用 `bgfx::makeRef` 零拷贝上传，D143 fallback pack 也走 owner 零拷贝，D144 cache 按实际 GPU storage 字节计费，D145 resident 字节统计也优先使用实际 storage，D146 resident 预算选择同样优先实际 storage，D147 按 packed layer hash 跳过未变化 layer 上传。由于 deferred lighting 的 0–15 sampler stage 已满，aux 复用 stage 12 `s_shadowMapPoint`；方向光 PCSS 时跳过 aux，避免占用其 raw depth。D112 起 `SceneStreamer` 为每个 chunk 生成独立 `LightmapSet`，`syncLightmaps` 写入同一 `RenderScene.lightmapSets`；D114 起各 set 可用不同尺寸/格式/direction/shadowMask 布局。
- Prepass 已新增 `PrepassPropertyInstanced`，shadow 已新增 `ShadowPropertyInstanced`；两者只在属性 alpha-clip caster 上选择，使用 `i_data4` 的 BaseColor alpha 与 AlphaCutoff，shadow 的 alpha 计算还包括 base-color texture/factor。
- 非属性 GBuffer 的 `ALPHA_CLIP` 变体现在也会在写入 GBuffer 前按材质 cutoff discard；属性路径不依赖该分支。
- 属性-only 更新写 `instanceOffset + 64` 的 16B raw 区间，`InstanceStore::writeBytes` 按 stride RMW；属性集变化仍通过 `propertyLayoutId` 迁移 batch。
- 属性 batch 不写 prevWorld，`EcsBatchDrawSource` 清除其 MotionVectors pass mask。
- NormalMap/MaskMap/DoubleSided 已进入 property variant：`shader::instancePropertyVariant` 把 normal/mask/double 压成 0..7，`ShaderLibrary` 为 forward lit/alpha、GBuffer/alpha/light-layer 和 prepass alpha 选择对应 fragment；unlit 不需要 normal/mask variant，double-sided 由 no-cull state 处理。
- 属性 Metallic/Smoothness 作为 glTF factor 与 mask texture 的 B/G 通道相乘；BaseColor 仍与 base-color texture 相乘，Emissive 与 emissive texture 相乘。这样纹理存在时属性不会丢失 mask 细节；HDRP 的 mask 分支直接用 mask 替换 `_Metallic/_Smoothness`，与本项目 glTF factor 语义不同。
- 属性路径不再因 normal/mask/double 材质回退普通 pass；property-only 更新、dead slot compaction、shadow/prepass 选择保持原逻辑。
- `ecs_render_smoke` 新增 `--normal-map`、`--mask-map`、`--double-sided`，用 1×1 合成 normal/mask texture 覆盖 property variant；normal 变体双后端一致，mask/alpha 仅有 ≤2 LSB 的双后端浮点差异，deferred 组合双后端一致。
- 尚未实现：自动按材质变体裁剪属性集、forward texture fallback 的 NormalMap/MaskMap/DoubleSided 全变体。MaterialOverride 已可通过自定义 `MaterialPropertyRegistry` 写入任意已注册组件；shader 侧仍须按该属性的 texture texel offset 显式采样，尚无按名称自动生成 shader 绑定。

## 8. 验收

- 单 batch 内 10k 实例，颜色/自发光/裁剪不同：forward/deferred/prepass/shadow 截图正确。
- 属性变体 ≤8 vec4：attribute 路径；9–1,048,576 vec4：纹理 fallback 路径至少正确（已实现 per-batch RGBA32F；≤32 vec4 的双后端截图已覆盖）。
- 属性布局与 shader 生成 offset 一致（单元测试）。
- 材质默认值 + per-instance 覆盖优先级正确（覆盖优先）。
- 属性更新只上传脏区间；静态属性零每帧上传。
- 与 hdrp-bgfx 原有材质路径兼容：无 per-instance 属性时回退到材质 uniform。

## 9. 参考代码

- `$EG/Unity.Entities.Graphics/EntitiesGraphicsSystem.cs:936-1115`：属性注册/映射。
- `$EG/Unity.Entities.Graphics/GraphicsArchetype.cs:40-115`：属性集合/布局。
- `$EG/Unity.Entities.Graphics/BuiltinMaterialProperties/**`：内置属性。
- `$EG/Unity.Entities.Graphics/HDRPMaterialProperties/**`：HDRP 属性。
- `$EG/Unity.Entities.Graphics/MaterialOverride.cs`、`MaterialOverrideAsset.cs`。
- `$HBG/src/render/material/material_system.h/.cpp`：现有材质/uniform。
- `$HBG/src/shader/shader_key.h`、`shader_library.h/.cpp`：变体/程序。
- `$HBG/shaders/passes/forward_instanced.vs.sc`、`varying_instanced.def.sc`。
- `$HBG/config/uniforms/material.idl`、`pass.idl`。
