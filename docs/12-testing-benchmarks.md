# 12 测试与性能基准

## 0. M0 基线（已完成）

来源：`renderer/`（hdrp-bgfx `5e74621` + 工作区未提交改动），新项目 `vs2022-local` Debug。

| 项 | 结果 |
|---|---|
| Debug `ctest --preset vs2022-local-debug` | **3/3 passed** |
| RelWithDebInfo `ctest --preset vs2022-local-relwithdebinfo` | **3/3 passed** |
| `hbg_tests` | **235 cases / 29,395 assertions** |
| `hbg_idl_check` | pass |
| `ecs_graphics_tests` | **211 cases / 15,917 assertions**（100k entt 实体、组件、LOD/bounds/motion/frozen、RenderWorld slot/batch mapping、1M render slot/BatchTable churn、结构变更回收、InstanceStore 多 chunk 增长、extraction、dirty tracker/observer、AssetRegistry、sidecar、instance/scene/glTF import、morph、lightmap、SH probe、MaterialOverride、ECS→RenderScene bridge、scene streaming chunk/refcount、batch/GPU/upload、culling/LOD/split/draw command、多 view、Hi-Z、picking、64-bit sort、property layout/texture、deform/stability） |
| D3D11 `--gfx-test` | exit 0，`draw=2 compute=1 textures=5 triangles=24` |
| Vulkan `--gfx-test` | exit 0，同上 |
| D3D11/Vulkan `--render-test`（BoxTextured） | 两张 1280×720 截图 **0 diff**（Debug + RelWithDebInfo） |
| Shader seed | manifest **796 outputs / 796 非空 / 0 缺失**；`--check` 校验通过 |
| 基线 diff | 55 modified / 7 untracked；`renderer/baseline/git-diff.patch` |

已知限制：DXBC `forward.fs -O 3` 单变体约 7–15 分钟，全量重建成本高；当前本机 seed 已完整（798/798），默认 lit forward、透明、normal/mask/alpha-clip、double-sided 的 D3D11 截图均与 reference 逐字节一致。M0 用 `renderer/shaders/build` 预生成二进制并关闭 `HBG_BUILD_SHADERS`；全量 shader 编译不在每次 C++ 构建里触发。Vulkan smoke 偶发 `VK_ERROR_DEVICE_LOST`，CI 串行执行并重试，`-SkipVulkan` 可隔离。


## 0.1 M1 当前基准（2026-11-18）

`tools/bench_static_scene.cpp`，1,000,000 个静态实例，1M slot 无泄漏：

| 项 | Debug | RelWithDebInfo |
|---|---|---|
| 实体导入（entt + 5 组件 + StaticTag） | 13,863 ms | **725–758 ms** |
| 全量提取到 RenderWorld | 21,141 ms | **854–978 ms** |
| 结果 | 1,000,000 entities / slots / live | 1,000,000 entities / slots / live |

说明：当前基准只覆盖 CPU 侧实体创建与提取，不包含 DrawList/DrawCommand/GPU 上传；后者在 M2 之后接入。

M1 旧路径渲染 smoke（`tools/ecs_render_smoke.cpp`，3 个静态 cube，1280×720）：

| 项 | D3D11 | Vulkan |
|---|---|---|
| ECS→RenderScene 路径 | exit 0，`draws=34`，`opaque=3` | exit 0，`draws=34`，`opaque=3` |
| 与直接 `RenderScene` 参考路径截图 | **byte_diff=0** | **byte_diff=0** |

说明：这是 bridge 正确性验证；M1 阶段尚未渲染 1M。当前 1M Gate A 已由 M2 的 `--ecs-bench` 批处理/实例化路径覆盖。

## 0.2 M2 批处理基础（2026-11-18）

`src/ecs_render/batch_key.h`、`batch_table.*`、`graphics_archetype.*` 已实现并通过单元测试：

