# 01 代码参考地图

实现时每个任务都必须能从本文件找到对应的 Entities Graphics / hdrp-bgfx 代码。行号以基线为准：

- `$EG = E:\Learn\com.unity.entities.graphics`
- `$HBG = E:\Learn\hdrp-bgfx`（commit `5e74621`，工作区有未提交改动）

---

## A. Entities Graphics 运行时

### A1. 批处理与系统主循环

| 文件 | 关键行 | 职责 | 本项目对应 |
|---|---|---|---|
| `$EG/Unity.Entities.Graphics/EntitiesGraphicsSystem.cs` | 90-170 | `NamedPropertyMapping`、调参常量、`BatchCreateInfo`、`BRGRenderMeshArray` | `ecs_render/batch_key.h`、`render_mesh_array.h` |
| 同上 | 276-604 | `RegisterMaterialsAndMeshesSystem`：把 `RenderMeshArray` 的 Material/Mesh 注册到 BRG，版本化、注销 | `ecs_asset/asset_registry.*`、`ecs_render/batch_table.*` |
| 同上 | 614-616 | `EntitiesGraphicsSystem` 声明与系统属性（Presentation、UpdateAfter） | `ecs_render/render_system.*` |
| 同上 | 821-1016 | `OnCreate`：BRG、GraphicsBuffer、SparseUploader、HeapAllocator、属性注册、错误/加载/拾取材质 | `ecs_render/render_system.cpp` |
| 同上 | 1018-1115 | 常量缓冲/SSBO 模式、`RegisterMaterialPropertyType`、`InitializeMaterialProperties` | `ecs_render/material_properties.*` |
| 同上 | 1120-1191 | `OnDestroy`、`UpdateFilterSettings`、`MakeFilterSettings` | `ecs_render/render_system.cpp` |
| 同上 | 1193-1246 | `OnUpdate` 主流程：完成旧 Job、更新 filter、`UpdateEntitiesGraphicsBatches`、EndUpdate | `ecs_render/frame.cpp` |
| 同上 | 1343-1392 | Picking/SelectionOutline 的 include/exclude 过滤；`:1359-1373` 区分 picking 空 include=未启用、selection outline 空 include=全部拒绝 | `render/culling/draw_source.h`、`ecs_render/ecs_batch_draw_source.*`、`ForwardRenderer` picking/selection |
| `$HDRP/Editor/Material/BRGPicking.shader`、`Runtime/ShaderLibrary/PickingSpaceTransforms.hlsl` | 20-78、99-110 | `ScenePickingPass` 输出 `unity_SelectionID`；picking 使用自定义/非 jitter VP | `shaders/passes/picking.*`、`ForwardRenderer::renderPickingPass` |
| `$HDRP/Runtime/Material/Lit/Lit.shader`、`Lit/LitData.hlsl`、`Runtime/RenderPipeline/ShaderPass/ShaderPassDepthOnly.hlsl` | Lit 354-390；LitData 238-247；DepthOnly 113-114 | ScenePickingPass 复用 depth-only 与 alpha test；base map alpha × `_BaseColor.a` 按 `_AlphaCutoff` discard 后输出 selection ID | `shaders/passes/picking_alpha.*`、`EcsBatchBuilder::readPickInstanceProperties`、`EcsPickInstance` alpha 字段 |
| 本项目 D49/D71 | `ForwardRenderer::renderPickingPass` | 可选按 mesh/index range/material 合并 ID draw；每实例 world + ID + alpha threshold 走 instance data | `shaders/passes/picking_instanced.*`、`picking_alpha_instanced.*`、`--pick-instancing` |
| 同上 | 1394-1653 | `OnPerformCulling`：LOD → 视锥 → 遮挡 → DrawCommand 作业链 | `ecs_render/culling_pipeline.*` |
| 同上 | 1699-1927 | `UpdateAllBatches`：分类新 chunk、更新旧 chunk、GPU upload、flags、global AABB | `ecs_render/frame.cpp`、`dirty_tracker.*` |
| 同上 | 1929-1967 | `UpdateGlobalAABB`、上传尺寸统计 | `ecs_render/culling_pipeline.*` |
| 同上 | 1969-2026 | 未引用 batch 的 GC、`RemoveBatch` | `ecs_render/batch_table.*` |
| 同上 | 2028-2132 | `CreateBatchCreateInfo`、`AddNewChunks`：按 GraphicsArchetype 合批、容量上限 | `ecs_render/batch_table.*` |
| 同上 | 2134-2253 | `CreateMetadataValue`、`AddNewBatch`：SoA 属性流、16 对齐、GPU 分配、Batch 创建 | `ecs_render/batch_table.*`、`gpu_allocator.*` |
| 同上 | 2256-2333 | `SetBatchChunkData`、`ComputeCullingFlags` | `ecs_render/batch_table.*` |
| 同上 | 2335-2450 | `UploadAllBlits`、`CompleteJobs`、`StartUpdate`、`UpdateBatchBufferHandles`、`EndUpdate` | `ecs_render/upload.*` |
| 同上 | 2465-2500 | `RegisterMaterial/Mesh/Unregister` 公共 API | `ecs_render/asset_registration.*` |

