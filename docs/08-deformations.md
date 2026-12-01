# 08 变形（蒙皮 / BlendShape）

## 1. 目标与范围

第一年：

- GPU 计算蒙皮：dense 1/2/4 bone；glTF 导入 `JOINTS_0..N`/`WEIGHTS_0..N`，超过 4 influence 走 variable sparse kernel（含 >8）；支持 glTF skin。
- GPU 计算 BlendShape：每网格最多 32 个目标（超出报错/限制）。
- 变形后的网格用于 Forward/Deferred/Prepass/Shadow/MotionVectors。
- 不要求：BakeMesh、Cloth；CPU skinning fallback 已作为强制调试路径接入。

参考 Entities Graphics 文档：`$EG/Documentation~/mesh_deformations.md`（明确 EG 的局限：无 frustum/occlusion culling、bounds 不随变形更新等）。本项目可以做得更好，但第一年以功能正确为主。

## 2. 数据模型

### 2.1 组件

```cpp
struct DeformedMeshIndex { uint32_t value; };      // 变形顶点缓冲中的起始索引
struct SkinMatrixBufferIndex { uint32_t value; };  // 蒙皮矩阵缓冲起始
struct BlendWeightBufferIndex { uint32_t value; }; // BlendShape 权重缓冲起始
struct BlendShapeWeights { float values[32]; uint32_t count; }; // 每实体权重覆盖（D98）
struct SharedMeshTracker { MeshHandle mesh; };     // 共享网格引用计数
struct DeformedEntity { entt::entity source; };    // 可选：源实体
```

参考：`$EG/Unity.Entities.Graphics/Deformations/Components/*`。

### 2.2 Mesh 数据扩展

hdrp-bgfx 的 `asset::Mesh`（`$HBG/src/asset/mesh.h:12-43`）需要扩展：

```cpp
struct SkinData {
    std::vector<BoneWeight> boneWeights; // 前 8 个兼容数据（默认 vertex-LBS 只用前 4）
    std::vector<SkinInfluence> skinInfluences; // variable sparse，任意数量
    std::vector<SkinInfluenceRange> skinInfluenceRanges;
    uint32_t boneCount;
    std::vector<Mat4> bindPoses;
};

struct BlendShapeData {
    std::vector<BlendShapeTarget> targets;
    // 每 target: 顶点增量（position/normal/tangent）
};

struct Mesh {
    // ...
    bool hasSkin = false;
    bool hasBlendShapes = false;
    SkinData skin;
    BlendShapeData blendShapes;
};
```

参考 glTF：`cgltf_skin`、`cgltf_morph_target`、`weights`、`JOINTS_0..N/WEIGHTS_0..N`（任意组，不再限制 2 组）。

## 3. GPU 缓冲

### 3.1 变形顶点缓冲

```cpp
struct VertexData {
    float3 position;
    float3 normal;
    float3 tangent;  // 可选：4 分量
};
```

- 使用 `StorageVertex` 或 `BufferType::Storage`；compute 写入，vertex shader 读取（作为 vertex buffer）。
- `MeshVertex` stride 为 26 floats，不是 vec4 的整数倍；compute 使用 `BUFFER_RAW_*` 按 float index 读写，避免 HLSL 将 `BUFFER_WO(float)` 提升为 vec4 typed view。
- 双缓冲：当前帧/上一帧，用于运动矢量；参考 EG `ComputeDoubleBufferWrapper`（`$EG/.../Deformations/BufferManagers/ComputeBufferWrapper.cs:64-108`）。当前额外维护一份 position-only 双缓冲（`TexCoord4`，3 floats/vertex），MotionVectors 用第二个 vertex stream 读取上一帧 object-space position，避免重新 dispatch previous skin。
- 每网格的变形区域按 batch 分配（`DeformedMeshIndex`），大小 = `vertexCount * instanceCount`。

### 3.2 骨骼矩阵缓冲