- 同 key 超过 `maxEntitiesPerBatch` 自动拆批；释放的 slot 复用；空批按 grace frames 延迟 GC。
- 逻辑 instance range 使用 best-fit 分配，GC 后相邻区间合并复用。
- `GraphicsArchetype` 按属性排序生成稳定 `layoutId`，registry 去重；容量由 fixed/property 字节计算。
- `GpuAllocator` 已移植 `HeapAllocator` 的 SizeBin best-fit/coalesce/endpoint 逻辑；10 个 allocator 测试（含 200 次随机分配/释放 fuzz）通过。
- `InstanceStore` 已接入持久 `StorageVertex` buffer：stride 对齐分配、复用、物理容量倍增、CPU shadow 保数据、非法写范围/配置测试。
- `UploadQueue` 已完成 CPU staging、相邻区间合并、重叠拒绝、3 帧 in-flight ring 与统计；真实 `bgfx::update` 路径由 smoke 覆盖。
- `DirtyTracker`/`DirtyObserver` 已完成按 kind 的连续 slot 区间、added/removed 去重和 entt observer；`extractDirty` 只刷新脏 slot，测试覆盖 observer patch、增量更新和移除。
- `BatchTable` 已接入 `InstanceStore`：每批 GPU range、`gpuInstanceIndex`、GC/clear/析构释放；`EcsBatchBuilder` 写 128B 实例（当前/上一帧 world）、聚合 bounds。
- `EcsBatchBuilder::update(dirty)` 已接入 `DirtyTracker`：只上传脏 transform、迁移 mesh/material key、释放/清零移除 slot、重算受影响 batch bounds；测试覆盖增量 transform、移除缩 bounds、material 迁移、retired slot 复用无重叠上传。
- `EcsBatchDrawSource` + `ForwardRenderer::setDrawSource` 已接入：opaque 每 batch 一个 persistent `DrawItem`；透明 batch 按 RenderWorld slot 展开为单实例 `DrawItem`，保持逐 item 深度排序；ForwardRenderer 用持久 buffer + `firstInstance/count` 提交 forward opaque、prepass、GBuffer/deferred、motion vectors、shadow caster 与透明。
- `BatchTable` 维护 `BatchFilterSettings` 表；`EcsBatchBuilder` 按 `RenderFilterSettings` 去重并写入 `BatchKey.filterIndex`；source/DrawList 将 `lightLayerMask`、shadow casting、motion mode、receive/static shadow flags 写入 `DrawItem` 并参与 pass mask 过滤。
- `PassId::PrepassInstanced`/`GBufferInstanced` 复用 `forward_instanced.vs.bin`（prepass/gbuffer 片元输入与 forward 一致）；`PassId::MotionVectorsInstanced` 复用 `motion_vectors.fs.bin`；source 分支构建 prepass/gbuffer/motion 列表，`m_gbufferDrawList` 非空时启用 deferred，否则回退 forward。
- `drawShadowBatch` 支持 persistent range；source 模式关闭 GPU shadow culling/indirect，改用 CPU per-request 剔除。`--shadows` smoke 增加地面接收阴影。
- `ecs_render_smoke` 新增 GPU 集成检查：创建 64KiB `InstanceStore`，通过 `UploadQueue` 写入并分配触发 128KiB 增长；D3D11/Vulkan Debug 均 exit 0。
- M2 ECS source smoke（3 cube，Vulkan forward）：`ecs_source=1`、`ecs_batches=1`、`draws=30`、`passes=31`（参考路径 34/31，prepass/depth pyramid/motion 已启用）；reference/ECS 截图 SHA256 仍为 `49E969...`。
- M2 shadow smoke（3 cube + ground，Vulkan forward）：`--shadows`，reference 44 draws / ECS 38 draws，reference/ECS SHA256 一致 `7345AF...`。
- M3 deferred source smoke（3 cube）：`--deferred`，`deferred_active=1`；reference 39 draws / ECS 33 draws；D3D11、Vulkan 各自 reference/ECS 逐字节一致，且无 shadow 时两后端 SHA256 均为 `22B8AC...`。
- M3 deferred + shadow smoke（3 cube + ground）：reference 50 draws / ECS 41 draws；D3D11 与 Vulkan 各自 reference/ECS 一致（两后端之间仍有正常后端差异）。
- M3 motion smoke（3 cube，`--motion`，上一帧 world 左移 0.5m，debug 视图）：Vulkan forward reference 34/31、ECS 30/31；Vulkan forward + shadow 44/35、ECS 38/35；D3D11/Vulkan deferred reference 39/33、ECS 33/33；所有 reference/ECS 及后端间 SHA256 均为 `C007F2...`，debug 图像约 48.5k 非黑像素、2 种颜色，确认 `i_data4..7` 上一帧矩阵被实际使用。
- M3 transparent smoke（3 个重叠 cube，`--transparent`，D3D11/Vulkan）：reference/ECS 均 `draws=8`、`passes=8`、`ecs_transparent=3`，SHA256 均为 `677667A7F8DC90F369E63AE50DEB06A4FBB38C771F30F3BE275D1AC801733B71`；ECS 为每个透明实例单独绑定持久 range，reference/ECS 逐字节一致。D3D11 同哈希已复核；reference/ECS 逐字节一致。
- M3 ForwardOnly/Unlit smoke（3 个 cube，`--unlit`）：D3D11/Vulkan 的 forward 与 deferred、reference/ECS 均 `draws=34/30`、`passes=31`，SHA256 均为 `220AC8E54ECA9405F8116F44FDD06E1E2EF8F6BBB34D688C636130F8370EF215`；图像含约 48.5k 个非背景像素。`--unlit --transparent` 的 D3D11/Vulkan reference/ECS 均为 `draws=8`、`passes=8`、`ecs_transparent=3`，SHA256 均为 `13223CC7D675DFB7EFC58C4B46AF22EF0774671DDFC9A8BEDCF9A1E6A8E0CC73`。
- M3 filter smoke：`BatchFilterSettings` 单元测试覆盖 filter 表去重、不同 filter 拆批、filter 更新迁移、`ShadowsOnly`/`Off`/`Camera` pass mask 与 light layer；默认 Vulkan forward/deferred/transparent/motion 与 D3D11 deferred/unlit 哈希均未变化。
- M3 dynamic 10k smoke（`ecs_render_smoke --dynamic=10000`）：
  - 每帧更新 `LocalToWorld`、`BuiltinMaterialPropertyUnity_MatrixPreviousM`、`WorldRenderBounds` 和 `RenderFilterSettings`，先 `extractDirty`，再 `EcsBatchBuilder::update`，最后 `EcsBatchDrawSource::rebuild`；reference 路径同步更新对应 `RenderObject`。
  - `--frames=5 --shadows --toggle-filter --toggle-shadows`（Vulkan，末帧阴影开）：reference/ECS 均 10001 objects；source `ecs_batches=10`、`draws=57`、`passes=35`；截图 SHA256 均 `04AC424D551CAA1B420AB4924EDD4098D4ABB8AFE8CAAD0E3FE51805CD7C3C00`。
  - `--frames=4 --motion --toggle-filter`（Vulkan，motion debug）：reference/ECS 均 10000 objects；source `draws=57`、`passes=31`；截图 SHA256 均 `1DA6D17ECCC74987F324633CF71D60A381BFB16D47E8294CA722ED6659A95CB7`。
  - `--frames=4 --dynamic=10000`（Vulkan，仅动态 transform）：reference/ECS 截图 SHA256 均 `9FB2C8FD0C161B3E2282F2E1AD78CC4786CBF30B30AB9DB2EC70DDCE7DE536F8`；`ecs_last_slots=10000`、`ecs_last_bytes=1,280,000`，证明增量更新只写脏 slot。
  - filter 切换帧会迁移 batch，迁移时旧 slot 清零：`ecs_last_slots=10,313`、`ecs_last_bytes=1,320,064`（313 个额外 zero write，≤2×），不是全量重建。
  - `--frames=5 --deferred --shadows --toggle-filter --toggle-shadows`（D3D11）：reference/ECS 截图 SHA256 均 `2713EA93EED97133E59B7CC5438E69FEA5ABCC489B1BB992BE73299F6521ED52`。
