# 15 实现工作流与完成定义

> 当前阶段测试策略（2026-11-20）：暂不测试大分辨率渲染，功能开发期间只跑小分辨率；默认 **1280×720**（渲染 smoke/截图使用 `--width=1280 --height=720`）。大分辨率（1080p/更高）留到功能完成后的最终验收，已有 1080p 基准数据仅作历史记录。


## 1. 每个任务的执行步骤

对 `docs/13-milestones.md` 中的每一项：

1. **读参考**
   - 打开该项列出的 `$EG` / `$HBG` 文件与行号；
   - 确认输入/输出/边界条件；
   - 如果参考代码与 bgfx 约束冲突，在任务记录中写明替代方案。
2. **写验收**
   - 先写/更新测试（单元/截图/基准）；
   - 明确“完成”的可验证条件。
3. **实现最小版本**
   - 先正确，再优化；
   - 不引入未在文档中的依赖/框架。
4. **回归**
   - 运行相关的 `ctest`、旧 renderer 截图、新 ECS 截图；
   - D3D11 + Vulkan 至少各跑一次（涉及渲染时）。
5. **记录**
   - 勾选 `docs/13-milestones.md`；
   - 更新 `docs/11-hdrp-bgfx-changes.md` 的符号/行号；
   - 如偏离设计，先更新 `docs/14-risks-decisions.md`。

## 2. 代码风格

- C++20；`/W4 /permissive- /Zc:preprocessor`（沿用 hdrp-bgfx）。
- 命名空间：
  - `hbg::ecs`：ECS 数据/系统；
  - `hbg::ecs_render`：批处理/剔除/上传/命令；
  - `hbg::ecs_asset`：资产/导入；
  - `hbg::ecs_deform`、`hbg::ecs_occlusion`、`hbg::ecs_lighting`、`hbg::ecs_debug`；
  - renderer 保持 `hbg::render` / `hbg::gfx` / `hbg::shader`。
- 文件命名：小写下划线（与 hdrp-bgfx 一致）。
- 避免异常用于控制流；错误用 `bool + error string` 或日志 + 返回空。
- 热路径：
  - 不用 `std::string`/`std::function`/虚函数逐实例调用；
  - 不在每帧分配 STL 容器（使用预留/对象池）；
  - 不在 Job 中调用 bgfx。
- 单位/坐标：与 hdrp-bgfx 一致（Mat4 列主序、AABB、右手/左手按现有实现）。
- 注释：只写“为什么/约束”，不写显然的“是什么”；允许引用 `docs/` 与源文件行号。

## 3. 数据布局规则

- 组件必须是 trivially copyable，尽量 ≤64B；避免 `std::vector`/`std::string` 成员。
- `RenderWorld` 的 SoA 数组使用 `std::vector<T>` + `reserve`；1M 场景预分配。
- GPU 实例 stride 按 16B 对齐；属性偏移按自然对齐。
- 所有持久 GPU buffer 使用 `GpuAllocation`（chunk + offset），禁止裸 offset。
- slot/索引使用 `uint32_t`；1M 以内安全。
- 批次 key 用 64/128-bit 可哈希结构；避免字符串哈希进入热路径。

## 4. 线程/帧规则

- 每帧顺序见 `docs/02-architecture.md` §3。
- Job 只读写 CPU 数据；bgfx 录制在主/渲染线程。
- 结构性变更必须在 culling 前完成；渲染数据构建后不再改 ECS。
- 上传 ring 至少 3 帧在飞；不允许每帧新建 buffer。
- 并行剔除/排序使用线程本地缓冲；合并阶段避免全局锁。
- 任何并行改动必须跑 ThreadSanitizer/调试构建（如果可用）或至少压力测试。

## 5. 性能规则

- 每引入一个每帧 O(N) 阶段，必须说明 N 的上限（1M？100k？可见数？）。
- 新增每帧分配必须可解释；1M 场景禁止每帧全量拷贝。
- 静态实体必须能“零每帧成本”（除可见列表/绘制）。
- 性能回归 >5% 必须记录到 `docs/12-testing-benchmarks.md`。
- 优先优化：剔除 → 排序 → 上传 → 绘制提交；不要先做微优化。

## 6. 代码引用要求

每个任务/函数实现必须能回答：

- 对应 Entities Graphics 的哪段代码？（`$EG/...:line`）
- 对应 hdrp-bgfx 的哪段代码？（`$HBG/...:line`）
- 与参考实现的差异及原因？

示例：

```text
实现 BatchTable::findOrCreate
参考：$EG/Unity.Entities.Graphics/EntitiesGraphicsSystem.cs:2051-2132（AddNewChunks）
参考：$EG/Unity.Entities.Graphics/GraphicsArchetype.cs:57-72（MaxEntitiesPerBatch）
差异：EG 用 EntityArchetype/chunk；本项目用 BatchKey + slot 范围。
```

## 7. 构建/测试命令

```powershell
# configure (local cached dependencies; use vs2022 for FetchContent)
cmake --preset vs2022-local

# build
cmake --build --preset vs2022-local-debug
cmake --build --preset vs2022-local-relwithdebinfo

# unit tests (hbg_tests + hbg_idl_check + ecs_graphics_tests)
ctest --preset vs2022-local-debug

# IDL
py -3 renderer\tools\idl_gen.py --root renderer --check

# shader build (slow: DXBC forward.fs ~8 min/variant; use only when needed)
py -3 renderer\tools\shader_build.py --root renderer --shaderc <shaderc.exe> --bgfx-src <bgfx-src>

# render test (current M0 executable)
.\build\vs2022\renderer\Debug\hbg.exe --backend=d3d11 --render-test=<scene.gltf> --frames=3 --screenshot=out.png
.\build\vs2022\renderer\Debug\hbg.exe --backend=vulkan --render-test=<scene.gltf> --frames=3 --screenshot=out.png
```

M0 已完成的实际路径：

- 可执行文件：`build/vs2022/renderer/Debug/hbg.exe`
- 测试：`build/vs2022/renderer/tests/Debug/hbg_tests.exe`、`build/vs2022/tests/Debug/ecs_graphics_tests.exe`
- 本地 shader 二进制：`renderer/shaders/build`（`HBG_BUILD_SHADERS=OFF` 时使用）
- entt 头文件根：`E:/Learn/entt/src`

后续 `ecs_graphics.exe`（M1+）加入后，再更新本节的基准命令。

## 8. 完成定义（Definition of Done）

一个任务算完成，必须满足：

1. 代码实现 + 单元/截图/基准测试；
2. 文档/检查单更新；
3. 旧 renderer 路径无回归（涉及 renderer 时）；
4. D3D11 + Vulkan 验证（涉及渲染时）；
5. 性能在预算内（或记录偏差）；
6. 代码引用/差异说明已写；
7. 无未处理的内存/资源泄漏（`ResourceManager` 泄漏检查）。

## 9. 提交/分支约定

- 单人或小团队：`main` + 短生命周期分支（`feat/...`）。
- 每次提交聚焦一个任务；提交信息包含里程碑编号（如 `M2: persist instance buffer`）。
- 不提交生成物/临时截图；基线图片放 `tests/golden/baseline`。
- 不修改 `renderer/` 之外的上游文件；所有 renderer 改动可追溯。

## 10. 与用户/需求变更

- 用户明确“按文档一步一步实现”；偏差必须先确认。
- 未确认前，不擅自扩大范围（例如提前做 T2 功能）。
- 如果发现文档与代码冲突（例如行号/行为），以实际代码为准并更新文档。
