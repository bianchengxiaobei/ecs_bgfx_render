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
| D23 | source 模式暂时关闭 GPU shadow culling/indirect，shadow 走 CPU per-request 剔除 + persistent `ShadowInstanced`；避免 GPU caster 数据要求每实例 world 矩阵 | M2 实施决策 |
| D24 | prepass/GBuffer instanced 复用 `forward_instanced.vs.bin`：三者片元输入相同（`v_worldPos/v_normal/v_tangent/v_bitangent/v_texcoord0`），只新增 `PrepassInstanced`/`GBufferInstanced` program 选择与 manifest 条目，避免新增 VS 和 DXBC 重编译 | M3 实施决策 |
| D25 | source deferred 只在 `m_gbufferDrawList` 非空时启用；否则回退 forward。deferred 的 forward-only 补绘制依赖 `m_forwardOpaqueDrawList`，unlit 使用 `ForwardUnlit`/`ForwardUnlitInstanced` | M3 实施决策 |
| D26 | 持久实例布局固定为 128B：`i_data0..3` 当前 world、`i_data4..7` 上一帧 world；`motion_vectors_instanced.vs` 复用 `motion_vectors.fs`。当前所有 opaque batch 都参与 MV，静态 batch 过滤留作后续优化 | M3 实施决策 |
| D27 | 透明 source 将 batch 按 RenderWorld slot 展开为单实例 `DrawItem`，每个 item 绑定持久 buffer 的单个 instance range，保持逐 item back-to-front 排序；后续大规模透明改为 batch 内排序/上传 | M3 实施决策 |
| D28 | Unlit/ForwardOnly 使用独立 `forward_unlit.fs`（baseColor/alpha + alpha clip），复用 `forward.vs`/`forward_instanced.vs`；`forwardProgramPass` 按 `material.type` 选择 `ForwardUnlit`/`ForwardUnlitInstanced`，覆盖 reference/source、forward/deferred 与透明 unlit | M3 实施决策 |
| D29 | `RenderFilterSettings` 在 `BatchTable` 内去重为 `BatchFilterSettings` 表，`BatchKey.filterIndex` 固定；`DrawItem` 携带 light layer/shadow/motion/receive/static flags，reference 与 source 共用 pass mask 裁剪规则 | M3 实施决策 |

## 2. 风险登记

### 高风险

| 风险 | 触发信号 | 影响 | 缓解 |
|---|---|---|---|
| M2 的持久实例 buffer/上传路径不达 60fps | Gate A 失败 | 整个 12 个月计划失效 | 先做 spike；优先 CPU 可见压缩；准备模式 B（compute compaction/indirect） |
| 逐实例属性 shader 面太大 | M5 延期 | 全 pass 返工 | 先固定 128B 布局 + 生成 offset；只改必要 pass；纹理 fallback 保底 |
| 1M CPU 剔除超预算 | Gate B 失败 | 帧率不达标 | 两级剔除、chunk/batch AABB、SIMD、并行；LOD grace 缓存 |
| 变形（skinning/blendshape）工作量被低估 | M7/M8 延期 | T1 不完整 | 第一年 dense 4-bone；BlendShape 限 8 target；sparse/8-bone 延后 |
| 单人 12 个月覆盖全 T1 不现实 | 任何月份 >1.5 倍延期 | 质量下降/延期 | 明确简化项；Gate 优先级；必要时把 M10/M11 部分功能推后 |
| DXBC `forward.fs -O 3` 单变体约 8 分钟，全量构建会阻塞开发 | `hbg_shaders` 构建超时/占用 CPU | 每次 C++ 构建被拖慢数十分钟 | M0 使用预生成 shader + `HBG_BUILD_SHADERS=OFF`；只改 shader 时按需重编译；M11.0 优化 shader 工具 |

### 中风险

| 风险 | 缓解 |
|---|---|
| bgfx 图形阶段无 storage buffer，属性只能 attribute/纹理 | 已写入设计；128B 预算 + 纹理 fallback；shader offset 生成 |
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
2. 蒙皮：dense 4-bone；sparse/8-bone 第二年。
3. BlendShape：≤8 target；超出限制/报错。
4. Lightmap：预烘焙 color + shadowmask；direction 可延后；不烘焙。
5. SH：per-instance + ambient/blend；custom 网格插值简化；不做 APV/Probe Volume。
6. 编辑器：DebugUI Inspector + JSON；不做 Unity Editor。
7. 拾取：单选/框选 + 简单轮廓；include/exclude 第二年。
8. 属性：128B attribute + 纹理 fallback；超大自定义属性集第二年。
9. 材质：按 batch 绑定；不做 bindless。
10. 资产：sidecar 二进制实例；glTF 扩展作为补充。

## 4. 已知限制（必须写进最终 README）

- 不支持 Unity Shader/HDRP 资产直接复用；需要移植/重写 shader。
- 不支持 Unity Editor/SubScene/Baker/Companion 组件。
- 变形后 bounds 不自动更新（第一年与 EG 一致）。
- 透明大规模实例性能不保证。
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