- `SkinMatrixBufferIndex` 指向一批 `float4x4`（每实例 × 每骨骼）。
- 上传：`PushSkinMatrixSystem` 等价；从 ECS `SkinMatrix` 组件/骨骼实体计算。
- 参考：`$EG/.../Deformations/Systems/PushSkinMatrixSystem.cs:13-89`。

### 3.3 BlendShape 权重缓冲

- `BlendWeightBufferIndex` 指向每实例 × 每 target 的权重。
- 上传：`PushBlendWeightSystem` 等价。
- 参考：`$EG/.../Deformations/Systems/PushBlendWeightSystem.cs:12-89`。

## 4. 系统顺序

```text
PushMeshDataSystem          // 收集共享网格、分配 deformed mesh/skin/blend buffer
PushSkinMatrixSystem        // 骨骼矩阵 -> GPU
PushBlendWeightSystem       // BlendShape 权重 -> GPU
InstantiateDeformationSystem // 原始顶点 -> 变形缓冲（bind pose）
BlendShapeDeformationSystem // compute morph
SkinningDeformationSystem   // compute skin
```

参考：`$EG/Unity.Entities.Graphics/Deformations/DeformationSystemGroup.cs:9-53`。

本项目放在：

- `ecs/systems/deformation_push.*`（CPU 侧收集/分配）
- `ecs_deform/`（GPU dispatch）
- 必须在 `RenderExtraction` 之前完成，因为绘制使用变形后的 buffer 索引。

## 5. 当前实现状态（M7/M8）

> 2026-11-20：先接入 **vertex-shader dense 4-bone LBS**。glTF skin 权重和 bind-pose 矩阵已导入；ECS 通过 `SkinAssetHandle` 引用 `AssetRegistry::skin`，skinned entity 在 `EcsBatchDrawSource` 中展开为 per-instance draw，draw 前上传 `u_skinMatrices[64]`。非 instanced VS 读取 `a_texcoord2/a_texcoord3`，覆盖 forward/unlit、prepass、GBuffer/deferred、shadow 和 motion vectors；MotionVectors 使用 `Skin::previousMatrices` 计算上一帧顶点；未提供 previous palette 时回退当前 palette。由于使用 per-instance draw，当前未走 batch command path。
>
> EG 的 compute skinning + deformed mesh 双缓冲已接入可选路径：CPU 侧 `src/ecs_deform/buffers.*` 按 EG `MeshDeformationBatch` 预留 index 0，连续分配 deformed vertex 与 skin matrix，source 按 mesh 共享（同 mesh 实例只保留一份，`sourceOffsetFor`），提供双缓冲帧和 `DeformationFrame::push`；renderer 侧 `render/deformation/deformation_buffers.*` 使用 EG 同款 2048 chunk 滞回（不足或超过一个 chunk 时重分配为 `((required / 2048) + 1) * 2048`，否则复用），source/deformed 为 `StorageVertex`、skin matrix 为 `Storage`；只收缩当前 active 双缓冲，保留 previous position buffer 供 MotionVectors；`ecs_deform_skin.cs.sc` 按 `SKIN_INFLUENCES=1/2/4` 编译 Dense1/2/4 compute，并以 `SKIN_SPARSE=1` 编译 `EcsDeformSkinSparse`，按 `DrawItem.skinInfluenceCount` 选择 `EcsDeformSkin1`/`EcsDeformSkin2`/`EcsDeformSkin`/`EcsDeformSkinSparse` dispatch，之后 vertex shader 读取 deformed buffer 并保持 identity palette。`--skin-compute` 可选启用，默认仍走 vertex-shader LBS。compute pass 同时写 position-only 双缓冲；`MotionVectorsCompute` 从上一帧 position buffer 读取 previous object-space position，与 vertex LBS 的 `Skin::previousMatrices` 路径逐字节一致，不再回退。静态 bounds 限制与 EG 一致；vertex-shader 路径仍只上传 64 个骨骼矩阵（uniform array），但 D97 检测到 `Skin::boneCount > 64` 时自动改走 compute/CPU deformation（storage buffer 不受 64 限制），避免截断。
>
> M8 compute morph 已接入同一 compute：`asset::Mesh` 保存 glTF `targets`/`weights`，`BlendShapeWeights` 组件按实体覆盖默认权重；`buildMorphData` 按顶点压缩成稀疏 `(start,end)` range + 10-float delta（targetIndex、position、normal、tangent），同一 mesh 的 range/delta 只上传一次，每实例单独分配 32 个权重槽。`ecs_deform_skin.cs.sc` 在完成 LBS 后读取 range/delta/weights 并累积 position/normal/tangent，因而 morph-only 走 identity skin、skin+morph 走“先 skin 后 morph”；morph 的 position 同时写入 MotionVectors 用的 position-only 缓冲。`--skin-morph` 可选启用，`--morph-only` 覆盖无 skin 网格；`--morph-targets=N` 生成 N 个程序化 target（1..32）；目标数超过 32 时 glTF 导入告警并禁用 morph。