- M3 Gate A2 组合基准（`ecs_render_smoke --ecs-bench --dynamic=10000`，990k static + 10k dynamic，合计 1M，RelWithDebInfo，1920×1080）：
  - `--ecs-bench` 与 `--dynamic` 合计算例；static visible 90k、dynamic visible 10k；`batch_active=1000`、capacity 1M，初始上传 `1,000,000 slots / 128,000,000 bytes`，随后每帧仅 `10,000 slots / 1,280,000 bytes`。
  - Vulkan forward（no shadow）：`ecs_batches=100`、`visible_instances=100000`、`draws=237`、`passes=31`；steady **7.7–9.9 ms（100–130 fps）**，GPU 2.0–2.1 ms；`patch/update/rebuild` 约 3.7/4.6/0.1 ms。
  - D3D11 deferred（no shadow）：`ecs_batches=100`、`visible_instances=100000`、`draws=240`、`passes=33`；steady **7.9 ms（126 fps）**，GPU 5.2 ms。
  - Vulkan forward + shadow：`draws=548`、`passes=35`、`visible_instances=100001`（含 ground）；steady **10.5 ms（95 fps）**。D3D11 deferred + shadow：`draws=551`、`passes=37`；steady **14.2 ms（71 fps）**。
  - Vulkan + shadow + filter/shadow toggle：`draws=533`、`ecs_batches=102`、`visible_instances=100003`；steady **16.5 ms（60.6 fps）**；末帧迁移 `10,002 slots / 1,280,256 bytes`，仍为增量迁移而非全量重建。
  - `sync(..., includeObjects=false)` 跳过 990k static `RenderObject`；source-only 桥只保留 mesh view。组合路径显式 `DirtyTracker::mark` 写入 10k 脏 slot；单独 10k dynamic smoke 仍走 observer/patch 路径，旧哈希不变。
  - `EcsBatchDrawSource::rebuild` 对 opaque-only 场景跳过 transparent slot 扫描，1M 静态 source 初始化从 9–30 ms 降到 0.1–0.3 ms。
  - 截图：Vulkan no-shadow `7FD538526FBC064B271457D2D08755C70D193418BBA97F94F862A590EAC4C996`；D3D11 deferred no-shadow `D14D7ECBDD1D48803401625719FBD7D9B6EDE7D57624317465B33C423070327B`；Vulkan shadow `F318C4BC34AF41A75D8DDE7A9E979780E870CE3573E032FB249B3F48BBDA2816`。
