# 06 逐实例材质属性与 Shader

## 1. 目标

支持 Entities Graphics 的核心能力：**同一材质/网格的多个实体，可以有不同的材质属性值**（颜色、自发光、裁剪、平滑度等），并在所有 pass（Forward/Deferred/Prepass/Shadow/MotionVectors/Transparent）中正确生效。

## 2. bgfx 约束与方案选择

### 2.1 约束

- 图形阶段没有 storage buffer：`bgfx::setBuffer` 只用于 compute（`$HBG/src/gfx/encoder.cpp:241-268`）。
- 每实例最多 16 个 vec4 attribute（`BGFX_CONFIG_MAX_INSTANCE_DATA_COUNT = 16`，bgfx `config.h:604-606`）。
- 256B / 实例 = world(64) + prevWorld(64) + 128B 属性。
- 需要更大属性集时，只能在顶点着色器用纹理 `texelFetch`（`InstanceDataTexture`）或拆分 draw。

### 2.2 方案

| 属性规模 | 方案 |
|---|---|
| ≤ 8 vec4（32 floats） | 打进实例 vertex attributes（首选） |
| > 8 vec4 | 额外属性走 `InstanceDataTexture`（RGBA32F 2D，按实例索引 texelFetch） |
| 极端情况 | 按属性布局拆 batch/draw；第二年再优化 |

第一年要求：

- 内置常用属性全部走 attribute；
- 自定义属性 ≤32 floats 走 attribute；
- 超出时走纹理 fallback（至少能跑通，不要求最优）。

参考 EG 的 `MetadataValue` 机制（`$EG/Unity.Entities.Graphics/EntitiesGraphicsSystem.cs:2139-2149`）与 `GraphicsArchetype`（`GraphicsArchetype.cs:40-115`）：EG 用结构化 buffer + metadata 寻址；本项目用“变体专用 attribute 布局 + uniform 常量 + 可选纹理”达到行为等价。

## 3. 属性注册

### 3.1 注册表