## 6. Compute Shader

### 5.1 蒙皮

输入：

- `_SharedMeshBoneWeights`（bind pose 权重/索引）；
- `_SkinMatrices`；
- `_SharedMeshVertexData` 或 `_DeformedMeshData`（原始顶点）。

输出：

- `_DeformedMeshData`（position/normal/tangent）。

参数（参考 `SkinningDeformationSystem.cs:15-20`）：

- `g_VertexCount`
- `g_SharedMeshBoneCount`
- `g_DeformedMeshStartIndex`
- `g_SkinMatricesStartIndex`
- `g_InstanceCount`

Kernel：`SkinningDense1/2/4` 与 `SkinningSparse`；本项目对 1–4 influence 走 dense，5+（含 >8）走 sparse。

当前实现用同一份 `ecs_deform_skin.cs.sc` 按 `SKIN_INFLUENCES=1/2/4` 编译三个 dense compute program，另以 `SKIN_SPARSE=1` 编译 `EcsDeformSkinSparse`；`u_deformParams` 传 vertex/bone/instance 与 deformed start index，`u_deformOffsets` 传 skin matrix/source vertex/sparse range 起点；CPU 把相邻同 mesh/顶点数/骨骼数/influence 且 deformed、matrix range 连续的 DrawItem 合并为一个 dispatch（对应 EG per-deformation-batch dispatch），64 threads/group；source 按 mesh 共享，1000 个同 mesh 实例只上传一份 mesh source 并只需 1 次 dispatch。Dense 按 `MeshVertex.skinWeights` 的最大非零影响数选择 Dense1/2/4；Dense1/2 把非零权重/关节压到前 N 槽，Dense4 保留原序。5+ influence 使用 `Mesh::skinInfluences/skinInfluenceRanges` 的完整可变集合构建 sparse range/influence 对，shader 按 range 遍历并按权重和归一化。输出同时写完整 `MeshVertex`（stage 1）和 position-only 缓冲（stage 3，3 floats/vertex）；后者用于下一帧 MotionVectors。