- M2 Gate A 1M 静态基准（`ecs_render_smoke --ecs-bench`，RelWithDebInfo，1920×1080，100k visible）：
  - 场景：1,000,000 个静态实例；前 100,000 个组成 400×250 可见网格，其余位于远平面外；相机固定，static filter motionMode=Camera。
  - `sync(..., includeObjects=false)` 跳过 1M 个 `RenderObject`，避免 `ForwardRenderer::init` 构建 1M 参考 draw item；source 仍通过 bridge 的 mesh view 绑定。
  - Vulkan forward：`batch_active=1000`、`ecs_batches=100`、`visible_instances=100000`、`draws=227`、`passes=30`；steady frame **2.3–3.6 ms（278–427 fps）**，GPU frame 1.7–1.9 ms。
  - D3D11 deferred：`ecs_batches=100`、`visible_instances=100000`、`draws=230`、`passes=32`；steady frame **2.8–4.0 ms（249–360 fps）**，GPU frame 1.7–1.8 ms。
  - 初始上传 `1,000,000 slots / 128,000,000 bytes`；随后每帧空 dirty update 均为 `0 slots / 0 bytes`。
  - `BatchTable`：1000 active batches、1,000,000 capacity、128,000,000 GPU bytes；`InstanceStore` physical/used 均 128,000,000 bytes。
  - 初始化：import 约 0.45–1.1 s、extract 约 0.48–0.92 s、batch build 约 1.35–2.14 s、source rebuild 0.1–0.3 ms（opaque-only 跳过 transparent slot 扫描；优化前 9–30 ms）。
  - `bgfx::Stats::gpuMemoryUsed` 还包含后端/driver 记账（D3D11 约 1.5–1.9 GB），ECS 自身 batch/store 占用以上表 128 MB 为准。
  - 截图：Vulkan `2B4544A0428A2D55C0BA0CA27D9EFE955CDD0F60CD3326DC234E617A5BADCBB0`；D3D11 deferred `7BCA71D19481B491950E848CDCDA3150B84082C7C10C66819F02A6CBF6808330`。
