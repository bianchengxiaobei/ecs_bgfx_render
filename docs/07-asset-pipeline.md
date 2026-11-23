# 07 资产与场景导入

## 1. 输入

- glTF 2.0（cgltf 解析）：meshes/materials/textures/nodes/cameras/lights（`KHR_lights_punctual`）。
- `.hdrp.json` sidecar：现有 hdrp-bgfx 的扩展（材质/灯光/阴影/探针/decal/体积雾）。
- 新增 `.ecs.json` / `.ecsinst`（建议）或扩展 `.hdrp.json`：ECS 实体组、1M 实例、LOD、skin、lightmap、filter、material override。

现有实现参考：

- glTF 节点 → `RenderObject`：`$HBG/src/asset/gltf_loader.cpp:49-54, 459-526`。
- sidecar 解析：`$HBG/src/asset/scene_loader.cpp:1124-1290`。
- `RenderScene` 数据结构：`$HBG/src/render/scene/render_scene.h:34-48`。

## 2. 加载结果

```cpp
struct ImportedScene {
    // 资产
    std::vector<asset::Mesh> meshes;
    std::vector<asset::Material> materials;
    std::vector<asset::ImageAsset> images;
    std::vector<RenderMeshArray> renderMeshArrays;
    std::vector<LightmapSet> lightmaps;
    std::vector<ProbeGrid> probes;

    // 实体
    entt::registry registry;
    ecs::World* world;

    // 渲染器侧的灯光/相机/探针/decal/雾
    std::vector<render::Light> lights;
    std::vector<render::Camera> cameras;
    std::vector<render::Decal> decals;
    std::vector<render::ReflectionProbe> probesRenderer;
    std::vector<render::LocalFogVolume> localFogVolumes;

    // 统计
    uint64_t entityCount;
    uint64_t instanceCount;
};
```

## 3. 1M 实例的 sidecar 设计

### 3.1 为什么不能直接用 glTF 节点

1M 个 glTF node 意味着：

- 文件巨大、解析慢；
- 每个 node 都生成 `RenderObject`，内存与加载时间不可接受；
- 无法表达“同一 mesh/material 的批量实例”。

必须用“实例组 + 二进制变换”表达。

### 3.2 扩展 schema（建议）

```json
{
  "ecs": {
    "instanceGroups": [
      {
        "name": "rocks",
        "mesh": "rock_lod0",
        "material": "rock_mat",
        "submesh": 0,
        "count": 1000000,
        "transforms": "rocks.ecsinst",
        "filter": { "layer": 0, "shadowCasting": "on", "motion": "camera" },
        "lodGroup": "rock_lod",
        "static": true,
        "lightmap": { "index": 0, "st": [1, 1, 0, 0] },
        "probe": { "mode": "blend" },
        "properties": {
          "_BaseColor": { "file": "rocks.colors.bin", "stride": 16 }
        }
      }
    ],
    "prefabs": [],
    "lodGroups": [
      { "name": "rock_lod", "levels": [
        { "mesh": "rock_lod0", "screenRelativeHeight": 0.5 },
        { "mesh": "rock_lod1", "screenRelativeHeight": 0.2 },
        { "mesh": "rock_lod2", "screenRelativeHeight": 0.05 }
      ] }
    ],
    "skins": [],
    "lightmaps": [
      { "name": "lm0", "file": "lightmaps/lm0.png" }
    ],
    "probes": {
      "positions": [[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 1]],
      "sh": [
        [[1, 0, 0, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 0]],
        [[0, 0, 0, 0, 0, 0, 0, 0, 0], [1, 0, 0, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 0]],
        [[0, 0, 0, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 0], [1, 0, 0, 0, 0, 0, 0, 0, 0]],
        [[1, 1, 1, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 0]]
      ],
      "tetrahedra": [[0, 1, 2, 3]]
    }
  }
}
```

规则：