**CPU fallback（T2-04 Phase 1/2/4）**：`EcsBatchDrawSource::setCpuSkinningEnabled(true)`（smoke `--skin-cpu`）时，`skinMeshCpu` 在 CPU 按 dense 1/2/4 或 variable sparse（含 >8）做与 `SkinningComputeShader.compute` 相同的加权、按权重和归一化，再按相同顺序应用 morph；输出完整 `MeshVertex` 与 position-only 缓冲。CPU 模式给 deformed/position buffer 使用 `BGFX_BUFFER_NONE` 以允许 `updateBuffer`，`ForwardRenderer` 跳过 compute dispatch 但仍绑定 deformed buffer 绘制。320×180 下 D3D11/Vulkan 的 skin、skin+morph 与 sparse skin 截图均与 GPU compute 路径逐字节一致；sparse 8 influence hash `628C0DBA5FE4CAA475AAD3FA4F53386F9074164848516DA01343DD6E48036FC2`，12 influence hash `681119D6EABBE277101FBB34E8EEFC2996B3D1A00EF2E23F0CA13652E80430FA`。默认 vertex-shader 路径对 <=4 influence 仍只读 `MeshVertex` 前 4；`EcsBatchDrawSource::hasWideSkin()` 检测到 mesh 超过 4 influence 时，即使未显式 `--skin-compute` 也会自动进入 deformation compute/CPU fallback（D96），`--skin-vertex` + `--skin-sparse-12` 验证 12 influence 自动路径。

### 5.2 BlendShape

输入：

- `s_morphRanges`（每 source vertex 的 absolute start/end float index）；
- `s_morphDeltas`（每项 10 floats：targetIndex、position xyz、normal xyz、tangent xyz）；
- `s_morphWeights`（每实例 32 floats，`asset::kMaxMorphTargets`）；
- 当前 deformed vertex（已在同一 kernel 完成 LBS，或 morph-only 的 identity skin 拷贝）。

输出：

- 更新 `_DeformedMeshData` 的 position/normal/tangent；
- 同步更新 position-only 双缓冲。

参数：

- `u_morphParams.x` range offset（float index）；
- `u_morphParams.y` weight offset（float index）；
- `u_morphParams.z` useMorph（0/1）。

实现对齐 EG `BlendShapeComputeShader.compute`：按 range 遍历稀疏 delta，权重不乘 0.01（本项目组件权重为 0–1，glTF 默认权重原样导入），最后写回完整 `MeshVertex` 与 position-only 缓冲。dispatch 与 skin 合并：相邻同 mesh/source/deformed/skin/influence/morph-target/range 且 deformed、skin-matrix、morph-weight range 连续时合并；1000 个同 mesh 实例仍为 **1 dispatch**。

### 5.3 Dispatch

```cpp
// 每个 deformation batch
cs.setInt("g_VertexCount", mesh.vertexCount);
cs.setInt("g_InstanceCount", batch.instanceCount);
cs.setBuffer(...);
cs.dispatch(kernel, 1024, 1, 1);
```

参考：`SkinningDeformationSystem.cs:91-113`、`BlendShapeDeformationSystem.cs:86-97`。本项目按 `(vertexCount * instanceCount + 63) / 64` 计算 group 数，不固定 1024。

## 7. 绘制路径

### 6.1 变形网格的绘制

- 使用一个“变形顶点缓冲”作为 vertex buffer，而不是普通 mesh vertex buffer。
- index buffer 仍来自共享 mesh。
- Material shader 需要读取变形后的 position/normal/tangent（由 compute 写入）。
- 参考 EG 的 Compute Deformation 节点语义；hdrp-bgfx 需要新增 shader 变体（`#ifdef DEFORMATION`）。

### 6.2 运动矢量

- 变形网格的 prev/current position 缓冲双缓冲；`MotionVectorsCompute` 以 stream 0 读当前 deformed position、stream 1 读上一帧 position-only buffer。
- 第一年至少支持相机运动矢量；逐顶点运动矢量已通过 compute opt-in 路径实现，默认 vertex LBS 仍读 `Skin::previousMatrices`。
- 参考 EG 文档：per-vertex MV 仅 HDRP + define；本项目按功能对齐，不强制。

### 6.3 Bounds