- 当前测试总量 **86 cases / 1084 assertions**；Debug/RWDI `ctest` 均 **3/3 passed**。

## 0.3 M11/M12 当前记录（2026-11-22）

- 测试：`ecs_graphics_tests` **211/15917**；`hbg_tests` **235/29395**；Debug/RWDI `ctest` 均 **3/3**（Debug 约 20s，1M churn 约 10s；RWDI 约 2.7s）。
- M11 冻结静态：`--static=1000 --freeze-static` D3D11/Vulkan hash `1975C049A0EFDFC8D4CF252B53E1C00B906A7B857524494281A17FFE589707E6`；默认冻结 hash `49E96902A514777DB3F15C4E8F1CAE6F050D9DD25C3CC45D628433F1A56BE45F`。
- M11 材质：mixed `B3217CB95B93235BE98E8421523C7FAC5346E63D8F5CE6559C402B93AE8A87A9`；default runtime `C12BB18809171804B0D69F5690561606825B25D775E3D62A71DEABD0E63CEA04`；deferred `B7A2006009676DFD1D7D4CC2A136DA7ACE235854D7A7249FC2D7F875469B38C8`；static1000 runtime `E60ECB13B9290A7FF4570ABF9DC0624B48F13FEF9F36A4A18BD3F5FDFEF9CF92`。
- M11 多视图（320×180，17 views）：D3D11 `FC51DA1F4E5B8A55C045B6CE083D174BB5591B42B077899E367DE5CCAF80CEF7`；Vulkan `96C9DF6B009AD78BDABA26744EA7D67049942A40BB7CC1C4554A000AA8BA8350`；`uniform_split_views=17`、`per_instance_split_views=0`。
- T2-04 CPU fallback（320×180，D3D11/Vulkan 同 hash）：dense skin `8B0C3173D1AB44BA57FBC1A0463671BD8CC0197BC9DA88463981838D063F45F6`；dense skin+morph `8BF8F9F76E4DEFD8223FA28EE6C0C67D831107ADD6174243B831F45E005E23C3`；sparse 8-influence `628C0DBA5FE4CAA475AAD3FA4F53386F9074164848516DA01343DD6E48036FC2`；sparse+morph `E9CD57A41A5EECE1CFEDA499DB30C2AD124664AE9E5A0844A954676FD4C9E7FD`；CPU 均为 `skin_compute=1`、`skin_dispatches=0`，与 GPU compute 截图逐字节一致。
- T2-04 variable sparse >8（320×180）：`--skin-sparse-12` 使用 12 influences / 12 bones，D3D11 GPU/CPU 与 Vulkan 同 hash `681119D6EABBE277101FBB34E8EEFC2996B3D1A00EF2E23F0CA13652E80430FA`；CPU `skin_dispatches=0`，`resource-live live=0 leaked=0`。glTF 单测覆盖 `JOINTS_2/WEIGHTS_2` 导入，`SkinInfluenceRange.count=12`。
- T2-07 变形 bounds（320×180）：`--skin-bounds-test` 静态 bounds 在原点、skin 平移到 x=20、相机对准 x=20；默认静态路径 `visible_instances=0`，`--skin-bounds` 后 D3D11 GPU/CPU 与 Vulkan 同 hash `9B69A19D8E8E7913C7117C5CADF5970F6EC1948A07815EFF0877B1AE5F01783D`（空白基线 `6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93`），`skin_bounds=3`。1000 instances 最终帧 `skin_bounds_ms≈0.575`（含为 bounds 强制的 CPU LBS）。
- T2-03 skinned pick/outline（320×180，同一 x=20 场景）：`--pick=0.5,0.4` 在 D3D11 GPU/CPU 与 Vulkan 均输出 `selection: slot=1`，截图 hash `8ED819B7B8835D0EDF46655F275F7A10B623DAC86F0B2822DFE56A246C42004A`；`--select=1` 的变形轮廓 D3D11 GPU/CPU hash `701160A805E41E4D59F998D74300DE03B03BD9199F864D79D37D7F0C8EBA5CFA`，Vulkan `C1135581A30B30F972ED7C15D88EAF05D0AF1E1844D2CF53740DEB425F0D42A0`。默认 vertex-LBS 仍按 bind pose，文档已明示。
- T2-03 entity index include/exclude（同一场景，D3D11）：`--pick-include-entity=1` 仍输出 `selection: slot=1` 且 hash 不变；`--pick-exclude-entity=1` 输出 `selection: none`（截图不画轮廓，故 hash 与 pick 图相同）。单测覆盖空 include、exclude 与 entity+slot 交集。
- D3D11 lit forward / 透明 / normal-mask-alpha / double-sided：`49E969…` / `677667A7F8DC90F369E63AE50DEB06A4FBB38C771F30F3BE275D1AC801733B71` / `EB1646D3CC7EB5EA7F2D1B00D873D60C0F1DD0853660EE62F7BECDC1AC39C575` / `5B8474E5C122DD2F2641AE893FFF47A98D3B0E09564EA1A037D5C46EE6E1FEB5`，reference/ECS 逐字节一致。
- M12 1M/100k 性能（1280×720，60 帧）：1M D3D11 steady 1.996ms/500.9fps、Vulkan 1.567ms/638.4fps；100k D3D11 1.713ms/583.8fps、Vulkan 1.868ms/535.2fps。1M `batch_active=1000`、`ecs_batches=100`、`visible_instances=99200`、`batch/store=128,000,000B`；100k `batch_active=100`、`batch/store=12,800,000B`。
- M12 内存：1M `gpu_memory` D3D11/Vulkan 1,089,847,296 / 564,768,768B，100k 826,933,248 / 449,556,480B；`rt_memory=123,337,552B`；所有 smoke `resource-live live=0`。CI 预算 768MiB/384MiB/2GiB/512MiB。
- M12 CI：`tools/ci_regression.ps1` 覆盖 ctest/IDL/shader manifest 校验/M11/M12 截图/CPU skin fallback/sparse/sparse+morph/sparse-12/1000 sparse/deformed bounds 静态裁剪对照/skinned pick/outline/entity filter/command/fallback/1M benchmark；D3D11+Vulkan 全量（含 1M benchmark）PASS，Vulkan transient failure 由重试处理；`-ShaderBuild` 仍为可选全量 O3 重建。1M 320×180 bench：`store_physical=512,000,000`、`batch_gpu_bytes=256,256,000`、`gpu_memory 约 0.64–1.33 GB（驱动记账波动）`、`rt_memory=56,675,752`。
- Shader seed：补齐 `forward.fs.2..7`、`forward_buffer.fs.1..5` 与全部 debug DXBC/SPIR-V；T2-04 新增 sparse skin DXBC/SPIR-V；manifest **798/798**，`shader_build.py --check` 为 0 missing。