```cpp
struct MaterialPropertyInfo {
    uint32_t nameId;       // 等价 Shader.PropertyToID
    std::string name;
    uint16_t cpuSize;
    uint16_t gpuSize;
    uint32_t typeId;
    uint32_t flags;        // builtin/custom/perInstance
};

class MaterialPropertyRegistry {
public:
    template <typename T>
    void registerProperty(std::string_view name, uint16_t gpuSize);
    const MaterialPropertyInfo* find(uint32_t typeId) const;
    const MaterialPropertyInfo* findByName(std::string_view) const;
    uint32_t layoutFor(std::span<const uint32_t> typeIds) const;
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
| `unity_LightmapST` | `lightmapST` | per-instance |
| `unity_DynamicLightmapST` | `dynamicLightmapST` | per-instance |
| `unity_LightmapIndex` | `lightmapIndex` | per-instance |
| `unity_LODFade` | `lodFade` | per-instance |
| `unity_SpecCube0_HDR` | 全局/材质 | 环境反射 |
| `unity_ProbeVolumeParams/Min/SizeInv/WorldToObject` | 全局/材质 | 探针体积（T2） |
| `unity_ProbesOcclusion` | per-instance/全局 | 探针遮蔽 |
| `unity_SHCoefficients` | `sh[7]` | per-instance SH |

参考：`$EG/Unity.Entities.Graphics/BuiltinMaterialProperties/**`、`BuiltinMaterialPropertyUnity_SHCoefficientsAuthoring.cs`、`LightMaps.cs`。

### 3.3 HDRP 属性组件映射

第一年实现与 hdrp-bgfx 材质匹配的常用属性（不追求 URP）：

| 组件 | 属性名 | GPU 大小 | 映射 |
|---|---|---|---|
| `HDRPMaterialPropertyBaseColor` | `_BaseColor` | 16 | `MaterialUniforms.baseColorFactor` 覆盖 |
| `HDRPMaterialPropertyEmissiveColor` | `_EmissiveColor` | 12/16 | `emissiveFactor` |
| `HDRPMaterialPropertyAlphaCutoff` | `_AlphaCutoff` | 4 | `metallicRoughness.w` |
| `HDRPMaterialPropertyMetallic` | `_Metallic` | 4 | `metallicRoughness.x` |
| `HDRPMaterialPropertySmoothness` | `_Smoothness` | 4 | `metallicRoughness.y` |
| `HDRPMaterialPropertyAORemapMin/Max` | `_AORemapMin/Max` | 8 | 近似/映射 |
| `HDRPMaterialPropertySpecularColor` | `_SpecularColor` | 16 | 扩展材质 uniform |
| `HDRPMaterialPropertyThickness` | `_Thickness` | 4 | 扩展材质 uniform（若有） |
| `HDRPMaterialPropertyDiffusionProfileHash` | `_DiffusionProfileHash` | 4 | 扩展（若有） |
| `HDRPMaterialPropertyUnlitColor` | `_UnlitColor` | 16 | unlit 材质 |

参考：`$EG/Unity.Entities.Graphics/HDRPMaterialProperties/**`、`URPMaterialProperties/**`（URP 不实现）。

hdrp-bgfx 当前材质 uniform 只有 `baseColorFactor/metallicRoughness/emissiveFactor`（`$HBG/config/uniforms/material.idl:1-5`）。需要扩展材质 uniform 或把 per-instance 属性单独传给 shader。

## 4. 属性布局

### 4.1 每材质变体

```cpp
struct InstancePropertyLayout {
    uint32_t layoutId;
    uint16_t attributeVec4Count;  // 0..8
    uint16_t textureTexelCount;   // 0 = 不用纹理
    std::array<uint16_t, 16> offsets; // 每个属性在 attribute/texture 的偏移
};
```

- 只包含该材质 shader 实际使用的属性（类似 EG 的 shader 声明属性集）。
- 属性按 nameId 排序，保证 layoutId 稳定。
- `layoutId` 进入 `BatchKey`，不同布局不能合批。

### 4.2 attribute 打包

- 每个 vec4 属性占 1 个 attribute；float/int 可以打包到同一个 vec4（需要 shader 约定）。
- 第一年按“一个属性一个 vec4 或按自然大小”简化；不足 4 字节的属性可以合并，但必须生成一致布局。
- 属性顺序固定：`props[0..7]`；shader 通过编译期/生成的头文件知道每个属性在哪个 vec4/分量。

### 4.3 纹理 fallback

```cpp
struct InstanceDataTexture {
    gfx::TextureHandle texture; // RGBA32F
    uint16_t texelsPerInstance;
    uint16_t width;             // texel 数
    uint32_t instanceCount;
};
```

- 每实例 N 个 texel；shader `texelFetch(u_instanceData, ivec2(instanceIndex*N + i, 0), 0)`。
- 与 attribute 布局可以混合：常用属性走 attribute，剩余走纹理。
- 更新：脏区间上传（`bgfx::updateTexture2D`）；第一年可整块重传（如果属性变化少）。

## 5. Shader 生成与变体

### 5.1 变体

`ProgramKey` 扩展：

```cpp
struct ProgramKey {
    PassId pass;
    uint64_t materialKey;   // 现有 MaterialVariant 位
    uint64_t pipelineKey;   // 现有 light-list/light-layers 位
    uint32_t propertyLayoutId; // 新增
};
```

对应 hdrp-bgfx `$HBG/src/shader/shader_key.h:115-130`。

新增 PassId（第一年至少）：

```text
ForwardInstancedProps
ForwardUnlit
ForwardUnlitInstanced
PrepassInstanced
GBufferInstanced
MotionVectorsInstanced
ShadowInstancedProps   // 若 shadow 需要属性（alpha clip）
Picking
OcclusionCull
```

### 5.2 属性声明

方式 A（推荐）：**IDL/代码生成**。

- 在 `config/uniforms/instance_properties.idl`（新）声明属性组；`idl_gen.py` 生成：
  - C++ 布局表；
  - shader 头 `shaders/include/generated/instance_properties.sc`；
  - 属性 offset 常量。
- 每个材质变体只 include 它需要的属性声明（或使用 `#ifdef`）。

方式 B：手写 shader include + 约定 offset。适合第一年快速验证，但后期难维护。

要求：

- shader 中每个 per-instance 属性必须能通过生成的宏/函数访问，例如：
  ```hlsl
  #include "instance_properties.sc"
  vec4 baseColor = hbgInstanceProperty_BaseColor(i_data4, i_data5);
  ```
- 生成的代码必须与 C++ 的 `InstancePropertyLayout` 一致；单元测试校验 offset 表。

### 5.3 现有 hdrp-bgfx shader 修改

- `forward_instanced.vs.sc`：当前只有 world（`i_data0..3`）；扩展为 `i_data0..7`（world + 属性）或分离属性 attribute。
- `varying_instanced.def.sc`：增加 `i_data4..i_data7`（TEXCOORD27..24）；注意 bgfx 实例属性从 TEXCOORD31 向下。
- `prepass`/`gbuffer`/`motion_vectors`/`shadowcaster`：新增 instanced VS 变体。
- `forward.fs.sc` / `lighting/*.sc`：把材质 uniform 读取替换为“per-instance 属性优先，回退材质 uniform”；
  - 例如 `surfaceData.baseColor` 使用 per-instance `_BaseColor` 如果存在，否则材质值。
- `common/common.sc` / `material/surface_data.sc`：增加属性读取 helper。
- `picking`：新增 entity ID 输出。
- `occlusion`：新增 Hi-Z compute（见 `09`）。
- 变形：新增 compute deformation + shader vertex 读取（见 `08`）。

参考现有 instanced VS：`$HBG/shaders/passes/forward_instanced.vs.sc:1-22`、`shadowcaster_instanced.vs.sc`、`varying_instanced.def.sc`。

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

- 加载时生成属性布局/材质变体；实体通过 `MaterialMeshInfo.material` 指向覆盖材质。
- 第一年用 JSON + 命令行；DebugUI 只读/简单编辑。
- 参考：`$EG/Unity.Entities.Graphics/MaterialOverride.cs`、`MaterialOverrideAsset.cs`、`$EG/Editor/MaterialOverrideAssetEditor.cs`。

## 7. 属性更新与上传

- 修改属性组件必须 `markPropertyDirty`；extraction 只拷贝脏 slot 的属性字节。
- 属性字节按 `InstancePropertyLayout` 打包到实例数据 buffer；同一 batch 的属性流连续。
- 属性流可以：
  - 与 world/prev 一起放在同一实例 stride 中（AoS，适合 attribute）；
  - 或独立 SoA buffer（适合纹理 fallback/批量上传）。
- 第一年用 AoS stride（attribute 需要）；纹理 fallback 用独立 texture。
- 上传复用 `04-batching-gpu-memory.md` 的 `UploadRange` 机制。

## 8. 验收

- 单 batch 内 10k 实例，颜色/自发光/裁剪不同：forward/deferred/prepass/shadow 截图正确。
- 属性变体 ≤8 vec4：attribute 路径；9–32 vec4：纹理 fallback 路径至少正确。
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