- EG 默认不更新变形 bounds：`SkinnedMeshRendererBaking.cs:69` 写 `authoring.localBounds`，`RenderBoundsUpdateSystem.cs:134-158` 只做 local→world 变换；`Documentation~/mesh_deformations.md:64-66` 明确 bounds 不随 deformation 调整。
- 本项目默认保持静态 bounds；**T2-07 可选 CPU 精确重算**（`--skin-bounds`，同时启用 compute deformation）：`DeformationFrame::push` 在 GPU 路径上也会用 `skinMeshCpu` 计算最终 local positions，再扫描本实例 deformed range 得到 AABB；`EcsBatchDrawSource` 用 `transformBounds(item.world, localBounds)` 更新 DrawItem bounds。`ForwardRenderer::render` 先 `updateDeformation()` 再 `buildDrawLists()`，因此 camera/motion/prepass culling 使用当前帧 bounds；启用时禁用 batch command path，避免静态 `RenderWorld` bounds 参与 compaction。该路径不回写 ECS `WorldRenderBounds`，也没有 GPU compute/readback bounds。
- 回归：`--skin-bounds-test` 把 1-bone skin 平移到 x=20、相机对准 x=20；无开关时 `visible_instances=0`，启用后 3 实例全可见，D3D11 GPU/CPU 与 Vulkan 同 hash `9B69A19D8E8E7913C7117C5CADF5970F6EC1948A07815EFF0877B1AE5F01783D`。1000 instances 的最终帧 `skin_bounds_ms≈0.575`（含为 bounds 强制的 CPU LBS）。

## 8. Mesh 资源与共享

- 同一 mesh 的多个实例共享骨骼权重/BlendShape 数据；每个实例有自己的变形顶点区域。
- `SharedMeshTracker` 引用计数；mesh 不再被引用时释放变形缓冲。
- `PushMeshDataSystem` 参考：`$EG/.../PushMeshDataSystem.cs:16-669`（包括 mesh hash、ref count、buffer 布局）。

## 9. 限制与降级

- 无 compute shader：禁用变形系统，实体渲染 bind pose + 警告。
- BlendShape 目标数超过上限：报错/截断（显式开关）。
- vertex-shader 路径骨骼数 >64 会自动切换到 compute/CPU deformation（D97）；compute/storage 路径无 64 上限。第一年 dense 4 bone。
- 变形缓冲分配失败：该 batch 回退 bind pose + 警告。

## 10. 验收

- glTF skin 场景：角色动作（骨骼矩阵每帧变化）渲染正确；forward/deferred/prepass/shadow 一致。
- 1000 个变形实例：GPU 缓冲分配/回收/复用路径通过；D3D11 320×180 60 帧、shared-mesh source + 同 mesh range 合并后 compute steady 9.715 ms（1 dispatch/帧），与 vertex LBS 截图逐字节一致。
- BlendShape 场景：权重动画正确；目标数在限制内。
- 1000 个变形实例：GPU 缓冲分配/回收无泄漏；帧率可接受。
- 变形 + 运动矢量：相机移动时无异常拖影（第一年至少相机 MV）。
- 单元测试：buffer 分配/索引、权重上传、双缓冲切换。

## 11. 参考代码

- `$EG/Unity.Entities.Graphics/Deformations/DeformationSystemGroup.cs:9-53`
- `PushMeshDataSystem.cs:16-669`
- `PushSkinMatrixSystem.cs:13-89`
- `PushBlendWeightSystem.cs:12-89`
- `InstantiateDeformationSystem.cs:9-64`
- `SkinningDeformationSystem.cs:10-121`
- `BlendShapeDeformationSystem.cs:11-105`
- `BufferManagers/ComputeBufferWrapper.cs:8-109`
- `BufferManagers/MeshBufferManager.cs`、`SkinningBufferManager.cs`、`BlendShapeBufferManager.cs`
- `$EG/Unity.Entities.Graphics/SkinnedMeshRendererBaking.cs:16-98`
- `$EG/Documentation~/mesh_deformations.md`
- `$HBG/src/asset/mesh.h:12-43`（扩展点）
- `$HBG/src/render/passes/forward_renderer.cpp:5232-5389`（prepass/MV 逐项路径的改造）