### A2. 增量更新与 chunk 数据

| 文件 | 关键行 | 职责 | 对应 |
|---|---|---|---|
| `$EG/Unity.Entities.Graphics/EntitiesGraphicsChunkUpdate.cs` | 15-219 | `EntitiesGraphicsChunkUpdater`：逐属性 `DidChange/DidOrderChange`、生成 `GpuUploadOperation`、AABB | `ecs_render/dirty_tracker.*`、`upload.*` |
| 同上 | 221-265 | `ClassifyNewChunksJob` | `ecs_render/dirty_tracker.*` |
| 同上 | 268-326 | `UpdateOldEntitiesGraphicsChunksJob` | 同上 |
| 同上 | 329-347 | `UpdateNewEntitiesGraphicsChunksJob` | 同上 |
| `$EG/Unity.Entities.Graphics/GpuUploadOperation.cs` | 12-108 | `GpuUploadOperation`、`ValueBlitDescriptor`、`ExecuteGpuUploads`、`UploadBlitJob` | `ecs_render/upload.*` |

### A3. DrawCommand 生成与排序

| 文件 | 关键行 | 职责 | 对应 |
|---|---|---|---|
| `$EG/Unity.Entities.Graphics/DrawCommandGeneration.cs` | 24-117 | `DrawCommandSettings`（过滤/材质/网格/子网格/flags/batch，打包比较） | `ecs_render/draw_command.*` |
| 同上 | 119-204 | `ThreadLocalAllocator`（RewindableAllocator） | `core/thread_allocator.*` |
| 同上 | 206-270 | `DepthSortedDrawCommand`、`DrawCommandBin`、`DrawCommandVisibility` | `ecs_render/draw_command.*` |
| 同上 | 272-606 | `DrawStream<T>`：分块链表、并行追加 | `ecs_render/draw_stream.*` |
| 同上 | 607-780 | `DrawBinCollector`：AllocateBins/CollectBins/Merge | `ecs_render/binning.*` |
| 同上 | 787-1000 | `SortedBin`、`ChunkDrawCommandOutput`、`FastHash`、release job | `ecs_render/draw_command.*` |
| 同上 | 1011-1199 | `EmitDrawCommandsJob`：chunk → bin、可见位图 | `ecs_render/emit.*` |
| 同上 | 1217-1389 | `DrawBinSort`：分片排序 + 归并 | `ecs_render/sort.*` |
| 同上 | 1389-1537 | `CollectWorkItemsJob`、`FlushWorkItemsJob`、`AllocateInstancesJob` | `ecs_render/binning.*` |
| 同上 | 1538-1740 | `AllocateDrawCommandsJob`、`ExpandVisibleInstancesJob` | `ecs_render/draw_command.*` |
| 同上 | 1741-1822 | `GenerateDrawCommandsJob` | 同上 |
| 同上 | 1823-1955 | `GenerateDrawRangesJob` | 同上 |
| 同上 | 1956-1980 | `DebugValidateSortJob` | 测试用 |

### A4. 剔除、LOD、视锥