## 1. 测试分层

### 1.1 单元测试（doctest）

| 测试 | 内容 | 参考 |
|---|---|---|
| `test_render_world` | slot 分配/回收/迁移；1M 预分配；无泄漏 | `docs/03` |
| `test_dirty_tracker` | 按 kind 区间合并、consume/clear、added/removed 去重、observer + 增量 extraction | `docs/03` |
| `test_batch_table` | BatchKey 去重、容量拆分、slot 复用、GC、instance range 合并、bounds | `docs/04` |
| `test_batch_gpu` | 每批 GPU range、`gpuInstanceIndex`、GC 释放/复用、非法 archetype、clear/析构释放 | `docs/04` |
| `test_batch_builder` | BatchKey 分组、filter 表/index、slot 映射、128B transform/prevWorld 写入、batch bounds、上传统计、GPU 配置失败、filter 变更迁移 | `docs/04` |
| `test_batch_draw_source` | 每 batch persistent DrawItem、透明 batch 逐实例展开/排序/range、mesh view/material/instance range、forward/prepass/GBuffer/motion/shadow pass mask、filter 字段/pass mask、缺失 mesh view 跳过 | `docs/04` |
| `test_gpu_allocator` | best-fit、对齐、释放/coalesce、Resize/增长、sub-block、double release、随机 fuzz、validate | `$EG/.../HeapAllocator.cs` |
| `test_instance_store` | stride 分配、复用、物理增长/保数据、写范围/对齐、非法配置 | `docs/04` |
| `test_upload` | 脏区间合并、重叠拒绝、stride/范围校验、帧在飞回收、空 flush | `docs/04` |
| `test_instance_layout` | 属性 offset、attribute 顺序、纹理 fallback | `docs/06` |
| `test_culling` | 视锥、LOD、split、receiver planes、可见位图 | `$EG/.../EntitiesGraphicsCulling.cs` |
| `test_frustum_planes` | Intersect2/NoPartial 与参考实现一致 | `$EG/.../FrustumPlanes.cs` |
| `test_draw_command` | bin/排序/命令/range 生成、4096/512 限制 | `$EG/.../DrawCommandGeneration.cs` |
| `test_asset_pipeline` | glTF/sidecar/ecsinst 解析、错误处理 | `docs/07` |
| `test_deformation` | buffer 分配/索引/双缓冲/权重 | `docs/08` |
| `test_lightmap_probe` | 索引/ST/SH 插值 | `docs/09` |
| `test_picking` | entity ID 编码/读回 | `docs/09` |