- `mesh`/`material` 引用 glTF 中的名字或 sidecar 定义的名称。
- `transforms` 指向二进制文件，格式见 §3.3。
- `properties` 指向按实例排列的属性二进制（可选）；第一年至少支持 `_BaseColor`/`_EmissiveColor`。
- `static` 决定 `StaticTag`/是否每帧更新；静态 instance group 的 filter motion 在导入时强制为 `Camera`（即使 JSON 写 `object`），对齐 EG `MeshRendererBakingUtility.cs` 的静态处理。`SceneImportOptions::freezeStaticScene` 或导入后调用 `freezeStaticRenderScene`/`freezeStaticLODObjects` 可进一步冻结 bounds/LOD/MV。
- `lodGroup` 引用 sidecar 的 LOD 组；每个实例共享同一 LOD 组。
- `filter` 映射到 `RenderFilterSettings`。
- `lightmap.index` / `lightmap.st` 映射到 `BuiltinMaterialPropertyUnity_LightmapIndex/ST`；索引越界或 `ecs.lightmaps` 为空时报错。当前只加载 color slices，所有 slice 必须同尺寸/同格式（RGBA8 或 RGBA32F）。
- `probe` 支持 `"ambient"`、`"custom"`、`"blend"`、`"off"`，也可写成 `{ "mode": "...", "sh": ... }`。`custom` 必须带 `sh`；`blend` 在导入时按实体位置从 `ecs.probes` 做四面体插值（无 `tetrahedra` 时退化为最近探针）；`ambient` 不写 SH 组件，继续使用全局 ambient。
- `probes.sh` 的每个元素接受 **7/8 个 packed vec4**（`SHAr..SHC`，可选 `ProbesOcclusion`），或 **3×9 Unity `SphericalHarmonicsL2` 系数**（按 `SHCoefficients(SphericalHarmonicsL2)` 规则打包）。`tetrahedra` 可选，索引按 `positions` 顺序。
- 允许 `count` 与 `transforms` 文件长度校验；不匹配直接报错。

### 3.3 `.ecsinst` 二进制格式

建议小端：

```text
Header:
  magic[4] = "ECSI"
  version u32 = 1
  count u32
  stride u32 = 64
  flags u32 (bit0 = hasPrev, bit1 = hasColor, ...)
Records[count]:
  float m00..m33 (16 floats = 64B, column-major)
```

可选扩展：

- `hasPrev`：每记录再加 64B prev matrix；
- `properties`：独立文件，按 `stride` 排列（如 16B color）。

加载：

- 一次性读入内存（1M × 64B = 64MB），或 mmap；
- 批量创建 entt 实体：`registry.create(count)` + 批量 `emplace`；
- 预分配 `RenderWorld` 容量；
- 避免逐个 `create` 导致 sparse set 多次扩容。

### 3.4 兼容 glTF 扩展

可选支持：

- `EXT_mesh_gpu_instancing`：glTF node 上的 `TRANSLATION/ROTATION/SCALE` 属性；cgltf 可能支持，需验证。
- `MSFT_lod`：LOD 组。
- glTF `skins` / `morph targets`：用于变形（见 `08`）。

第一年优先自有 sidecar；glTF 扩展作为补充。

## 4. 导入流水线

```text
1. GltfLoader::load -> RenderScene（mesh/material/image/node/camera/light）
2. SceneLoader::applySidecar -> 现有 hdrp-bgfx 材质/灯光/阴影/探针/decal/雾
3. EcsSceneImporter:
   a. 构建资产表（mesh/material/image/RenderMeshArray）
   b. 解析 ecs sidecar（instanceGroups/prefabs/lod/skin/lightmap/probe）
   c. 批量创建实体（instanceGroups）
   d. 为每个实体添加渲染组件（RenderMeshUtility 等价）
   e. 构建 LOD 组件/参考点
   f. 构建 skin/morph 组件（如有）
   g. 构建 lightmap/SH 组件（如有）
   h. 生成初始 dirty 位图（全部 transform/property/structural）
4. RenderWorld 预分配；首次 extraction 完成上传
5. hdrp-bgfx 的 lights/cameras/probes/decals/fog 直接进入 RenderScene（非实体）
```

