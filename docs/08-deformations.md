# 08 变形（蒙皮 / BlendShape）

## 1. 目标与范围

第一年：

- GPU 计算蒙皮：dense 1/2/4 bone；支持 glTF skin。
- GPU 计算 BlendShape：每网格最多 8 个目标（超出报错/限制）。
- 变形后的网格用于 Forward/Deferred/Prepass/Shadow/MotionVectors。
- 不要求：sparse skinning、8+ bone、CPU skinning、BakeMesh、Cloth。

参考 Entities Graphics 文档：`$EG/Documentation~/mesh_deformations.md`（明确 EG 的局限：无 frustum/occlusion culling、bounds 不随变形更新等）。本项目可以做得更好，但第一年以功能正确为主。

## 2. 数据模型

### 2.1 组件

```cpp
struct DeformedMeshIndex { uint32_t value; };      // 变形顶点缓冲中的起始索引
struct SkinMatrixBufferIndex { uint32_t value; };  // 蒙皮矩阵缓冲起始
struct BlendWeightBufferIndex { uint32_t value; }; // BlendShape 权重缓冲起始
struct SharedMeshTracker { MeshHandle mesh; };     // 共享网格引用计数
struct DeformedEntity { entt::entity source; };    // 可选：源实体
```

参考：`$EG/Unity.Entities.Graphics/Deformations/Components/*`。

### 2.2 Mesh 数据扩展

hdrp-bgfx 的 `asset::Mesh`（`$HBG/src/asset/mesh.h:12-43`）需要扩展：

```cpp
struct SkinData {
    std::vector<BoneWeight> boneWeights; // 每顶点 4 个权重/索引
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

参考 glTF：`cgltf_skin`、`cgltf_morph_target`、`weights`、`JOINTS_0/WEIGHTS_0`。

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
- 双缓冲：当前帧/上一帧，用于运动矢量；参考 EG `ComputeDoubleBufferWrapper`（`$EG/.../Deformations/BufferManagers/ComputeBufferWrapper.cs:64-108`）。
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

## 5. Compute Shader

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

Kernel：`SkinningDense1/2/4`；第一年不实现 sparse。

### 5.2 BlendShape

输入：

- `_BlendShapeVertexData`（每 target 的顶点增量）；
- `_BlendShapeWeights`；
- 当前变形顶点。

输出：

- 更新 `_DeformedMeshData`。

参数（参考 `BlendShapeDeformationSystem.cs:16-21`）：

- `g_VertexCount`
- `g_BlendShapeCount`
- `g_DeformedMeshStartIndex`
- `g_BlendShapeWeightStartIndex`
- `g_InstanceCount`

顺序：先 Instantiate（bind pose），再 BlendShape，再 Skinning（或按 EG 顺序；见 `DeformationSystemGroup.cs` 的 UpdateAfter 关系）。

### 5.3 Dispatch

```cpp
// 每个 deformation batch
cs.setInt("g_VertexCount", mesh.vertexCount);
cs.setInt("g_InstanceCount", batch.instanceCount);
cs.setBuffer(...);
cs.dispatch(kernel, 1024, 1, 1);
```

参考：`SkinningDeformationSystem.cs:91-113`、`BlendShapeDeformationSystem.cs:86-97`。

## 6. 绘制路径

### 6.1 变形网格的绘制

- 使用一个“变形顶点缓冲”作为 vertex buffer，而不是普通 mesh vertex buffer。
- index buffer 仍来自共享 mesh。
- Material shader 需要读取变形后的 position/normal/tangent（由 compute 写入）。
- 参考 EG 的 Compute Deformation 节点语义；hdrp-bgfx 需要新增 shader 变体（`#ifdef DEFORMATION`）。

### 6.2 运动矢量

- 变形网格的 prev/current 顶点缓冲双缓冲；MotionVectors pass 使用上一帧的变形缓冲。
- 第一年至少支持相机运动矢量；逐顶点运动矢量可作为 T2。
- 参考 EG 文档：per-vertex MV 仅 HDRP + define；本项目按功能对齐，不强制。

### 6.3 Bounds

- EG 明确“变形后 bounds 不更新”（`mesh_deformations.md:60-69`）。
- 本项目第一年沿用静态 bounds；如果变形导致明显裁剪，记录已知限制，第二年可选 CPU/GPU bounds 更新。

## 7. Mesh 资源与共享

- 同一 mesh 的多个实例共享骨骼权重/BlendShape 数据；每个实例有自己的变形顶点区域。
- `SharedMeshTracker` 引用计数；mesh 不再被引用时释放变形缓冲。
- `PushMeshDataSystem` 参考：`$EG/.../PushMeshDataSystem.cs:16-669`（包括 mesh hash、ref count、buffer 布局）。

## 8. 限制与降级

- 无 compute shader：禁用变形系统，实体渲染 bind pose + 警告。
- BlendShape 目标数超过上限：报错/截断（显式开关）。
- 骨骼数超过上限：报错；第一年 dense 4 bone。
- 变形缓冲分配失败：该 batch 回退 bind pose + 警告。

## 9. 验收

- glTF skin 场景：角色动作（骨骼矩阵每帧变化）渲染正确；forward/deferred/prepass/shadow 一致。
- BlendShape 场景：权重动画正确；目标数在限制内。
- 1000 个变形实例：GPU 缓冲分配/回收无泄漏；帧率可接受。
- 变形 + 运动矢量：相机移动时无异常拖影（第一年至少相机 MV）。
- 单元测试：buffer 分配/索引、权重上传、双缓冲切换。

## 10. 参考代码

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