### 1.2 黄金截图（golden）

场景：

| 场景 | 内容 |
|---|---|
| `m_ecs_static_1m` | 1M 静态实例、同材质/多材质、主相机 + 4 级联 |
| `m_ecs_dynamic_10k` | 10k 动态 + 990k 静态；运动矢量、prevWorld |
| `m_ecs_lod` | LOD 组、距离切换、grace、force low LOD |
| `m_ecs_props` | 逐实例颜色/自发光/裁剪/金属度/光滑度 |
| `m_ecs_shadow` | 方向光 + point/spot、alpha clip、cascade |
| `m_ecs_skin` | glTF skin、dense 1/2/4、variable sparse（含 >8）、deformed bounds |
| `m_ecs_morph` | BlendShape 目标/权重 |
| `m_ecs_lightmap` | 预烘焙 lightmap + shadowmask |
| `m_ecs_probe` | SH 探针（custom/blend） |
| `m_ecs_occlusion` | 大量遮挡/被遮挡实例 |
| `m_ecs_picking` | 选中/轮廓/Inspector |

验收：

- D3D11/Vulkan 截图 PSNR/像素 diff 在阈值内；
- 同一后端重复渲染一致（确定性）；
- 与 hdrp-bgfx 旧 `RenderScene` 路径对比（同几何/材质）差异可解释。

### 1.3 性能基准（必测）

| 指标 | 目标 |
|---|---|
| 1M 总量 / 100k 可见 / 主相机 + 4 级联 | 1080p60 |
| CPU 阶段 | extraction/culling/sort/upload/drawSubmit 分解 |
| GPU | frame time、pass 时间（若 timer 可用） |
| 内存 | CPU RSS、VRAM、GPU buffer 使用 |
| Draw | draw call、DrawCommand、DrawRange、实例数 |
| 上传 | 每帧字节、区间数 |
| 缓存 | 静态场景每帧上传≈0、LOD 未变时重算≈0 |