| 文件 | 关键行 | 职责 | 对应 |
|---|---|---|---|
| `$EG/Unity.Entities.Graphics/EntitiesGraphicsCulling.cs` | 25-58 | 批处理式剔除设计说明（Megacity 思路） | `ecs_render/culling_pipeline.*` |
| 同上 | 63-234 | `SelectLodEnabled`：LOD 距离、grace、force low LOD、64-bit mask | `ecs_render/lod.*` |
| 同上 | 236-248 | `ChunkVisibility`、`ChunkVisibilityItem` | `ecs_render/visibility.*` |
| 同上 | 267-514 | `CullingSplits`：split/receiver 平面、SOA 包、sphere culler | `ecs_render/culling_splits.*` |
| 同上 | 621-925 | `FrustumCullingJob`：chunk 级/实例级剔除、receiver/splits | `ecs_render/culling.*` |
| 同上 | 927-1293 | `ReceiverSphereCuller`（方向光/聚光阴影接收者球测试） | `ecs_render/culling_splits.*`（已接 split 球测试与 cascade core 提前终止） |
| 同上 | 1394-1500 | 每个 `BatchCullingContext` 独立剔除，LOD 状态跨 view 复用 | `ecs_render/culling_views.*` |
| `$EG/Unity.Entities.Graphics/FrustumPlanes.cs` | 12-238 | `Intersect2`、`Intersect2NoPartial`、`PlanePacket4` SOA 平面包 | `ecs_render/frustum_planes.*`（AVX2） |
| `$EG/Unity.Entities.Graphics/LODGroupExtensions.cs` | 17-246 | `LODParams`、`CalculateLODParams`、世界空间尺寸、切换距离 | `ecs_render/lod.*` |
| `$EG/Unity.Entities.Graphics/MeshLODComponent.cs` | 12-78 | `MeshLODGroupComponent`、`MeshLODComponent` | `ecs/components.h` |
| `$EG/Unity.Entities.Graphics/LODRequirementsUpdateSystem.cs` | 16-102 | `RootLODRange`、`LODRange`、`LODWorldReferencePoint` 等 | `ecs/components.h` |
| 同上 | 104-166 | `AddLODRequirementComponents`（结构性补组件） | `ecs/systems/lod.*` |
| 同上 | 171-410 | `LODRequirementsUpdateSystem`：从 LOD 组计算范围/参考点 | 同上 |

### A5. GPU 内存与上传

| 文件 | 关键行 | 职责 | 对应 |
|---|---|---|---|
| `$EG/Unity.Entities.Graphics/HeapAllocator.cs` | 15-62 | `HeapBlock` | `ecs_render/gpu_allocator.*` |
| 同上 | 71-686 | best-fit heap：SizeBin、BlocksOfSize、对齐、合并、Resize | 同上 |
| `$EG/Unity.Entities.Graphics/SparseUploader.cs` | 110-364 | `ThreadedSparseUploader`、操作追加 | `ecs_render/upload.*` |
| 同上 | 365-489 | `BufferPool`、`SparseUploaderStats` | 同上 |
| 同上 | 491-880 | `SparseUploader`：Begin/EndAndCommit、分块映射、compute copy、帧回收 | `ecs_render/upload.*` |

### A6. 组件与资源