### 4.1 资产表

```cpp
struct AssetRegistry {
    std::vector<MeshHandle> meshes;
    std::vector<MaterialHandle> materials;
    std::vector<TextureHandle> textures;
    std::vector<RenderMeshArrayHandle> renderMeshArrays;

    MeshHandle findMesh(std::string_view name);
    MaterialHandle findMaterial(std::string_view name);
    RenderMeshArrayHandle buildRenderMeshArray(span<MeshHandle>, span<MaterialHandle>);
};
```

- 参考 `$EG/Unity.Entities.Graphics/RenderMeshArray.cs:137-465`。
- `RenderMeshArray` 去重：同一组 mesh/material 只建一份；哈希用于版本化。
- hdrp-bgfx 的 `MaterialSystem` 只接受 `RenderScene` 的数组索引；需要扩展为 handle/ID，或保持索引但增加 ECS 材质页。

### 4.2 LOD 导入

- sidecar `lodGroups` → `MeshLODGroupComponent` + `LODRange`/参考点。
- 每个 LOD 级别是一个 mesh/material 组合，实体只引用 LOD 组；渲染时选 LOD 后使用对应 batch。
- 参考：`$EG/Unity.Entities.Graphics/LODGroupBaking.cs:6-34`、`MeshLODComponent.cs`、`LODRequirementsUpdateSystem.cs`。
- glTF `MSFT_lod` 可作为可选输入；第一年 sidecar 优先。

### 4.3 Skin/Morph 导入

- glTF `skins`：joints/inverseBindMatrices；cgltf 提供 `cgltf_skin`。
- 为每个 skin 创建骨骼实体/矩阵缓冲；`SkinnedMeshRendererBaking` 等价逻辑。
- glTF `morph targets`：目标顶点增量 + 权重；第一年限制目标数。
- 参考：`$EG/Unity.Entities.Graphics/SkinnedMeshRendererBaking.cs:16-98`、`Deformations/**`。

### 4.4 Lightmap/Probe 导入

- sidecar `lightmaps[]`：支持 `name/file` 以及可选 `direction`/`shadowMask` 文件；同一 sidecar 内所有条目必须同时提供或同时省略 aux 文件。`LightmapSet` 保存 color/direction/shadowMask 三组 slice，渲染器按 color、direction、shadowMask 顺序打包为单个 Texture2DArray（stride 1/2/3，`u_pass_lightmapParams` 记录 stride 与存在位）。color/direction/shadowMask 参与 forward lit；shadowMask 通过每盏 mixed light 的 `occlusionMaskChannel` 在 shader 中选择，支持 HDRP ShadowMask 模式（动态阴影取 `min`），Distance ShadowMask 未实现。
- sidecar `probes`：当前支持自定义探针位置 + packed/raw SH + 可选 `tetrahedra`；导入时 `blend` 用四面体或最近探针，运行时 `updateBlendProbeEntities` 可在实体移动后重算。
- `custom`/`blend` 写入 `BuiltinMaterialPropertyUnity_SHCoefficients`，由 `instanceGroups[].probe` 生成 `CustomProbeTag`/`BlendProbeTag`；`ambient` 只加 `AmbientProbeTag`，使用全局 ambient。调用 `importInstanceGroup` 时需把 `sidecar.probes` 指针作为最后一个参数传入，否则 `blend` 只加 tag、回退全局 ambient。
- `ecs_asset::importEcsSidecar` 提供文件级入口：解析 sidecar、以 sidecar 目录为 base 加载 `lightmaps`、把每个 group 的相对 `transforms` 路径解析为 `.ecsinst`，再调用 `importInstanceGroup` 并传入 `probes`；`EcsSidecarImportStats` 返回 group/实体/color/direction/shadowMask 层/探针数量。
- 参考：`$EG/Unity.Entities.Graphics/LightMaps.cs`、`RenderMeshBakingContext.cs:13-270`、`Probes/LightProbeUpdateSystem.cs`、`Probes/ManageSHPropertiesSystem.cs`。