命令（当前 smoke 工具）：

```powershell
.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe `
  --mode=ecs --ecs-bench --backend=vulkan `
  --width=1920 --height=1080 --frames=120

.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe `
  --mode=ecs --ecs-bench --backend=d3d11 --deferred `
  --width=1920 --height=1080 --frames=120

.\build\vs2022\tools\RelWithDebInfo\ecs_render_smoke.exe `
  --mode=ecs --ecs-bench --dynamic=10000 --backend=vulkan `
  --width=1920 --height=1080 --frames=120
```

输出 CSV/JSON：`--ecs-stats=out.csv` 仍待接入；当前输出单行 `bench` 统计，含 `patch_ms`/`dirty_ms`/`update_ms`/`rebuild_ms`/`render_ms` 阶段均值、batch/store 内存、draw/pass 和可见实例数。

### 1.4 压力/稳定性

- 1M 实体生成/销毁 10 次：无泄漏、无崩溃。
- GPU buffer 增长到 1GiB：正确复制/更新 handle。
- 结构性变更每帧（生成/销毁 10k）：不崩溃、最终一致。
- 多相机/多 view（主相机 + 4 级联 + 4 probe）：性能可接受。
- 设备丢失/最小化：不要求（第一年）。

## 2. 测试工具

- 复用 hdrp-bgfx：
  - `ctest` / doctest
  - `tools/idl_gen.py --check`
  - `tools/shader_build.py`
  - `--render-test`、`--screenshot`、`--gfx-test`
- 新增：
  - `--ecs-bench`：固定相机轨迹/固定帧数，输出统计。
  - `--ecs-stats`：CSV。
  - `tests/golden` 脚本：调用 exe 截图 + 比较。
- 截图比较：
  - 优先像素 diff + PSNR；允许阈值按 pass 配置。
  - 基线图片存入 `tests/golden/baseline/<backend>/`。

## 3. CI 流程（本地/远程）

```text
1. configure + build (Debug / RelWithDebInfo)
2. ctest（单元）
3. idl check
4. shader build（D3D11 + Vulkan）
5. gfx-test
6. 旧 RenderScene 回归截图
7. ECS 黄金截图（子集）
8. 1M 性能基准（至少一个后端）
9. 输出报告（失败用例、diff、性能）
```

第一年单人可在本地脚本执行；CI 可选。

## 4. Gate 对应的测试

| Gate | 必测 |
|---|---|
| A | 1M 静态/100k 可见/1080p60；持久 buffer；无全量拷贝 |
| A2 | 10k 动态 + 990k 静态；全 pass 实例化 |
| B | 1M + 4 级联；共享可见列表；CPU 预算 |
| B2 | 逐实例属性全 pass 正确 |
| C | T0 功能矩阵；统计/调试 |
| D | 蒙皮/BlendShape |
| E | Lightmap/SH |
| F | Hi-Z/拾取/Inspector |
| G | 功能矩阵 ≥90%；1M 稳定；CI 回归 |

## 5. 参考测试

- hdrp-bgfx 现有 `tests/`（doctest，231+ cases；`hbg_tests`）。
- hdrp-bgfx 的截图/PSNR 对比流程（`--render-test`/`--screenshot`）。
- Entities Graphics 的测试思路（但 C# 测试不能直接复用）：
  - `$EG/Unity.Entities.Graphics.Tests/FrustumPlanesTests.cs`
  - `HeapAllocatorTests.cs`
  - `SparseUploaderTests.cs`

## 6. 验收

- 所有单元测试通过；新增测试覆盖核心模块。
- 黄金截图在阈值内；旧 renderer 场景无回归。
- 1M 场景性能达到 Gate 目标；统计可复现。
- 失败时有明确日志/截图/diff，便于定位。