| 文件 | 关键行 | 职责 | 对应 |
|---|---|---|---|
| `$EG/Unity.Entities.Graphics/RenderMeshArray.cs` | 22-135 | `MaterialMeshInfo`：静态索引（负）或运行时 `BatchMaterialID/BatchMeshID` | `ecs/components.h`、`asset_registry.*` |
| 同上 | 137-465 | `AssetHash`、`RenderMeshArray`（ISharedComponentData） | `ecs_asset/render_mesh_array.*` |
| `$EG/Unity.Entities.Graphics/RenderFilterSettings.cs` | 14-141 | Layer/RenderingLayerMask/MotionMode/ShadowCastingMode/Receive/StaticShadowCaster | `ecs/components.h` |
| `$EG/Unity.Entities.Graphics/RenderBoundsComponent.cs` | 10-43 | `RenderBounds`、`WorldRenderBounds`、`ChunkWorldRenderBounds` | 同上 |
| `$EG/Unity.Entities.Graphics/RenderBoundsUpdateSystem.cs` | 17-215 | 世界/块包围盒更新 | `ecs/systems/bounds.*` |
| `$EG/Unity.Entities.Graphics/MatrixPreviousSystem.cs` | 14-72 | `BuiltinMaterialPropertyUnity_MatrixPreviousM` 更新 | `ecs/systems/motion.*` |
| `$EG/Unity.Entities.Graphics/MatrixPreviousInitializationSystem.cs` | 19-79 | 初始化 prev matrix | 同上 |
| `$EG/Unity.Entities.Graphics/LightMaps.cs` | 13-114 | `LightMaps`：color/direction/shadowmask 的 Texture2DArray | `ecs_lighting/lightmap.*` |
| `$EG/Unity.Entities.Graphics/MaterialColor.cs` | 16-53 | 旧版颜色覆盖 | 由属性系统取代 |
| `$EG/Unity.Entities.Graphics/MaterialPropertyAttribute.cs` | 9-29 | `[MaterialProperty]` 注册 | `ecs_render/material_property_registry.*` |
| `$EG/Unity.Entities.Graphics/BuiltinMaterialProperties/**` | 全部 | 内置属性组件：MatrixPreviousM/MI、LightmapST/Index、LODFade、SpecCube0_HDR、ProbeVolume*、ProbesOcclusion、SHCoefficients | `ecs_lighting/builtin_properties.*` |
| `$EG/Unity.Entities.Graphics/URPMaterialProperties/**`、`HDRPMaterialProperties/**` | 全部 | URP/HDRP 内置属性组件 | T2（本项目只映射 HDRP 到 hdrp-bgfx） |
| `$EG/Unity.Entities.Graphics/GraphicsArchetype.cs` | 13-115 | `ArchetypePropertyOverride`、`GraphicsArchetype`、`MaxEntitiesPerBatch` | `ecs_render/graphics_archetype.*` |
| 同上 | 117-212 | `EntitiesGraphicsArchetypes` 去重 | `ecs_render/graphics_archetype.*` |
| `$EG/Unity.Entities.Graphics/ComponentTypeCache.cs` | 1-243 | 组件类型句柄缓存 | `ecs_render/component_cache.*`（视需要） |

### A7. 烘焙 / 运行时 API

| 文件 | 关键行 | 职责 | 对应 |
|---|---|---|---|
| `$EG/Unity.Entities.Graphics/RenderMeshUtility.cs` | 22-94 | `RenderMeshDescription`（filter/light probe） | `ecs/authoring/render_mesh_description.h` |
| 同上 | 104-185 | 组件集合生成（最小集、motion、probe、depth sorted） | `ecs/authoring/component_set.*` |
| 同上 | 209-241 | `AddComponents` API | `ecs/authoring/add_components.*` |
| `$EG/Unity.Entities.Graphics/MeshRendererBaking.cs` | 20-155 | MeshRenderer/MeshFilter 烘焙、LOD、RenderMeshArray | `ecs_asset/scene_importer.*` |
| `$EG/Unity.Entities.Graphics/SkinnedMeshRendererBaking.cs` | 16-98 | SkinnedMeshRenderer 烘焙、变形组件 | 同上 |
| `$EG/Unity.Entities.Graphics/LODGroupBaking.cs` | 6-34 | LODGroup 烘焙 | 同上 |
| `$EG/Unity.Entities.Graphics/RenderMeshBakingContext.cs` | 13-270 | Lightmap 烘焙上下文 | `ecs_lighting/lightmap_import.*` |
| `$EG/Unity.Entities.Graphics/EntitiesGraphicsConversion.cs` | 20-278 | Light/Camera/ReflectionProbe/Decal/Volume 等 companion 烘焙 | `ecs_asset/scene_importer.*`（映射到 hdrp-bgfx 的 scene 对象） |
| `$EG/Unity.Entities.Graphics/FrozenStaticRendererSystem.cs` | 8-36 | FrozenRenderSceneTag + Static 标记 | `ecs/systems/frozen.*` |
| `$EG/Unity.Entities.Graphics/FreezeStaticLODObjects.cs` | 15-22 | 移除静态实体的 LOD 组件 | `ecs/systems/frozen.*` |
| `$EG/Unity.Entities.Graphics/FrozenRenderSceneTagProxy.cs` | 11-50 | FrozenRenderSceneTag | `ecs/components.h` |
| `$EG/Unity.Entities.Graphics/DisableRenderingComponent.cs` | 9 | DisableRendering | 同上 |
| `$EG/Unity.Entities.Graphics/RemoveLocalBounds.cs` | 9-21 | 移除本地 bounds 的优化 | `ecs/systems/bounds.*` |

