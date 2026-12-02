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
      { "name": "rock_lod", "size": 2.0, "referencePoint": [0, 1, 0], "levels": [
        { "mesh": "rock_lod0", "material": "rock_mat", "screenRelativeHeight": 0.5 },
        { "mesh": "rock_lod1", "material": "rock_mat", "screenRelativeHeight": 0.2 },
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

- `mesh`/`material` 引用 glTF 中的名字或 sidecar 定义的名称。流式 chunk 可用 `assetPacks` 声明 chunk-owned glTF；实例组优先解析 pack 内同名 mesh/material，再回退场景级资产。
- `transforms` 指向二进制文件，格式见 §3.3。
- `properties` 指向按实例排列的属性二进制（可选）；第一年至少支持 `_BaseColor`/`_EmissiveColor`。
- `static` 决定 `StaticTag`/是否每帧更新；静态 instance group 的 filter motion 在导入时强制为 `Camera`（即使 JSON 写 `object`），对齐 EG `MeshRendererBakingUtility.cs` 的静态处理。`SceneImportOptions::freezeStaticScene` 或导入后调用 `freezeStaticRenderScene`/`freezeStaticLODObjects` 可进一步冻结 bounds/LOD/MV。
- `lodGroup` 引用 sidecar 的 LOD 组；每个实例共享同一 LOD 组。LOD 组可位于场景级 sidecar，也可由流式 chunk 自带（`SceneChunk.lodGroups`）并引用 chunk asset pack 内的 mesh/material。`size` 是 LOD 组的世界空间尺寸（默认 1），距离按 `size / screenRelativeHeight` 计算；每级 `material` 可省略，省略时继承实例组的 material。
- `filter` 映射到 `RenderFilterSettings`。
- `lightmap.index` / `lightmap.st` 映射到 `BuiltinMaterialPropertyUnity_LightmapIndex/ST`；索引越界或 `ecs.lightmaps` 为空时报错。当前只加载 color slices，所有 slice 必须同尺寸/同格式（RGBA8 或 RGBA32F）。
- `probe` 支持 `"ambient"`、`"custom"`、`"blend"`、`"proxyVolume"`、`"off"`，也可写成 `{ "mode": "...", "sh": ..., "volume": ... }`。`custom` 必须带 `sh`；`blend` 在导入时按实体位置从 `ecs.probes` 做四面体插值（无 `tetrahedra` 时退化为最近探针）；`proxyVolume` 必须带 `volume`，引用 `ecs.probeVolumes[]` 的 name，并按实体位置做 AABB 三线性 SH 插值；`ambient` 不写 SH 组件，继续使用全局 ambient。
- `probes.sh` 的每个元素接受 **7/8 个 packed vec4**（`SHAr..SHC`，可选 `ProbesOcclusion`），或 **3×9 Unity `SphericalHarmonicsL2` 系数**（按 `SHCoefficients(SphericalHarmonicsL2)` 规则打包）。`tetrahedra` 可选，索引按 `positions` 顺序。
- `probeVolumes[]` 用世界空间 AABB + 整数网格表达 LPPV：`name`、`min[3]`、`max[3]`、`resolution[3]`、`sh`（数量必须为 `resolution.x * resolution.y * resolution.z`，每个元素同样接受 7/8 packed vec4 或 3×9 raw SH）。网格按 x 最快、再 y、再 z 展平；越界位置 clamp 到 AABB；`resolution=1` 的轴退化为该轴单一采样。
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

- sidecar `lodGroups` → 一个非渲染 group 实体 + 每个 LOD 级一组渲染实体；group 实体保存 `MeshLODGroupComponent`（最多 8 个距离、`localReferencePoint`）和 `LODGroupWorldReferencePoint`。
- 每个 LOD 级包含 `mesh`、可选 `material`、`screenRelativeHeight`；距离按 `size / screenRelativeHeight` 计算。实例组引用 `lodGroup` 后，导入器按级复制实例 blob，并为每个实例写 `MeshLODComponent{Group, LODMask = 1 << level}`、`LODRange`、`LODWorldReferencePoint` 和 root LOD 组件。渲染时由现有 LOD culling 只保留当前级 batch。
- LOD 级 mesh/material 先查 chunk asset pack 的本地名，再回退场景级资产；所有级的资源都进入 chunk lease，chunk 卸载时 group 与各级实体、资源租约一起释放。
- 参考：`$EG/Unity.Entities.Graphics/LODGroupBaking.cs:10-37`（最多 8 级、距离、reference point）、`MeshRendererBakingUtility.cs:18-24/133-143/196-207`（`MeshLODComponent` mask）、`LODRequirementsUpdateSystem.cs:49-98/205-248/253-320`（`LODRange`/root range/参考点）。
- 限制：只做单层 LOD，不实现 deep HLOD（EG 对 deep HLOD 亦抛 `NotImplementedException`）；`size` 是世界空间尺寸，不额外乘 group transform scale；流式实例的 LOD 距离使用实例平移参考点，而非共享 group reference。glTF `MSFT_lod` 仍未接；sidecar 优先。

### 4.3 Skin/Morph 导入

- glTF `skins`：joints/inverseBindMatrices；cgltf 提供 `cgltf_skin`。
- 为每个 skin 创建骨骼实体/矩阵缓冲；`SkinnedMeshRendererBaking` 等价逻辑。
- glTF `morph targets`：目标顶点增量 + 权重；第一年限制目标数。
- 参考：`$EG/Unity.Entities.Graphics/SkinnedMeshRendererBaking.cs:16-98`、`Deformations/**`。

### 4.4 Lightmap/Probe 导入

- sidecar `lightmaps[]`：支持 `name/file` 以及可选 `direction`/`shadowMask` 文件；同一 sidecar 内所有条目必须同时提供或同时省略 aux 文件。`LightmapSet` 保存 color/direction/shadowMask 三组 slice，渲染器按 color、direction、shadowMask 顺序打包为单个 Texture2DArray（stride 1/2/3，`u_pass_lightmapParams` 记录 stride 与存在位）。color/direction/shadowMask 参与 forward lit；shadowMask 通过每盏 mixed light 的 `occlusionMaskChannel` 在 shader 中选择，`shadowMaskMode` 支持 `shadowMask`（动态阴影取 `min`）与 `distanceShadowMask`（动态阴影按 shadowDimmer 与静态 mask 混合）。当前距离模式只重编了 lightmap forward 的 shader 二进制，其他消费者待全量 shader build。
- sidecar `probes`：当前支持自定义探针位置 + packed/raw SH + 可选 `tetrahedra`；导入时 `blend` 用四面体或最近探针，运行时 `updateBlendProbeEntities` 可在实体移动后重算。
- sidecar `probeVolumes`（T2-02 LPPV Phase 1）：每个 volume 是 AABB + 非均匀 SH 网格；`probe.mode="proxyVolume"` 的 group 在导入时按实例原点三线性采样，写入 `unity_SHCoefficients` 和 `ProxyVolumeProbeTag`。动态实体可由 `updateProxyVolumeProbeEntities` 重新采样；当前不是 HDRP 的 per-pixel `unity_ProbeVolumeSH` 3D texture 路径。
- `custom`/`blend`/`proxyVolume` 写入 `BuiltinMaterialPropertyUnity_SHCoefficients`，由 `instanceGroups[].probe` 生成 `CustomProbeTag`/`BlendProbeTag`/`ProxyVolumeProbeTag`；`ambient` 只加 `AmbientProbeTag`，使用全局 ambient。调用 `importInstanceGroup` 时需把 `sidecar.probes` 与 `sidecar.probeVolumes` 指针传入，否则 `blend` 只加 tag、`proxyVolume` 直接报错。
- `ecs_asset::importEcsSidecar` 提供文件级入口：解析 sidecar、以 sidecar 目录为 base 加载 `lightmaps`、把每个 group 的相对 `transforms` 路径解析为 `.ecsinst`，再调用 `importInstanceGroup` 并传入 `probes`/`probeVolumes`；`EcsSidecarImportStats` 返回 group/实体/color/direction/shadowMask 层/探针/volume probe 数量。
- 参考：`$EG/Unity.Entities.Graphics/LightMaps.cs`、`RenderMeshBakingContext.cs:13-270`、`Probes/LightProbeUpdateSystem.cs`、`Probes/ManageSHPropertiesSystem.cs`、`EntitiesGraphicsConversion.cs:37-44`（LPPV companion）；HDRP `BuiltinGIUtilities.hlsl:108-126`、core RP `EntityLighting.hlsl:42-64`（LPPV SH4 采样）。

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

## 10 场景流式加载（T2-05 Phase 1/2A/2B/2C/2D/2E/2F/2G/2H/2I/2J/2K）

- 流式 manifest 使用 `{"chunks":[{"name":"alpha","sidecar":"alpha.ecs.json"}]}`；`loadSceneChunkManifest` 按 manifest 目录解析相对 sidecar，重复 name 拒绝。
- 每个 chunk sidecar 复用既有 `ecs.instanceGroups` / `.ecsinst` 格式；`loadSceneChunkFile` 预加载所有 group 和 blob，`SceneStreamer` 在拥有 ECS World 的线程调用 `importInstanceGroup` 提交。
- `SceneStreamer::requestLoad` 按 priority 进入有界异步 worker 池，`poll` 在拥有 ECS World 的线程提交；`release` 按引用计数卸载并销毁 chunk 实体。最后一个引用在 `Loading` 时释放、或显式 `cancelLoad`，会立即移除 pending 任务并丢弃 active 任务结果。group 导入失败会回滚本 chunk 已创建实体。
- `AssetRegistry` 对 mesh/material/image/skin 维护引用计数；`SceneStreamer` 按 chunk 收集并去重 mesh/material/material image 引用，导入成功后 acquire，实体销毁后 release。重复加载同一 chunk 不重复持有资产；失败路径不改变引用。未知 image 引用在提交前拒绝。
- sidecar 可声明 `ecs.assetPacks: [{ "name": "rocks", "gltf": "rocks.gltf" }]`；worker 用 `asset::GltfLoader` 解析，提交时以 `chunk#generation/pack/name` 前缀注册 image/mesh/material。实例组优先使用 chunk 本地 mesh/material 名，再回退场景级资产；同一 chunk 名缓存已导入句柄，release 后重载复用；缓存同时记录 glTF source/sourceVersion 和场景资产名 signature。sourceVersion 覆盖 glTF 文件及 JSON 中外部 `buffers[].uri`/`images[].uri` 的文件路径、大小和时间戳；source 或依赖变化时先释放旧 cache owner 再重新导入。
- 运行时同步（Phase 2C/2D/2G）：`EcsRenderSceneBridge::sync` 在资产集合变化或引用归零时重建紧凑的 image/material 映射（并重映射材质的纹理引用与 mesh view 的 material 索引）；`RenderScene` 同时输出稳定 `imageIds/materialIds/meshIds`。`ForwardRenderer::render` 调用增量版 `MaterialSystem::sync`：按稳定 ID 复用仍存活的 GPU mesh/material/纹理，仅销毁消失的资源并创建新增资源，不再因 `assetRevision` 变化整组重传。
- 最后一个 chunk 引用释放（或加载失败/取消）时，`SceneStreamer` 保留 dormant cache 但释放 pack 的 scene-owner 引用；下一次 bridge sync 看到 refcount 0 后压缩 `RenderScene`，renderer 随之释放旧 GPU 资源。cache 命中时重新 acquire 同一批句柄；`evictAssetPack` 清除 dormant cache 并按句柄 unregister CPU payload/name；`SceneStreamer` 析构释放并 unregister 全部 cache。
- chunk-owned LOD（Phase 2H）：`SceneChunk.lodGroups` 随 chunk 解析，提交时为每个 group 创建一个非渲染 group 实体，并为每个 `instanceGroups[].lodGroup` 按级展开渲染实体；group/子实体都属于 chunk owner，卸载、失败回滚和析构都会销毁。LOD 级资源纳入同一 lease 集合，`SceneStreamerStats.lodGroups` 记录 live group 数。
- chunk-owned lightmap（Phase 2I/2L/2M）：`SceneChunk.lightmaps` 在 worker 内按 chunk sidecar 目录加载；每个 chunk 保留独立 `LightmapSet`，尺寸/格式/direction/shadowMask 布局均可不同，实例 `lightmapSet` 指向该 chunk 的 set、`lightmapIndex` 保持 chunk 内局部层号。D113 参考 EG `RenderMeshBakingContext` 的 `LightMapKey`/`m_LightMapArrayCache`，按 color/direction/shadowMask 内容 hash + 逐层内容比较去重并维护引用计数；D118 把 hash 预计算到 `LightmapSet::contentHash`，加载/同步时复用；D119 对同尺寸/格式/层数的 changed set 原位更新旧 Texture2DArray；D121 在 worker 加载/同步时预打包合并像素并共享 packed 数据；D122/D123/D124/D125/D126/D127/D128/D129/D130/D131/D132/D133/D134/D135 在 draw list 后按 active set + LRU 动态驻留 GPU 纹理，首帧/Revision 只上传 resident set，非 active resident 恢复分帧且按 LRU 顺序/个数/字节预算恢复，inactive set 仅保留 packed 数据。D114 在 `Pass` uniform 中增加 `lightmapSetParams[8]`（stride/hasDirections/hasShadowMask），deferred 按 G-buffer set 选择；forward/GBuffer 按 item set 上传参数，因此不同 set 可有不同布局。D115 移除 active-set 上限，renderer 保留全部 set；G-buffer alpha 用 `1+set`（SH 为 `0.5`），deferred 每 8 个 set 一组重复 additive fullscreen pass，等价实现 per-array material split，不复制材质/像素。卸载或失败回滚时删除对应 set，对仍存活 chunk 的 `lightmapSet > removed` 执行 `LightmapIndex.y -= 1` + `registry.patch`，保证 per-instance 属性重新上传。`SceneStreamerStats` 记录 `lightmapChunks/lightmapSets/lightmapLayers/lightmapDirectionLayers/lightmapShadowMaskLayers`。参考 EG `LightMaps.cs:13-114`（每个 `LightMaps` 组合 color/direction/shadowMask 数组）与 `RenderMeshBakingContext.cs:131-187/200-253`（按内容 hash 去重、分配 lightmap index、按 `LightMaps` + flags 复用 lightmapped material）；本项目保留 per-chunk set，D113 已按内容 hash 去重共享，D136 对重复内容 set 的 packed GPU texture 共享 handle，D137 让驻留预算按唯一 texture 字节计数，D138 把被驱逐/移除的 packed texture 按内容 key 放入 dormant cache，D139 默认 8 套/64 MiB 并保留 0 关闭/LRU 驱逐，D140 运行时收缩/清零预算下一帧生效，D141 让 D119 原位更新跳过仍被 exact-reuse/alias 引用的 handle，D142 对 prepacked 数据用 `bgfx::makeRef` 零拷贝上传，D143 fallback pack 也使用 owner 零拷贝，D144 cache 按实际 GPU storage 字节计费，D145 resident 字节统计也优先使用实际 storage，D146 resident 预算选择同样优先实际 storage，D147 按 packed layer hash 只上传变化 layer。
- `EcsRenderSceneBridge::syncLightmaps(streamer)` 把 `streamer.lightmapSets()` 与 `lightmapRevision` 写入 `RenderScene.lightmapSets`；`ForwardRenderer::render` 检测 revision 变化后使用预计算内容 hash 复用未变化 set、只为新增/变更 set 重建或原位更新 packed Texture2DArray（D116/D118/D119），并直接上传 D121 预打包像素；D122 在 build draw list 后释放非 active set、active set 缺失时重建；deferred 每帧只调度实际有可见 lightmap 写入的 8-set 组（D117）。因此 chunk 变更后必须调用 bridge 的 lightmap 同步（smoke 与测试均覆盖），否则实例索引与 GPU 数组会不一致。
- 异步优先级/取消池（Phase 2J）：新增 `src/ecs_asset/priority_task_pool.*`，worker loop 沿用现有 `ParallelExecutor` 的 condition_variable + join 模式；`SceneStreamerOptions.workerCount` 控制有界 worker（0 为自动 1–4），`requestLoad(desc, priority)` 按高 priority 优先、同 priority FIFO，重复请求可提升 pending 优先级，`setLoadPriority` 可对 pending 任务显式改级。`PriorityTaskPool` 取消 pending 会立即出队，运行中的任务不中断文件 IO，只由 `SceneStreamer` 丢弃结果；`cancelLoad` 强制取消并移除 entry，`release` 到 0 时也会取消 `Loading` entry。`SceneStreamerStats` 增加 `queuedLoads/activeLoads`。
- 精确 unregister（Phase 2K）：`AssetRegistry` 新增按句柄 `unregister`，仅接受 refcount 0 的 mesh/material/image/skin；成功后清除 payload、name 和 name lookup，`is*Registered` 变为 false，`*AssetId` 返回 0，`stats()` 只统计仍注册的资产。槽位数组和旧句柄不复用，避免外部 `MeshHandle`/stable ID 失效；GPU 仍由 `EcsRenderSceneBridge`/`MaterialSystem` 按稳定 ID 增量释放。`SceneStreamer` 在 `evictAssetPack`、cache invalidation、pack 导入失败和析构时调用该路径。
- 限制：无 `assetPacks` 时 mesh/material/texture 仍由场景级 `AssetRegistry` 共享；不调用 `evictAssetPack` 时 dormant CPU 句柄映射保留；unregister 只退休句柄并释放 payload，不压缩槽位数组，也不做槽位复用；chunk lightmap 使用 per-chunk `LightmapSet`，相同内容已由 D113 按 hash 去重并共享；D114 已通过 per-set metadata 支持不同 direction/shadowMask 布局和尺寸/格式；D115 已按 per-array 分组支持超过 8 个 active set，D116 在同内容 set 上跨 revision 复用 GPU Texture2DArray，D117 跳过无可见 lightmap 的 deferred 组，D118 在加载/同步时预计算内容 hash、renderer 只回退计算未预计算 set，D119 对同 shape 的 changed set 原位更新纹理、无匹配才重建，D121 在加载/同步/流式 worker 内预打包像素、renderer 仅上传，D122/D123 默认 budget 32、按 LRU 保留最近活跃 inactive set 且 active 超预算仍全部驻留，D124 首帧/Revision 只上传 resident set，D125 非 active resident 每帧最多恢复 2 个，D126 恢复预算可配置并按 LRU 顺序，D127 默认 64 MiB 字节预算，D128 fit 场景也分帧恢复，D129 恢复帧只增量创建缺失纹理，D130 对无进展恢复暂停重试，D131 统计 resident/pending 逻辑字节，D132 支持驻留总字节上限，D133 支持重算时 LRU 滞回窗口，D134 支持滞回超时驱逐，D135 在 revision/reorder 时按内容 hash 迁移驻留状态，D136 对重复内容 set 复用同一 GPU texture handle 并按 handle 去重释放，D137 让 resident/pending 字节统计按唯一 texture 计数，D138 dormant GPU texture cache 跨 active 切换复用，D139 默认 8 套/64 MiB（D140 运行时收缩/清零，D141 alias handle 更新保护，D142 prepacked 数据零拷贝上传，D143 fallback pack 零拷贝，D144 cache 按实际 GPU storage 字节计费，D145 resident 字节统计优先实际 storage，D146 resident 预算也优先实际 storage，D147 逐 layer 跳过未变化上传，0 关闭、额外占显存），组内仍有可见 set 时整组额外一个 additive fullscreen pass；LOD 只支持单层 group，且所有级随 chunk 驻留（不做当前级按需流式）；异步 worker 只做文件预加载/解析，取消不中断已运行任务。