## 5. 运行时实体创建 API

对应 `$EG/Unity.Entities.Graphics/RenderMeshUtility.cs:209-241`：

```cpp
entt::entity createRenderable(ecs::World& world,
                              MeshHandle mesh,
                              MaterialHandle material,
                              int submesh,
                              const RenderFilterSettings& filter,
                              const Mat4& transform);
```

要求：

- 一次性添加组件集合（参考 `RenderMeshUtility.cs:136-184`）。
- 批量创建时避免逐个结构变更：先 `create(count)`，再批量 `emplace`。
- 自动设置 `RenderBounds`（mesh local bounds）。
- 自动设置 `LocalToWorldPrevious`（动态实体）。
- 自动分配 RenderWorld slot（延迟到 extraction 或立即分配）。

## 6. 错误处理

| 情况 | 行为 |
|---|---|
| glTF 缺失/解析失败 | 报错并退出；不创建半成品场景 |
| sidecar 引用不存在的 mesh/material | 报错（列出名字），退出 |
| `ecsinst` count/stride 不匹配 | 报错，退出 |
| 实例数超过配置上限 | 报错或截断（必须显式 `--allow-truncate`） |
| 属性文件大小不匹配 | 报错，退出 |
| skin/morph 数据缺失 | 该实体退回静态网格 + 警告 |

## 7. 加载性能目标

- 1M 实例（64B transform）：解析 + 创建实体 + 初始 GPU 上传 ≤ 5 秒（Release，NVMe）。
- 内存峰值 ≤ 2GB（不含贴图）。
- 加载期间不得每实例调用 `bgfx::createBuffer`；批量合并。

## 8. 验收

- 1M 实例 sidecar 能加载，实体数/可见数/批次统计正确。
- 静态/动态标志正确；动态实体的 prevWorld 正常。
- LOD 组切换正确；skin/morph 数据能进入变形系统。
- 资产去重：相同 mesh/material 组合只创建一个 RenderMeshArray。
- 缺失/损坏文件有明确错误；不会崩溃。

## 9. 参考代码

- `$HBG/src/asset/gltf_loader.cpp:49-54, 459-526`
- `$HBG/src/asset/scene_loader.cpp:1124-1290`
- `$HBG/src/render/scene/render_scene.h:34-48`
- `$EG/Unity.Entities.Graphics/RenderMeshUtility.cs:136-241`
- `$EG/Unity.Entities.Graphics/RenderMeshArray.cs:137-465`
- `$EG/Unity.Entities.Graphics/MeshRendererBaking.cs:20-155`
- `$EG/Unity.Entities.Graphics/SkinnedMeshRendererBaking.cs:16-98`
- `$EG/Unity.Entities.Graphics/LODGroupBaking.cs:6-34`
- `$EG/Unity.Entities.Graphics/LightMaps.cs:13-114`

## 10 场景流式加载（T2-05 Phase 1）

- 流式 manifest 使用 `{"chunks":[{"name":"alpha","sidecar":"alpha.ecs.json"}]}`；`loadSceneChunkManifest` 按 manifest 目录解析相对 sidecar，重复 name 拒绝。
- 每个 chunk sidecar 复用既有 `ecs.instanceGroups` / `.ecsinst` 格式；`loadSceneChunkFile` 预加载所有 group 和 blob，`SceneStreamer` 在拥有 ECS World 的线程调用 `importInstanceGroup` 提交。
- `SceneStreamer::requestLoad` 异步解析，`poll` 提交；`release` 按引用计数卸载并销毁 chunk 实体。group 导入失败会回滚本 chunk 已创建实体。
- 限制：mesh/material/texture 仍由场景级 `AssetRegistry` 共享，不随 chunk 释放；chunk 不允许自带 lightmap，`lodGroups` 不随 chunk 流式；异步只做文件预加载，不做优先级/取消任务池。