### A8. 变形

| 文件 | 关键行 | 职责 | 对应 |
|---|---|---|---|
| `$EG/Unity.Entities.Graphics/Deformations/DeformationSystemGroup.cs` | 9-53 | 变形系统组与顺序 | `ecs_deform/systems.*` |
| `$EG/Unity.Entities.Graphics/Deformations/Systems/PushMeshDataSystem.cs` | 16-669 | 变形 batch、共享网格、缓冲布局、deformed mesh index | `ecs_deform/push_mesh_data.*` |
| `PushSkinMatrixSystem.cs` | 13-89 | 骨骼矩阵上传 | `ecs_deform/skin_matrix.*` |
| `PushBlendWeightSystem.cs` | 12-89 | BlendShape 权重上传 | `ecs_deform/blend_weight.*` |
| `InstantiateDeformationSystem.cs` | 9-64 | 复制原始顶点到变形缓冲 | `ecs_deform/instantiate.*` |
| `SkinningDeformationSystem.cs` | 10-121 | compute skinning dispatch | `ecs_deform/skinning.*` |
| `BlendShapeDeformationSystem.cs` | 11-105 | compute blendshape dispatch | `ecs_deform/blendshape.*` |
| `BufferManagers/ComputeBufferWrapper.cs` | 8-109 | ComputeBuffer 包装/双缓冲 | `ecs_deform/buffer_managers.*` |
| `BufferManagers/MeshBufferManager.cs`、`SkinningBufferManager.cs`、`BlendShapeBufferManager.cs`、`FencedBufferPool.cs` | 全部 | 变形 GPU 缓冲池 | 同上 |
| `Components/DeformedMesh.cs`、`Skinning.cs`、`BlendShape.cs`、`SharedMesh.cs` | 全部 | 变形组件 | `ecs/components.h` |

### A9. 遮挡

| 文件 | 关键行 | 职责 | 对应 |
|---|---|---|---|
| `$EG/Unity.Entities.Graphics/Occlusion/UnityOcclusion.cs` | 21-481 | `OcclusionCulling`：buffer group、transform/sort/bounds/rasterize/test job | `ecs_occlusion/hi_z.*`（第一年不移植 masked rasterizer） |
| `Occlusion/Occluder.cs` | 9-62 | Occluder MonoBehaviour | `ecs/authoring/occluder.*` |
| `Occlusion/Masked/Dots/OccluderBaking.cs` | 14-130 | Occluder 烘焙 | `ecs_asset/scene_importer.*` |
| `Occlusion/Masked/Dots/OccludeeBaking.cs` | 12-142 | Occludee 烘焙 | 同上 |
| `Occlusion/Masked/Dots/OccluderMesh.cs` | 11-434 | 遮挡网格、裁剪平面、三角形数据 | 参考，不直接移植 |
| `Occlusion/Masked/Dots/OcclusionTest.cs` | 8-23 | `OcclusionTest`、`ChunkOcclusionTest` | `ecs/components.h` |
| `Occlusion/Masked/RasterizeJob.cs`、`TestJob.cs`、`Masked/Visualization/**` | 全部 | 软件光栅化/测试/调试 | T2 可选 |

### A10. 探针、光照、编辑器、统计

| 文件 | 关键行 | 职责 | 对应 |
|---|---|---|---|
| `$EG/Unity.Entities.Graphics/Probes/LightProbeUpdateSystem.cs` | 16-142 | 探针网格插值、SH 更新 | `ecs_lighting/probes.*` |
| `$EG/Unity.Entities.Graphics/Probes/ManageSHPropertiesSystem.cs` | 14-96 | Custom/Blend/Ambient probe 组件管理 | 同上 |
| `$EG/Unity.Entities.Graphics/Probes/CustomProbeTag.cs`、`BlendProbeTag.cs` | 全部 | 探针 tag | `ecs/components.h` |
| `$EG/Unity.Entities.Graphics/EntitiesGraphicsLightBakingDataSystem.cs` | 14-53 | 光照烘焙数据 | `ecs_lighting/lightmap_import.*` |
| `$EG/Unity.Entities.Graphics/EntitiesGraphicsStats.cs` | 7-236 | 每线程/汇总统计 | `ecs_debug/stats.*` |
| `$EG/Unity.Entities.Graphics/EntitiesGraphicsStatsDrawer.cs` | 19-53 | OnGUI 统计面板 | `ecs_debug/debug_ui.*` |
| `$EG/Unity.Entities.Graphics/EntitiesGraphicsEditorTools.cs` | 1-38 | DebugSettings（ForceInstanceDataUpload 等） | `ecs_debug/debug_settings.*` |
| `$EG/Editor/MaterialOverrideAssetEditor.cs`、`MaterialOverrideEditor.cs` | 全部 | 材质覆盖编辑 | `--material-editor` DebugUI + JSON |
| `$EG/Unity.Entities.Graphics/Occlusion/OcclusionMenu.cs`、`OcclusionBrowseWindow.cs`、`UI/OcclusionBrowserView.cs` | 全部 | 遮挡菜单/调试 UI | `ecs_debug` 替代 |

### A11. 文档参考

- `$EG/Documentation~/overview.md`
- `$EG/Documentation~/entities-graphics-features.md`
- `$EG/Documentation~/material-overrides.md`、`material-overrides-code.md`
- `$EG/Documentation~/mesh_deformations.md`
- `$EG/Documentation~/burst-occlusion-culling-*.md`
- `$EG/Documentation~/dots-instancing-shader.md`
- `$EG/Documentation~/runtime-entity-creation.md`
- `$EG/Documentation~/entities-graphics-performance.md`

---

## B. hdrp-bgfx（后端）

### B1. 场景与数据

| 文件 | 关键行 | 职责 | 本项目动作 |
|---|---|---|---|
| `$HBG/src/render/scene/render_scene.h` | 20-48 | `Camera`、`RenderScene`（meshes/materials/objects/lights/decals/probes/...） | 保留为“渲染场景资产”；新增 ECS 数据源 |
| `$HBG/src/render/scene/render_object.h` | 11-21 | `RenderObject`：meshIndex/world/prevWorld/bounds/sorting/lightLayerMask | 扩展 material/filter/LOD/instanceSlot；ECS 路径可能不使用 |
| `$HBG/src/asset/mesh.h` | 12-43 | `MeshVertex`、`SubMesh`、`Mesh` | 复用；增加 skin/morph 数据 |
| `$HBG/src/asset/material.h` | 16-97 | `Material`、`MaterialKey`、队列/alpha/feature | 复用；扩展材质属性布局 |
| `$HBG/src/asset/gltf_loader.cpp` | 49-526 | glTF 节点→RenderObject/Light/Camera；mesh/material 解析 | 复用；新增 ECS 实体路径与 skin/morph |
| `$HBG/src/asset/scene_loader.cpp` | 1124-1290 | sidecar 解析：materials/lights/probes/objects/... | 扩展为 ECS sidecar schema（见 `07-asset-pipeline.md`） |
| `$HBG/src/asset/scene_loader.h` | 11-26 | `SceneLoadOptions`/`SceneLoadResult` | 增加 ECS 场景加载结果 |

### B2. DrawList 与批处理

| 文件 | 关键行 | 职责 | 本项目动作 |
|---|---|---|---|
| `$HBG/src/render/culling/draw_list.h` | 18-69 | `DrawItem`、`DrawBatch`、`DrawListDesc`、`DrawList` | 重构：共享可见列表、ECS DrawSource、紧凑 DrawCommand |
| `$HBG/src/render/culling/draw_list.cpp` | 31-149 | `buildCulled`、`build`：遍历 scene.objects、逐 submesh、视锥、排序、分批 | 替换/扩展为 ECS 数据源；并行/基数排序 |
| `$HBG/src/render/culling/sort_key.h/.cpp` | 全部 | 排序 key（opaque/transparent） | 复用/扩展 64-bit key |
| `$HBG/src/render/culling/frustum.h/.cpp` | 全部 | 视锥平面 | 复用；ECS 剔除使用自己的 SIMD 实现 |

### B3. ForwardRenderer 与 pass

| 文件 | 关键行 | 职责 | 本项目动作 |
|---|---|---|---|
| `$HBG/src/render/passes/forward_renderer.h` | 39-707 | 公共 API、FrameDiagnostics、私有 pass/资源 | 增加 ECS DrawSource、实例 buffer、indirect、stats |
| `$HBG/src/render/passes/forward_renderer.cpp` | 6030-6250+ | `render()`：更新相机/lights、buildDrawLists、RenderGraph 组帧 | 插入 ECS 渲染数据；不每帧遍历 scene.objects |
| 同上 | 2808-2880 | `buildDrawLists`：7 个 DrawList | 改为从 RenderWorld/可见列表构建 |
| 同上 | 2042-2200 | `updateShadowGpuData`：shadow GPU culling 数据 | 复用为可见实例压缩/indirect 模板 |
| 同上 | 4470-4511 | `drawShadowBatch`：ShadowInstanced，64B 世界矩阵 | 扩展为属性布局/实例 offset |
| 同上 | 4513-4571 | `renderGpuShadowPass`：persistent StorageVertex + compute + indirect | 复用为 ECS 大规模实例路径 |
| 同上 | 4573-4661 | `drawForwardBatch`：ForwardInstanced，64B 世界矩阵；`supportLightLayers` 时禁用 | 扩展为全 pass、属性布局、pass-aware |
| 同上 | 4663-4718 | `renderShadowPass`：逐 item 回退 | 保留回退；ECS 走实例化 |
| 同上 | 5159-5231 | `renderDeferredLighting` | 复用 |
| 同上 | 5232-5280 | `renderPrepass`：逐 item | 改为 instanced |
| 同上 | 5281-5389 | `renderObjectsMotionVectors`：逐 item + prevWorld | 改为 instanced（prevWorld 属性） |
| 同上 | 5390-5453 | `renderGBufferPass`：逐 item | 改为 instanced |
| 同上 | 5454-5562 | `renderForwardPass`：opaque/transparent/forwardOnly；instanced 回退逐 item | 改为全 pass 实例化 + 透明排序 |
| 同上 | 5564-5647 | wireframe/debug material：逐 item | 保留 |
| 同上 | 6250-7112 | RenderGraph pass 组装、后处理、presentation | 复用 |

### B4. 材质与 Shader

| 文件 | 关键行 | 职责 | 本项目动作 |
|---|---|---|---|
| `$HBG/src/render/material/material_system.h` | 16-80 | `GpuMesh`、`GpuMaterial`、`MaterialSamplers`、`MaterialSystem` | 扩展属性布局、材质数据 buffer/图集 |
| `$HBG/src/render/material/material_system.cpp` | 82-188 | 上传 mesh/material/texture；variant 位 | 扩展 per-instance 属性/材质覆盖 |
| `$HBG/src/shader/shader_key.h` | 8-132 | `PassId`、`MaterialVariant`、`ProgramKey` | 新增 Instanced pass、属性布局 key、picking/occlusion |
| `$HBG/src/shader/shader_library.h` | 26-142 | PassFiles、程序缓存 | 新增 pass/变体文件 |
| `$HBG/src/shader/shader_library.cpp` | 52-516, 517-700 | manifest 加载、program 选择 | 扩展 variant/pipeline key |
| `$HBG/config/uniforms/material.idl` | 1-5 | `MaterialUniforms` | 扩展材质属性/实例元数据 |
| `$HBG/config/uniforms/pass.idl` | 1-14 | `PassUniforms` | 增加实例 buffer offset/属性布局 |
| `$HBG/shaders/passes/forward_instanced.vs.sc` | 1-22 | 4 vec4 世界矩阵实例化 | 扩展属性/prevWorld |
| `$HBG/shaders/include/varying_instanced.def.sc` | 1-15 | 实例属性 TEXCOORD31..28 | 扩展属性布局 |
| `$HBG/shaders/passes/forward.vs.sc` | 1-20 | 逐对象 `u_model[0]` | 保留回退 |
| `$HBG/shaders/passes/*.fs.sc`、`lighting/*.sc` | 全部 | 光照/材质/阴影 | 增加 per-instance 属性、lightmap/SH/变形 |
| `$HBG/shaders/passes/shadow_cull.cs.sc` | 1-89 | GPU shadow culling + `drawIndexedIndirect` | 复用为可见实例 compaction/indirect 模板 |

### B5. gfx 封装

| 文件 | 关键行 | 职责 | 本项目动作 |
|---|---|---|---|
| `$HBG/src/gfx/buffer.h` | 12-108 | `BufferType`（Vertex/DynamicVertex/Storage/StorageVertex/Indirect）、`BufferDesc`、`Buffer` | 增加实例 buffer 辅助类型/用途说明 |
| `$HBG/src/gfx/buffer.cpp` | 100-252 | 创建/更新；dynamic/storage；`bgfx::update` | 扩展批量更新/帧在飞/多缓冲 |
| `$HBG/src/gfx/encoder.h` | 43-58 | `setVertexBuffer`、`setInstanceDataBuffer`、`setStorageBuffer`（compute-only）、`submitIndirect` | 复用 |
| `$HBG/src/gfx/encoder.cpp` | 140-292 | 上述 API 实现 | 复用；增加实例 buffer range 辅助 |
| `$HBG/src/gfx/instance_data.h/.cpp` | 全部 | transient `bgfx::InstanceDataBuffer` | 小场景/回退；大场景用持久 buffer |
| `$HBG/src/gfx/resource_manager.h` | 21-98 | 资源池、延迟销毁 | 复用 |
| `$HBG/src/app/application.cpp` | 394-450 | 每帧：DebugUI → `ForwardRenderer::render` → `bgfx::frame` | 插入 ECS world update/extraction |
| `$HBG/src/app/debug_ui.h/.cpp` | 全部 | DebugUI | 增加 ECS stats/inspector |
| `$HBG/CMakeLists.txt` | 1-263 | 目标划分、依赖、shader/idl | 增加 entt、ecs 模块、测试 |
| `$HBG/cmake/Dependencies.cmake` | 1-113 | FetchContent | 增加 entt（本地 `E:\Learn\entt`） |

### B6. bgfx 能力/限制（设计硬约束）

| 位置 | 内容 | 影响 |
|---|---|---|
| `$HBG/build/vs2022/_deps/bgfx-src/src/config.h:533-537` | `BGFX_CONFIG_MAX_TRANSIENT_VERTEX_BUFFER_SIZE = 6 MiB` | 每帧 transient 实例总数有限；1M 必须持久 buffer |
| 同上 `:604-606` | `BGFX_CONFIG_MAX_INSTANCE_DATA_COUNT = 16`（每实例最多 16 个 vec4 attribute） | 属性预算 256B；world/prev 占 128B，剩 128B |
| 同上 `:614-615` | `BGFX_CONFIG_DRAW_INDIRECT_STRIDE = 32` | indirect args 5×uint32 |
| `$HBG/build/vs2022/_deps/bgfx-src/src/bgfx.cpp:5942-5946` | `getAvailInstanceDataBuffer` 共用 transient vertex buffer | 不能靠 transient 做 1M |
| `$HBG/src/gfx/encoder.cpp:241-268` | `setStorageBuffer` 是 compute-only（`bgfx::setBuffer` 注释均为 compute） | 图形阶段不能读 structured buffer；逐实例属性只能 attribute/纹理 |
| `$HBG/shaders/passes/shadow_cull.cs.sc:85` | `drawIndexedIndirect` 写 indirect args | 间接绘制可用 |
| `$HBG/src/render/passes/forward_renderer.cpp:1941-2000` | shadow instance buffer 为 StorageVertex + compute 写入 | 持久实例 buffer + compute compaction 的模板 |

---

## C. 引用规则

1. 每个实现任务必须在任务描述中写出至少一个 `$EG` 和 `$HBG` 的 `file:line`。
2. 如果实现与参考代码不同，必须写明差异原因（例如 bgfx 无图形阶段 storage buffer）。
3. 行号会随 hdrp-bgfx 改动漂移；M0 之后以 `docs/11-hdrp-bgfx-changes.md` 记录的“改后行号/符号名”为准。
4. 不允许只写“参考 Entities Graphics”而不写具体文件/函数；否则视为任务未准备好。
