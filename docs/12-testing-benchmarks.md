# 12 测试与性能基准

## 0. M0 基线（已完成）

来源：`renderer/`（hdrp-bgfx `5e74621` + 工作区未提交改动），新项目 `vs2022-local` Debug。

| 项 | 结果 |
|---|---|
| Debug `ctest --preset vs2022-local-debug` | **3/3 passed** |
| RelWithDebInfo `ctest --preset vs2022-local-relwithdebinfo` | **3/3 passed** |
| `hbg_tests` | **283 cases / 40,743 assertions** |
| `hbg_idl_check` | pass |
| `ecs_graphics_tests` | **308 cases / 34,296 assertions**（100k entt 实体、组件、LOD/bounds/motion/frozen、RenderWorld slot/batch mapping、1M render slot/BatchTable churn、结构变更回收、InstanceStore 多 chunk 增长、extraction、dirty tracker/observer（含 lightmap index）、AssetRegistry（含稳定 asset ID）、sidecar、instance/scene/glTF import、morph、lightmap、SH probe、APV 格式/采样/placement/光照/sidecar/导入/cell streaming、MaterialOverride、ECS→RenderScene bridge（含初始化后资产追加、稳定 view ID、lightmap set/revision）、scene streaming chunk/refcount/asset leases/assetPacks/release-evict-compaction、chunk-owned LOD groups/import、chunk lightmap per-set/content-hash-dedup/per-set-layout/remap、priority task pool 调度/取消/重排、scene streaming async cancel/restart、AssetRegistry 按句柄 unregister/槽位不复用、pack-cache-invalidation（含外部 `.bin` 依赖）/dormant-cache-reclaim、batch/GPU/upload、culling/LOD/split/draw command、多 view、Hi-Z、picking、EG 空 include 的 picking/selection-outline 语义、alpha-clip pick、GPU instanced picking、64-bit sort、property layout/texture、deform/stability、editor actions） |
| D3D11 `--gfx-test` | exit 0，`draw=2 compute=1 textures=5 triangles=24` |
| Vulkan `--gfx-test` | exit 0，同上 |
| D3D11/Vulkan `--render-test`（BoxTextured） | 两张 1280×720 截图 **0 diff**（Debug + RelWithDebInfo） |
| Shader seed | manifest **856 outputs / 856 非空 / 0 缺失**；`--check` 校验通过 |
| 基线 diff | 55 modified / 7 untracked；`renderer/baseline/git-diff.patch` |

已知限制：DXBC `forward.fs -O 3` 单变体约 7–15 分钟，全量重建成本高；当前本机 seed 已完整（876/876），默认 lit forward、透明、normal/mask/alpha-clip、double-sided 的 D3D11 截图均与 reference 逐字节一致。M0 用 `renderer/shaders/build` 预生成二进制并关闭 `HBG_BUILD_SHADERS`；全量 shader 编译不在每次 C++ 构建里触发。Vulkan smoke 偶发 `VK_ERROR_DEVICE_LOST`，CI 串行执行并重试，`-SkipVulkan` 可隔离。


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

- 测试：`ecs_graphics_tests` **254/16605**；`hbg_tests` **265/40575**；Debug/RWDI `ctest` 均 **3/3**（Debug 约 20s，1M churn 约 10s；RWDI 约 2.7s）。
- M11 冻结静态：`--static=1000 --freeze-static` D3D11/Vulkan hash `1975C049A0EFDFC8D4CF252B53E1C00B906A7B857524494281A17FFE589707E6`；默认冻结 hash `49E96902A514777DB3F15C4E8F1CAE6F050D9DD25C3CC45D628433F1A56BE45F`。
- M11 材质：mixed `B3217CB95B93235BE98E8421523C7FAC5346E63D8F5CE6559C402B93AE8A87A9`；default runtime `C12BB18809171804B0D69F5690561606825B25D775E3D62A71DEABD0E63CEA04`；deferred `B7A2006009676DFD1D7D4CC2A136DA7ACE235854D7A7249FC2D7F875469B38C8`；static1000 runtime `E60ECB13B9290A7FF4570ABF9DC0624B48F13FEF9F36A4A18BD3F5FDFEF9CF92`。

- T2-06 Inspector/材质覆盖编辑（320×180，5 帧）：`material-baseline-d3d11/vulkan` 与 `material-clear-d3d11/vulkan` 同 hash `41CB8C00C5355FD057727645101FD9B05BB8847CB802D3EF5F7671771BBAA215`，`ecs_batches=1`；清除日志 `cleared material overrides from 3 entities`，`resource-live live=0 leaked=0`。
- M11 多视图（320×180，17 views）：D3D11 `FC51DA1F4E5B8A55C045B6CE083D174BB5591B42B077899E367DE5CCAF80CEF7`；Vulkan `96C9DF6B009AD78BDABA26744EA7D67049942A40BB7CC1C4554A000AA8BA8350`；`uniform_split_views=17`、`per_instance_split_views=0`。
- T2-04 CPU fallback（320×180，D3D11/Vulkan 同 hash）：dense skin `8B0C3173D1AB44BA57FBC1A0463671BD8CC0197BC9DA88463981838D063F45F6`；dense skin+morph `8BF8F9F76E4DEFD8223FA28EE6C0C67D831107ADD6174243B831F45E005E23C3`；sparse 8-influence `628C0DBA5FE4CAA475AAD3FA4F53386F9074164848516DA01343DD6E48036FC2`；sparse+morph `E9CD57A41A5EECE1CFEDA499DB30C2AD124664AE9E5A0844A954676FD4C9E7FD`；CPU 均为 `skin_compute=1`、`skin_dispatches=0`，与 GPU compute 截图逐字节一致。
- T2-04 variable sparse >8（320×180）：`--skin-sparse-12` 使用 12 influences / 12 bones，D3D11 GPU/CPU 与 Vulkan 同 hash `681119D6EABBE277101FBB34E8EEFC2996B3D1A00EF2E23F0CA13652E80430FA`；CPU `skin_dispatches=0`，`resource-live live=0 leaked=0`。glTF 单测覆盖 `JOINTS_2/WEIGHTS_2` 导入，`SkinInfluenceRange.count=12`。
- T2-07 变形 bounds（320×180）：`--skin-bounds-test` 静态 bounds 在原点、skin 平移到 x=20、相机对准 x=20；默认静态路径 `visible_instances=0`，`--skin-bounds` 后 D3D11 GPU/CPU 与 Vulkan 同 hash `9B69A19D8E8E7913C7117C5CADF5970F6EC1948A07815EFF0877B1AE5F01783D`（空白基线 `6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93`），`skin_bounds=3`。1000 instances 最终帧 `skin_bounds_ms≈0.575`（含为 bounds 强制的 CPU LBS）。D154 起 `--skin-gpu-bounds` 走 GPU compute + 异步 buffer readback：D3D11/Vulkan 8 帧输出 `visible_instances=3 skin_bounds=3 gpu_bounds=1 gpu_bounds_readbacks=1`，`resource-live live=0 leaked=0`；GPU bounds 缓存下一帧继续复用，CPU `--skin-bounds` 路径不变。
- T2-05 GPU atlas 默认/LRU/异步（320×180，4 帧，D3D11/Vulkan）：`m_lightmapAtlasEnabled` 默认 true，`--lightmap-atlas-test` 不再显式开启，默认输出 `enabled=1 sets=3 atlases=1`；`--no-lightmap-atlas` 回退输出 `enabled=0 atlases=0 creates=3`。`--lightmap-atlas-cache-test` 清空 3 个 set 后恢复，输出 `cache_hits=1 creates=1`、`resource-live live=0 leaked=0`；`--lightmap-atlas-cache-evict-test` 将 cache budget 设为 1 并连续切换 8×8/4×4/2×2 三种 atlas，D3D11/Vulkan 均输出 `cache_sets=1 cache_evictions=1 creates=3 releases=1`，验证 LRU 驱逐和资源释放计数。`--lightmap-atlas-test --lightmap-atlas-async --frames=2` 输出 `pending_uploads=3 deferred_uploads=3`，验证更新确实跨帧排队；`--frames=4` 输出 `pending_uploads=0 deferred_uploads=3` 且 `updates=1 updated_layers=3`，每帧最多 2 个 `updateTexture` 且默认 16 MiB 字节预算，重复 `(texture,layer)` 合并、队列上限 64 层；新 atlas 的 `createTexture` 仍同步提交。legacy per-set smoke（cache/update/pack/alias/residency/texture-cache、>3 set、stream-lightmap）未显式指定 atlas 时自动关闭 atlas，避免默认开启覆盖旧计数。既有 `lightmap-multi` D3D11/Vulkan hash 保持不变。hobi render 定向回归（ECS bridge、skin/morph/culling、planar/dynamic_mesh/debug_draw）32/32 通过。
- T2-03 skinned pick/outline（320×180，同一 x=20 场景）：`--pick=0.5,0.4` 在 D3D11 GPU/CPU 与 Vulkan 均输出 `selection: slot=1`，截图 hash `8ED819B7B8835D0EDF46655F275F7A10B623DAC86F0B2822DFE56A246C42004A`；`--select=1` 的变形轮廓 D3D11 GPU/CPU hash `701160A805E41E4D59F998D74300DE03B03BD9199F864D79D37D7F0C8EBA5CFA`，Vulkan `C1135581A30B30F972ED7C15D88EAF05D0AF1E1844D2CF53740DEB425F0D42A0`。默认 vertex-LBS 仍按 bind pose，文档已明示。
- T2-03 entity index include/exclude（同一场景，D3D11）：`--pick-include-entity=1` 仍输出 `selection: slot=1` 且 hash 不变；`--pick-exclude-entity=1` 输出 `selection: none`（截图不画轮廓，故 hash 与 pick 图相同）。`--pick-include-entity=empty --pick=0.5,0.5` 仍选中 `slot=1`（Picking 空 include 不过滤）；`--select=1 --pick-include-entity=empty` 截图 hash `41CB8C00C5355FD057727645101FD9B05BB8847CB802D3EF5F7671771BBAA215`（无轮廓，SelectionOutline 空 include 全拒绝）。单测覆盖同一差异（`collect` 全部、`fill` 拒绝）、exclude 与 entity+slot 交集。
- A04 Phase 2（2026-11-25）：探针 `weight`/`fadeDistance`/`multiplier`/`roughReflections` 的 sidecar 解析、HDRP 线性距离淡出/选择剔除/有效 intensity 有 `hbg_tests` 单测；默认参数路径未改 shader，D3D11/Vulkan 全量 CI 92 PASS / 0 FAIL，日志 `build/ci/a04_phase2_ci.log`。`hbg_tests` **241/29430**。
- A04 Phase 3（2026-11-25）：`ProbeManager::debugInfo`/`FrameDiagnostics::probes` 与 DebugUI “Reflection probes” 开关/探针列表已接；纯 CPU priority/volume/visibility/effective intensity 与 debug info 有 `hbg_tests` 单测，未改 shader/默认截图路径。全量 D3D11/Vulkan CI 92 PASS / 0 FAIL（Vulkan transient retry），日志 `build/ci/a04_phase3_ci.log`。`hbg_tests` **244/29448**。
- A04 Phase 4A（2026-11-25）：sidecar probe 增加 HDRP `mode`（baked/custom/realtime）、`realtimeMode`（EveryFrame/OnEnable/OnDemand）、`timeSlicing`、`cubeResolution`；实现 `probeRequiresRealtimeUpdate`/`probeNextRenderSteps`/`probeSetIsRendered`/`probeRequestRenderNextUpdate` 的 HDRP render-step 调度语义；realtime probe 允许无 baked texture 并以 placeholder array layer 参与选择；`EnvironmentProcessor::buildFromCubemapFaces` 提供六面 cubemap→equirect→GGX 的 CPU 转换，`ProbeManager::updateRealtimeProbe` 可替换捕获环境。GPU 六面捕获 pass 尚未接入，默认 baked 路径与截图 hash 不变。`hbg_tests` **252/29523**（新增 cubemap 面方向/调度/time-slicing 单测）。D3D11 全量回归 **65 PASS / 28 SKIP / 0 FAIL**（`-SkipVulkan`，含 1M bench），日志 `build/ci/a04_phase4a_d3d11_report.txt`；Vulkan 全量仍被既有 `alpha-clip-properties-box-vulkan` 驱动 device lost 阻塞（48 PASS 后失败，重试 3 次），与本改动无渲染路径交集，日志 `build/ci/a04_phase4a_report.txt`。
- A04 Phase 4B（2026-11-25）：GPU 六面捕获/readback 已接。`ForwardRenderer` 按 HDRP 面顺序（+X/-X/+Y/-Y/+Z/-Z）渲染 6 个 RGBA32F 2D RT（共享 D24S8 depth），90° FOV 复用 sky + forward opaque/transparent pass；颜色异步 `bgfx::blit` 到 `READ_BACK` texture，`bgfx::read` 后组装 `ImageAsset` 六面并调用 `ProbeManager::updateRealtimeProbe`。非 time slicing 一帧六面，time slicing 每帧一面；捕获分辨率上限 256。手动 D3D11/Vulkan 12–14 帧验证：天空测试 face2(+Y)=红、face3(-Y)=蓝，无 sky 时回退 ambient；默认 baked 路径/截图 hash 不变。`hbg_tests` **253/29553**，`ecs_graphics_tests` **254/16605**，`ctest` 3/3；D3D11 全量 **65 PASS / 28 SKIP / 0 FAIL**（日志 `build/ci/a04_phase4b_d3d11_report.txt`）。全量 Vulkan 仍在 `alpha-clip-properties-box-vulkan` 现有设备丢失处失败（48 PASS 后 3 次重试，日志 `build/ci/a04_phase4b_report.txt`），capture 用例本身 D3D11/Vulkan 均通过。限制：复用主相机 DrawList，无 HDRP per-face culling/light selection；time slicing 仍整组六面更新；cubemap atlas/GPU convolve/planar/APV 未接。
- A04 Phase 4C（2026-11-25）：捕获改为按 face 重建 DrawList 并重选 local lights。每个 cubemap face 用 face `ViewState` 从完整 `EcsDrawSource`（非 ECS 时从 `RenderScene`）构建 opaque/transparent `DrawList`；`renderForwardPass` 增加可选 list override，因此 face 外/主相机背后的物体仍可进入 probe。`LightBuilder` 以 face position/forward/far + face frustum 重选 local lights（range AABB 剔除），上传 face light-data；capture 临时关闭 tile/cluster light list（shader fallback 遍历 light-data）后恢复主相机数据。DebugUI 增加 `face culling: opaque/transparent/lights`；offset probe 手动验证只有包含场景物体的 face 有 draw items（如 +X=2，其余 0）。`hbg_tests` **256/29570**，`ecs_graphics_tests` **254/16605**，`ctest` 3/3；D3D11 全量 **65 PASS / 28 SKIP / 0 FAIL**（`build/ci/a04_phase4c_d3d11_report.txt`），默认 baked 截图 hash 不变。仍复用主相机 shadow atlas、directional shadow 与 cookie atlas；per-face shadow/cookie 重绘、cubemap atlas、GPU convolve、planar、APV 未接。
- A04 Phase 4D（2026-11-25）：capture light 复用主相机 shadow/cookie binding。每个 face 的 `LightBuilder` 在重选 local lights 后，按 `Light*` 复制主相机已绑定的 shadow request index 与 cookie tile/scaleOffset；仅当主 shadow manager 有效时复制阴影，否则清空 shadow index。主相机未选中的 probe-only cookie light 追加到 cookie atlas 并上传一次，使 probe 也能采样 cookie。DebugUI 增加 `face culling: ... shadowed/cookie` 计数。默认 baked 路径 0 diff；手动验证 area shadow probe `shadowed=1`（D3D11），point cookie probe `cookies=1`（D3D11/Vulkan）；`hbg_tests` **258/29587**，`ecs_graphics_tests` **254/16605**，`ctest` 3/3；D3D11 全量 **65 PASS / 28 SKIP / 0 FAIL**（`build/ci/a04_phase4d_d3d11_report.txt`）。该阶段仍不做 per-face shadow/cookie 重绘（Phase 4E 已补 shadow atlas），spot/area light 仍以 range sphere 近似 frustum culling。
- A04 Phase 4E（2026-11-25）：capture 增加独立 per-face shadow atlas。`ForwardRenderer` 在首个 realtime capture 时惰性初始化第二个 `ShadowManager`（关闭 cached punctual/area），为 directional/punctual/area atlas 建独立 framebuffer；每个 face 用 capture `LightBuilder`/face `ViewState`/`Camera` 重新 build shadow requests，并在该 face 颜色 pass 前用 CPU shadow draw list 渲染 atlas。capture forward 通过 `activeForwardShadowManager()` 绑定该 manager 的 shadow textures/context 和 shadow uniforms，结束后恢复主相机。主相机无 shadow request 时 probe-only shadow 仍可生成（手动 point probe：main `requests=0`、capture `shadowRequests=6`、`shadowed=1`、caster 在 face 内时 `drawn=2`，D3D11/Vulkan）；若独立 atlas 初始化失败则回退 Phase 4D 主相机 binding。cookie atlas 与视角无关，probe-only cookie 仍走 Phase 4D 的全局 tile 追加，不另建 per-face cookie atlas。DebugUI 增加 `shadowReq`。默认 baked 路径 0 diff；`hbg_tests` **259/29597**，D3D11 全量 **65 PASS / 28 SKIP / 0 FAIL**（`build/ci/a04_phase4e_d3d11_report.txt`）。限制：capture 额外 shadow atlas 常驻约 52MB，capture 仍走 CPU shadow draw list（不复用 GPU shadow culling/indirect），spot/area face culling 仍以 range sphere 近似。
- A04 Phase 5A（2026-11-26）：realtime probe 增加 octahedral atlas，并保留 equirect fallback。active probe parser 从 2-layer 扩展到 **4 层**：layer 0/1 继续存 CPU 预卷积的 equirect mip（baked/realtime fallback），layer 2/3 存 `+0/+1` active slot 的 realtime octahedral map。`EnvironmentProcessor::buildOctahedralAtlas` 按 HDRP `PackNormalOctQuadEncode` 的反向映射从已有 GGX mip 生成方形 oct map；为兼容现有 2:1 array，方形 map 放在每层左半，`u_probe_global.w` 存 `arrayHeight/arrayWidth`，shader 用 `octUV.x * w` 采样。`u_probe_params*.w` 为模式标记：baked/fallback 为 1.0（完整 equirect），atlas 为 -1.0；默认 baked 保持原采样结果。DebugUI 显示 `layers`/`atlas_slots`；手动 probe-only D3D11 日志确认 `active probe array 512x256 (7 mips, 4 layers)` 且 slot 0 `uses octahedral atlas`。默认 baked hash 不变；`hbg_tests` **261/35073**，D3D11 全量 **65 PASS / 28 SKIP / 0 FAIL**（`build/ci/a04_phase5a_d3d11_report.txt`）。限制：方形 oct map 只占 2:1 layer 左半（横向半分辨率）、没有 HDRP octahedral texel/mip padding、atlas 仍由 CPU 生成/卷积，且只覆盖 2 个 active slot；GPU convolve/planar/APV 仍未接。
- A04 Phase 5B（2026-11-26）：octahedral atlas 增加 HDRP texel/mip padding。`EnvironmentProcessor::buildOctahedralAtlas` 按 HDRP `Common.hlsl:1715` 的 `RepeatOctahedralUV` 生成镜像 border；默认 `lastValidCubeMip=3`、16 texel base padding（slot 较小时按 `slot/8` 夹取），mip3 之后 padding 每级翻倍。`u_probe_global.w` 改存 padded content width（0.5=无 padding），shader 按 `LightLoopDef.hlsl:67-76` 的 `padding *= 2^max(lod-mipPadding,0)` 采样；仍无新增 sampler/stage。默认 baked hash 不变；手动 D3D11/Vulkan probe-only 日志为 `active probe array 512x256 (7 mips, 4 layers, atlas padding 16/3 texels)`；`hbg_tests` **263/40550**；D3D11 全量 **65 PASS / 28 SKIP / 0 FAIL**（`build/ci/a04_phase5b_d3d11_report.txt`）。限制：CPU 生成 padding、mip 取整近似，无 GPU convolve/planar/atlas allocator。
- A04 Phase 5C（2026-11-26）：新增 `probe_convolve.cs.sc`，从六个捕获 RGBA32F 面直接按 HDRP `IBLFilterGGX`/`IntegrateLD` 的 GGX 方差采样生成 padded octahedral mip，并直接用 `IMAGE2D_ARRAY_WO` 写入 active probe array 的 layer 2/3；mip padding 复用 `EnvironmentProcessor::octahedralAtlasPadding`，与 CPU Phase 5B 的 content rect 一致。`ProbeManager` 标记 GPU atlas ready，并在同一 probe 的连续捕获之间复用 active array；compute 使用 view 3990 在 capture view 4000 之前执行，下一次 poll 才启用新 atlas，避免读写同帧。`--probe-gpu-atlas`/`--no-probe-gpu-atlas` 控制路径；compute/imageRW/RGBA32F image write/程序任一不可用即回退 CPU。默认 baked 0 diff；手动 D3D11/Vulkan realtime probe 日志为 `GPU octahedral atlas queued/ready`、`slot 0 uses octahedral atlas`（`build/ci/a04_phase5c_manual_d3d11.log` / `a04_phase5c_manual_vulkan.log`）；带 sky 的金属场景 GPU vs CPU 每后端像素差异 **7414 px/max 2（D3D11）**、**7504 px/max 3（Vulkan）**。`hbg_tests` **264/40556**，manifest **812/812**，D3D11 全量 **65 PASS / 28 SKIP / 0 FAIL**（`build/ci/a04_phase5c_d3d11_report.txt`）。限制：capture readback 与 equirect/CPU fallback 预过滤仍保留；GPU 源 cubemap 无 mip chain，高 roughness 仍从面 mip0 采样；planar/atlas allocator 仍 open。`Application`/render-test 在 shutdown 前 drain 2 帧，避免 pending capture/readback/compute 与资源销毁竞争。
- A04 Phase 5D（2026-11-26）：为 GPU octahedral convolve 补 HDRP `GenerateMips` 等价的 source face mip chain。参考 `ReflectionProbeTextureCache.cs:240-283` 在 cube source 无 mip 时 `cmd.GenerateMips`，以及 `IBLFilterGGX.FilterCubemapCommon` 对 source mip 的使用；本项目新增 `probe_downsample.fs.sc`，用 fullscreen 4-tap box 把每个 capture face 的 RGBA32F 颜色 mip1..N 写入独立 mip framebuffer（view 4020..4061，晚于 capture 4000/blit 4010），最多 7 级（`kProbeCaptureMaxMips`，对齐 HDRP `ConvolutionMipCount`），128² 捕获生成 7 级（更小分辨率按 floor(log2)+1 减少）。`probe_convolve.cs.sc` 现在用 `u_probeConvolveParams2.z` 夹取 `sourceLod`；source mip 只在 GPU atlas 路径生成，mip RT/program 不可用时回退 source mip0 并告警。readback 仍只读 mip0，CPU equirect fallback 预过滤不变。manifest **814/814**；默认 baked hash 不变；D3D11/Vulkan orbit+sky 金属手动日志 `capture source mips=7 at 128x128`、`GPU octahedral atlas queued/ready`、`slot 0 uses octahedral atlas`，GPU vs CPU **9414 px/max1（D3D11）**、**1774 px/max1（Vulkan）**；`hbg_tests` **264/40556**；D3D11 全量 **65 PASS / 28 SKIP / 0 FAIL**（`build/ci/a04_phase5d_d3d11_report.txt`），手动日志 `build/ci/a04_phase5d_manual_d3d11.log` / `..._vulkan.log`。限制：source mip 只服务 GPU convolve；capture readback/CPU equirect prefilter 仍保留；planar/atlas allocator/APV 仍 open。
- A04 Phase 5E（2026-11-26）：GPU direct realtime capture，移除 GPU atlas 路径的 capture readback/CPU equirect prefilter。`ForwardRenderer` 在 GPU atlas 启用且 probe 已有 active slot 时进入 `gpuDirect`，只渲染六面并生成 source mip，不再分配 `BGFX_TEXTURE_READ_BACK`、不执行 capture blit/read、不调用 `EnvironmentProcessor::buildFromCubemapFaces`；`ProbeManager::prepareGpuRealtimeProbe` 以捕获分辨率推导 active array（4x/2x，最多 7 mip），不构建 CPU environment，`finishGpuRealtimeProbe` 只更新 runtime/render count（maxMip 在 prepare 设置）；随后原有 `runProbeAtlasConvolve` 直接写 padded oct mip。参考 HDRP `HDRenderPipeline.cs:1928-2100` 的 RenderTexture 捕获和 `ReflectionProbeTextureCache.cs:243-324` 的 `GenerateMips`+`FilterCubemap`，不再把 GPU 源回读为 CPU equirect。GPU prepare/convolve 失败时关闭 GPU atlas 并按原 CPU readback 路径重试；`--no-probe-gpu-atlas` 保持 CPU；非 active probe 等下次选中再捕获。验证：GPU direct D3D11/Vulkan 轨道+sky 截图与 Phase 5D GPU 路径逐字节一致（D3D `4E7FC28F0AC85E5713C7F22C4A59D69B8BF5888BC813239355286FF9DB427DD9`、Vulkan `E2C5D5B8FCE5DE86E2E456F5D9538C20B37D647DF82B8E8FF94C4D3E17717458`），CPU `9BA7D6544F9127194ABE01EA139F9DD0360B7F92C27486C9DB690175A698AE99` 不变；time slicing D3D/Vulkan `1A68CC9B…`/`01AE24A9…` 与 Phase 5D 一致。日志无 `probes.captureReadback*`、`source mips=7`、`active array 512x256`；GPU vs CPU D3D 9414 px/max1、Vulkan 1774 px/max1；`hbg_tests` 264/40556；D3D 全量 65 PASS/28 SKIP/0 FAIL（`build/ci/a04_phase5e_d3d11_report.txt`）；Debug ctest 3/3；手动日志 `build/ci/a04_phase5e_gpu_direct_d3d11.log`/`..._vulkan.log`/`..._cpu_d3d11.log`/`..._timeslice_d3d11.log`/`..._timeslice_vulkan.log`。
- A04 Phase 6A（2026-11-26）：4 active probe + packed oct atlas。`kMaxActiveReflectionProbes=4`，active array 改为 **6 层**（4 层 equirect fallback + 2 层 oct atlas；每层 2 个 region，slot 0/2 左半、slot 1/3 右半）；`ProbeManager` 按 slot 写 region/layer，`ForwardRenderer::runProbeAtlasConvolve` 和 `probe_convolve.cs.sc` 增加 atlas layer/x offset，`environment.sc` 混合 4 个 probe 并从 `u_probe_atlas*` 读取每 slot 的 layer/offset；`tryStartProbeCapture` 使用 round-robin cursor，避免 EveryFrame probe 饥饿。参考 HDRP `LightLoop.cs:1507-1590` 的 visible probe 排序与 `ReflectionProbeTextureCache.cs:75-100/135-149` 的 atlas region/scaleOffset；仍是全局 4 probe，不是 per-pixel hierarchy。默认 baked hash 不变；`hbg_tests` **265/40575**，manifest **814/814**；D3D11 全量 **65 PASS / 28 SKIP / 0 FAIL**（`build/ci/a04_phase6a_d3d11_report_final.txt`）。单 probe orbit：D3D GPU `AA48D17539A30669C37EA39E107D3409D05A64F3AA8502245A4847D76F3EEEC0` / CPU `BECA70D938DB48962E897DCD809CF0E7AC29FF283D33483E81DE1E53B8F5B1EB`（GPU vs CPU 1774 px/max1），Vulkan GPU `E2C5D5B8FCE5DE86E2E456F5D9538C20B37D647DF82B8E8FF94C4D3E17717458` / CPU `A0A1A5F8FE6CD1C39112A7C9C59286CEFD289E100D7BAD7FE8C45D179CC89884`（1774 px/max1）；Vulkan 与 Phase 5E 逐字节一致，D3D 相对 5E 仅 20191 px/max1 差异。四 realtime probe：D3D GPU `7CED2C6BA1C8EBF72331CDD9777AFD185078DCCC8C86B13F25957F5AD64816CF` / CPU `109B4A1076539CA0C46AC679A78097B9F9B9408F4A46617AD8099264F8EAD501`（140 px/max1），Vulkan GPU `57B61A9B51E8A8C08A161B81C8D99D8F2FF46DCC8CBA25AD6E91524EABB1A03F`；time slice no-sky D3D/VK `01AE24A9868E5C430D90205F1BB53DA903939E16B5DE191E34B471C19B1FDEE9`。手动日志 `build/ci/a04_phase6a_orbit_gpu_d3d11.log`、`..._four_gpu_d3d11.log`、`..._four_cpu_d3d11.log`、`..._orbit_gpu_vulkan.log`、`..._timeslice_no_sky_d3d11.log`。限制：仅 4 个全局 active probe，每层固定 2 region，未做 >4/HDRP dynamic allocator/streaming；CPU fallback 仍保留 readback/equirect prefilter；planar/APV 仍 open。

- T2-03 alpha-clip pick（320×180，8 帧）：D3D11/Vulkan 下 `--alpha-clip --pick=0.5,0.5` 输出 `selection: slot=1`，`--alpha-clip-alpha=0.25` 输出 `selection: none`；`--alpha-clip-transparent-texture` 在 D3D11/Vulkan 均输出 `selection: none`，证明 base alpha/贴图 alpha 参与裁剪，`resource-live live=0 leaked=0`。`--alpha-clip --material-properties --pick-box=0,0,1,1` 在 D3D11/Vulkan 仅返回 `box_selection: count=1 slots=1`，证明实例 `_BaseColor`/`_AlphaCutoff` 覆盖和框选共用同一路径。单测覆盖 `EcsPickInstance` 的 `materialIndex/alphaClip/baseColorFactor/alphaCutoff` 与 builder 有效属性解析。
- T2-03 GPU ID instancing pick（320×180，8 帧）：`--pick-instancing` 在默认 3-cube 场景输出 `pick_draws: instanced=1 instances=3 fallback=0`，D3D11/Vulkan 点选均为 `selection: slot=1`，全屏框选 `box_selection: count=3 slots=0,1,2`；`--alpha-clip`、`--alpha-clip-alpha=0.25`、`--alpha-clip-transparent-texture` 的 instanced 路径分别为 slot=1/none/none，`--material-properties` 框选仍为 `count=1 slots=1`。`--skin-bounds-test --skin-bounds --pick-instancing` 因逐实例 deformed range 输出 `instanced=0 instances=0 fallback=3`，仍选中 `slot=1`；全部 `resource-live live=0 leaked=0`。全量 D3D11/Vulkan CI PASS，日志 `build/ci/t2_03_phase7_ci.log`。
- D3D11 lit forward / 透明 / normal-mask-alpha / double-sided：`49E969…` / `677667A7F8DC90F369E63AE50DEB06A4FBB38C771F30F3BE275D1AC801733B71` / `EB1646D3CC7EB5EA7F2D1B00D873D60C0F1DD0853660EE62F7BECDC1AC39C575` / `5B8474E5C122DD2F2641AE893FFF47A98D3B0E09564EA1A037D5C46EE6E1FEB5`，reference/ECS 逐字节一致。
- M12 1M/100k 性能（1280×720，60 帧）：1M D3D11 steady 1.996ms/500.9fps、Vulkan 1.567ms/638.4fps；100k D3D11 1.713ms/583.8fps、Vulkan 1.868ms/535.2fps。1M `batch_active=1000`、`ecs_batches=100`、`visible_instances=99200`、`batch/store=128,000,000B`；100k `batch_active=100`、`batch/store=12,800,000B`。
- M12 内存：1M `gpu_memory` D3D11/Vulkan 1,089,847,296 / 564,768,768B，100k 826,933,248 / 449,556,480B；`rt_memory=123,337,552B`；所有 smoke `resource-live live=0`。CI 预算 768MiB/384MiB/2GiB/512MiB。
- T2-02 LPPV（320×180，5 帧）：`--probe=volume` 使用 2×2×2 AABB SH 网格，D3D11/Vulkan 同 hash `6D08455353D9541FDE0384BA525DEE6076DB10E45C62B1414A9EF98AF9B87DC1`；`probe_volume volumes=1 probes=8`，`resource-live live=0 leaked=0`。
- T2-02 APV Phase A（320×180，5 帧）：`--probe=apv` 使用 1 cell/1 brick/64 probe 的手工常数 SH volume，D3D11/Vulkan 同 hash `304493B66500F489315EA5E60212C161F426671660F36CBB9E89B0B09E962781`；输出 `apv volumes=1 cells=1 bricks=1 probes=64`、`resource-live live=0 leaked=0`。单测覆盖 `.apv` round-trip、contentHash/offset 损坏、cell/brick 覆盖/重叠、常数/梯度/边界/invalid fallback/越界采样、sidecar/导入与动态更新。Phase A 当时只消费 `sky=baked`；`sky=occlusion` 组合已在 Phase D 补齐。
- T2-02 APV Phase B（2026-12-01，placement/CLI）：`tests/ecs_lighting/test_apv_bake.cpp` 覆盖 BVH 方块/开放平面、mesh 闭合检测、静态 instanceGroups 收集、空 volume 常数 SH、平面自适应层级/共享 probe、方块内部 invalid、dilation、virtual offset support、`maxProbes` budget、字节级 determinism。相关 APV 子集 **17 cases / 4,657 assertions** 通过；按本次改动范围只跑 APV 相关单测，未重跑全量 smoke。手工 `apv_bake --scene ... --sidecar ... --force --constant-sh 0.3,0.4,0.5` 输出 `staticGroups=1 instances=1 triangles=1`、`cells=1 bricks=53 probes=3392 unique=1936 sharedSlots=1456`，随后 `--validate-only` 通过；Phase B 仍写常数 SH，光照烘焙留 Phase C。
- T2-02 APV Phase C（2026-12-01，光照烘焙）：`tests/ecs_lighting/test_apv_light.cpp` 覆盖常量天空、方向光 L1/L2、BVH 遮挡、间接天空地面、自发光/点光无 NaN、两次烘焙确定性。APV 相关子集 **24 cases / 4,916 assertions** 通过；未重跑全量 smoke。手工 `apv_bake --force --samples 8 --bounces 1 --sky-color 0.2,0.4,0.6` 输出 `lightSamples=15448 pathRays=15448 shadowRays=0 emissiveHits=0`、`hash=d886f26458cebd7a`，随后 `--validate-only` 通过；`--constant-sh` 保留 Phase B 回归路径。
- T2-02 APV Phase D（2026-12-01，sky occlusion/动态/fallback）：`tests/ecs_lighting/test_apv_light.cpp` 新增 sky occlusion 烘焙与 baked/occlusion 常量天空对照；`tests/ecs_lighting/test_apv.cpp` 覆盖 SkyOcclusion round-trip、sky revision/动态 move patch 计数、ambient/LPPV fallback。APV 相关子集（`--test-case="*APV*"`）**31 cases / 15,169 assertions** 通过；未重跑全量 smoke。手工同一 fixture 以 `sky=occlusion --samples 8 --bounces 1 --sky-color 0.2,0.4,0.6 --force` 输出 `skyOcclusionRays=3954688 skyOcclusionProbes=1931`、`hash=26cc8d5560b3266b`，`--validate-only` 通过；`sky=baked` 回归仍为 `hash=d886f26458cebd7a`。
- T2-02 APV Phase E（2026-12-01，cell streaming）：新增 `loadApvVolumeInfo`/`loadApvVolumeCell` cell slice 读取、`ApvCellStreamer` 异步加载/卸载/引用计数/相机优先级、streaming 版 `updateApvProbeEntities` 与 `ApvProbeTag` cell revision 重采样。`tests/ecs_lighting/test_apv.cpp` 覆盖 cell 偏移（含 sky/support slice）、异步 refcount、unload→`MissingCell`、重载恢复、8 轮切换后 `loadedCells/loadedProbes=0`、未加载→ambient fallback→加载恢复→卸载 fallback→重载恢复、camera nearest-cell 选择。APV 子集（`--test-case="*APV*"`）**35 cases / 15,328 assertions** 通过；只跑 APV 相关单测，未跑全量 smoke。Phase E 只做 CPU cell cache，尚无 GPU pool，因此 `resource-live` 未新增 APV streaming 断言；1M/多 cell 压力未跑。
- T2-02 APV Phase F（2026-12-02，deferred per-pixel GPU + cell residency）：新增 `gfx::Texture3D`/`updateTexture3D`、`render::ApvGpu` 2 张 packed 3D texture pool（SH 的 R/G/B 各 1/3 depth、aux 的 sky/weight 各 1/2 depth）、`ApvUniforms` volume 元数据、root `Buffer<uint>` indirection，以及 `apv.sc` deferred SH ambient 采样。`FrameSettingsField::AdaptiveProbeVolume` 需 `supportProbeVolume=true`；`EcsRenderSceneBridge::setApvVolumes` + smoke `--probe=apv --apv-per-pixel --deferred` 驱动。GPU cell residency：`ApvCellStreamer::volumeInfo/volumeName/loadedCellPayload`、`setApvStreamingVolumes`、`ApvGpuVolume::cellResident`；`ApvGpu` 同 layout 复用 pool，只上传 resident cell 并增量更新 root，卸载清零、重载恢复；GPU pool 只按 resident bricks 分配 slots，卸载释放 free-list、重载复用，resident 超出容量或利用率 ≤25% 时按 resident 数紧凑重建，空 resident 释放 pool。验证：常数 APV per-instance vs per-pixel 在 D3D11/Vulkan **0 diff**（320×180，2 帧，`resource-live live=0 leaked=0`），D3D11/Vulkan per-pixel **0 diff**；梯度 APV smoke 有像素差异；`--apv-streaming`（3-cell 真实 `.apv`）：D3D11/Vulkan 均 `revision=10 loads=5 unloads=4 loadedCells=1 stage=10 residentBricks=1 slots=1 reuses=2 defrags=3`，中途 resident 从 0/1/2 切换，最终与非流式 per-pixel **0 diff**，`resource-live live=0 leaked=0`。Forward APV：新增 `ApvGpu::updateForwardBuffer`（root + resident probe R/G/B/sky/weight 打包为 `Buffer<float>`）、`apv_buffer.sc`、`forward_apv*.fs` 和 `ForwardRenderer::FrameDiagnostics.apvForwardDraws`；stage 13 绑定 forward buffer，base 与 normal-map 使用 APV fragment variant；mask map、alpha clip、double-sided 通过 runtime material flags 覆盖，property texture 的 APV 路径（含 alpha pass）复用 base/normal APV fragment，property texture 的非 APV 路径也共享 runtime normal/mask/double-sided；lightmap、unlit、transparent 回退。当前 forward 采样为 4³ probe 8-corner trilinear（与 CPU `sampleApvVolumeSH` 一致），APV forward pass 保留 contact（`HBG_CONTACT_SHADOW_TEXTURE`/stage 11）/compare shadow/cookie/probe/property，PCSS/point raw sampler 仍关闭。`--apv-forward` 验证 D3D11/Vulkan 常量 APV vs per-instance **0 diff**、D3D11/Vulkan forward 梯度 **0 diff**；梯度 forward 相对 deferred **442 px / max1 / mean0.002645**，相对 per-instance **1506 px / max1 / mean0.010527**；normal-map gradient D3D11/Vulkan **0 diff**，normal-map APV 相对 base APV **2990 px / max3 / mean0.103495**，相对 per-instance **2990 px / max3 / mean0.109589**；D3D11/Vulkan 下 mask/alpha/double-sided/mask+alpha/mask+double 及 property texture 的 base/normal/mask/alpha/double 组合 APV vs per-instance 均 **0 diff**；`apvForwardDraws=1`、`resource-live live=0 leaked=0`；smoke 新增 `--contact-shadows` 可打开 contact 路径，但当前 APV fixture contact on/off 仍 **0 diff**（无 contact 命中）；`--apv-forward --apv-streaming` 最终与非流式 **0 diff**；manifest 856/856，D3D 增量 APV 8 个输出（jobs=3）约 1507 秒，property base/alpha 单文件约 656/555 秒，buffer 约 476/208 秒。当前 deferred/forward 均支持 L1/L2，最多 8 volumes/8192 bricks，跨 brick blend/1080p 性能未接；mask/alpha/double-sided 已通过 runtime flags 覆盖（L2 细节见下一行 Phase G）。全量 `ecs_graphics_tests` **304 cases / 32,213 assertions**、`hbg_tests` **267 cases / 40,627 assertions**、shader manifest 856/856 通过；APV 子集 36/15,359。
- T2-02 APV Phase G L2（2026-12-02）：`ApvGpuVolume` 从 3 个 L1 SH vec4 扩到 7 个 vec4；`EcsRenderSceneBridge` 保留 `sh[3..6]`；deferred 在 `shBands=2` 时绑定新增的 4 段 L2 3D texture（HDRP `ProbeVolume.hlsl` L2_0..L2_3 语义），forward buffer 每 probe 从 5 个 vec4 扩到 9 个。`--apv-l2` fixture 覆盖 per-instance、`--apv-forward`、`--deferred --apv-per-pixel`、property/alpha、normal-map 与 `--apv-streaming`。D3D11/Vulkan 常数 L2 per-instance vs forward/deferred per-pixel **0 diff**；property/alpha 与 streaming **0 diff**；梯度 fixture L1/L2 forward **1834 px / max1 / mean0.013131**，deferred **2125 px / max1 / mean0.015249**；L2 normal-map instance/pixel **763 px / max1**；日志 `apv_gpu ... bytes=9216`、`resource-live live=0 leaked=0`。只跑 APV 子集 **37 cases / 15,368 assertions**，未跑全量 smoke；D3D L2 APV 重编 8 个输出 **1575s**，SPIR-V 17s。
- T2-02 APV Phase G normal/view bias（2026-12-02）：参考 HDRP `ProbeVolume.hlsl` 的 `biasedPosWS = posWS + normalWS * normalBias + viewDirWS * viewBias`；`viewDirWS` 使用本项目 surface→camera 的 `viewWS` 归一化，bias 在 volume/cell/brick 边界判断前应用。`u_apv_sampling` 携带 `(normalBias, viewBias, scaleByMinProbeDistance)`；`PipelineSettings` 默认 `probeVolumeNormalBias=0.05`、`probeVolumeViewBias=0.1`、`probeVolumeScaleBiasWithMinProbeDistance=false`，smoke 新增 `--apv-normal-bias/--apv-view-bias/--apv-bias-scale`。范围仅 deferred/forward per-pixel；per-instance CPU 采样仍在实体原点。D3D 增量重编 `forward_apv`/`forward_apv_property` 16 个变体（4 个 base DXBC 约 694–701s，property DXBC 约 549–557s，SPIR-V 约 6–9s），`deferred_sh_ambient` 约 7s；`idl_gen --check` 与 shader manifest **876/876** 通过。hobi render lane 构建成功，112 个相关测试中 110 通过，2 个失败为既有 `hbn_terrain_character` golden 缺失。另在唯一 agent build 目录构建 `ecs_render_smoke` 做 APV 定向验证：D3D11/Vulkan 梯度 forward default bias vs zero **597 px / max1 / mean0.010365**，default vs strong(1,1) **2990 px / max2 / mean0.059392**，strong D3D11/Vulkan **0 diff**；normal-map strong 与 property+L2 alpha strong 双后端 **0 diff**；常数 L2 per-instance/forward/deferred 均保持 `304493B6…` **0 diff**；`--apv-normal-bias=1 --apv-view-bias=1 --apv-bias-scale` 与 `0.5/0.5` 输出 **0 diff**（fixture minDistance=0.5）；`resource-live live=0 leaked=0`。
- T2-02 APV Phase G sky shading direction（2026-12-03）：参考 HDRP `ProbeVolume.hlsl` 的 `EvaluateOccludedSky`，sky occlusion 仍按几何法线 `N` 求 visibility，动态天空 SH 改为按 per-probe sky shading direction 求值；当前实现从插值后的 sky occlusion L1 `(DC,x,y,z)` 的 `(x,y,z)` 归一化得到方向，零长度回退 `N`，未引入 HDRP 的 bake-time direction index table。`PipelineSettings::probeVolumeSkyShadingDirection` 默认 false，`u_apv_sampling.w` 控制；仅 deferred/forward per-pixel，per-instance CPU 不改。smoke 新增 `--apv-sky`（64×32 synthetic equirect TGA + 渐变 sky occlusion fixture）与 `--apv-sky-direction`；D3D11/Vulkan 梯度 forward off/on **2175 px / max1 / mean0.037760**，deferred **2279 px / max1 / mean0.039566**；direction on D3D11/Vulkan **0 diff**，off **0 diff**，`resource-live live=0 leaked=0`。`forward_apv` 16 个输出约 1446s，`deferred_sh_ambient` 2 个输出约 12s；hobi render lane 111/112 通过，1 个失败为既有 `hbn.render.video_surface_smoke` golden 缺失。只跑 APV 定向 smoke，未跑全量。
- T2-02 APV Phase G cross-brick/level blend（2026-12-03）：GPU root indirection 改用 cell 全局 finest-brick 坐标（`cellCoord * 3^S + local`），修复多 cell 采样误读 cell0 的潜在错误；deferred/forward per-pixel 仅在包含点的 brick 最近面检测相邻 root brick，且仅当 `level/slot` 不同时按当前 brick 的 probe spacing 做 `1 - smoothstep` 混合，同 level 边界跳过；per-instance CPU 不变。`PipelineSettings::probeVolumeBrickBlend` 默认 true，经 `volumeParams.w` 下发；smoke 新增 `--apv-brick-blend`（53 bricks/3392 probes 混合 level fixture）、`--apv-no-brick-blend` 与 `--apv-multi-cell`（2 cells/2 bricks/128 probes）。D3D11 forward blend on/off **735 px / max5 / mean5.778**，deferred **730 px / max5 / mean5.596**；blend on 与 off 分别通过 D3D11/Vulkan **0 diff**；multi-cell D3D11/Vulkan per-pixel **0 diff**，`resource-live live=0 leaked=0`。`forward_apv` 16 个输出约 1666s，`deferred_sh_ambient` 2 个输出约 10s；hobi render lane 115/115 通过；只跑 APV 定向 smoke，未跑全量。
- T2-02 APV Phase G bake-time denoise（2026-12-03）：`ApvBakeSettings` 新增 `denoiseIterations`/`denoiseDistance`/`denoiseStrength`，sidecar `apvVolumes[].bake` 解析，`apv_bake` 新增 `--denoise-iterations`/`--denoise-distance`/`--denoise-strength`。denoise 在 dilation 前对有效 unique probe 做 26 邻域距离加权平滑（自权重 1，强度控制混合比例），同步平滑 SH 与 sky occlusion；常数场保持不变，默认关闭。测试覆盖常数保持（2 次/0.75/距离 10）、点光+cube 邻域数据变化和 sidecar 解析；APV 子集 **39 cases / 17,433 assertions** 通过。仅 bake-time（无运行时 shader 改动），既有 bake 默认输出不变。
- T2-02 APV Phase G probe occlusion 4 灯（2026-12-03）：参考 Unity `LightProbeOcclusion` 的 `occlusionMaskChannel` swizzle，`ApvBakeSettings::probeOcclusion` 开启时对最多 4 个 mixed light channel 逐 probe 做 BVH shadow ray（area 8 点可见比例），写 `.apv` 可选 `ProbeOcclusion` section（4×unorm8/probe）并同步 dilation/cell streaming/loader/hash；`ApvBakeLight` 新增 `occlusionMaskChannel`，`apv_bake` 新增 `--probe-occlusion`/`--max-probes`。GPU forward buffer 每 probe 9→10 vec4，`u_apv_occlusion.x` gate；forward 在 light loop 前、deferred 在 `GBufferLightmap` SH 分支写 `SurfaceData.shadowMask`。测试：`*APV*` **43 cases / 40,942 assertions**；bake 新测覆盖 4 channel swizzle、墙面遮挡 0/1、unorm8 round-trip；`PipelineSettings APV*` 1/23、`ApvGpu rejects invalid budgets` 1/4。320×180/5 帧 D3D11 forward on/off **2990 px / max16 / mean0.726736**、deferred **2990 px / max16 / mean0.744039**；D3D11/Vulkan on 与 property path 均 **0 diff**，`resource-live live=0 leaked=0`。`--apv-max-pool-bytes=1` 输出预算 warning 且 `apv_gpu active=0`。`gbuffer_lightmap` 4 变体 2.8s，`forward_apv` 16 变体（7 编译/9 缓存）1158.8s；manifest **878/878**、`build.zip` **882 entries / 0 empty**；只跑相关测试，未跑全量 smoke。
- T2-02 APV Phase G 性能压力（2026-12-03）：`ecs_render_smoke` 新增 `--apv-stress=N`（生成 N 个 resident cell/每 cell 1 brick 的最小 APV fixture）与 `--apv-stress-cycle`（每帧在 100%/50%/100%/25% resident 间切换）。1920×1080 D3D11 deferred：4,096 bricks 首次上传 `updateMs≈183–197`、pool `64x64x64`/4096 slots/20,971,520 bytes；6 帧 cycle 最终 `reuses=2048 defrags=2 updateMs≈162–174`，缩容到 1,024 resident 时 pool `44x44x36`/1089 slots/5,575,680 bytes，再增长恢复。`--ecs-bench --static=1000000 --visible=100000 --apv-stress=4096`（1920×1080 D3D11 deferred，8 帧）`steady_frame_ms=20.200`、`fps=49.5`、`draw=335`、`gpu_frame_ms=28.818`、APV `updateMs=186.828`、`resource-live live=0 leaked=0`；1M 实例 + 默认单 brick APV 为 `steady_frame_ms=12.813`、`fps=78.0`、APV `0.153 ms`。`ApvGpu::uploadResidentCells` 同时改为复用 scratch buffers，避免每个 brick 分配 9 个临时 vector。仅改 C++ 与 smoke 参数，未改 shader；APV 子集 **43/40,942**、`PipelineSettings APV*` **1/23**、`ApvGpu rejects invalid budgets` **1/4** 通过。压力结果不是 60fps 门禁。
- T2-02 APV Phase G debug view（2026-12-03）：新增 `DebugDisplayMode::ApvBrickLevel/ApvProbeValidity/ApvSkyOcclusion`、`PassId::DebugAPV` 和 `debug_apv.fs` 全屏 pass；presentation 用 depth 重建 world position，绑定 APV pool aux/root index，分别显示 brick level、probe validity、sky occlusion。smoke 新增 `--apv-debug=level|validity|sky`（要求 `--probe=apv --apv-per-pixel`）。320×180/5 帧 D3D11 三种模式均覆盖 **2990** 个 APV 像素，日志 `apv_debug view=0/1/2`；level 模式 D3D11/Vulkan **0 diff**，`resource-live live=0 leaked=0`。新增 `debug_apv` 2 个 shader 输出，manifest **878/878**，`build.zip` **882 entries / 0 empty / 0 duplicates**；hobi render lane **118/120** 通过，2 个失败为既有 `hbn.render.planar_volume_*` golden 缺失（非 APV）。
- T2-05 Phase 2G（320×180，4 帧，D3D11/Vulkan）：`--stream-pack-test=1000` 装载 chunk-owned glTF pack（含外部 TGA），alpha→beta 切换后 `stream_assets leases=3 mesh_refs=3 material_refs=3`；cleanup 后 `stream_cleanup_assets leases=0 mesh_refs=1 material_refs=1`、`stream_cleanup_gpu mesh_uploads=2 mesh_releases=2 material_releases=2 texture_releases=2`、`resource-live live=0 leaked=0`。单测额外覆盖稳定 ID 在紧凑映射前后保持、外部 `.bin` 变化触发 cache invalidation。
- T2-05 Phase 2I/2L/2M（320×180，4 帧，D3D11/Vulkan）：`--stream-test=1000 --stream-lightmap` 先加载 alpha 的 chunk lightmap（8×8），beta 作为第二个 per-chunk `LightmapSet`（16×16）加载后释放 alpha，触发 set 压缩和 beta 实例 `LightmapIndex.y` 重映射；内容相同的 chunk 按 hash 共享 set，相关单测覆盖引用计数与最后引用释放。输出 `stream_lightmap chunks=1 sets=1 color_layers=1`，cleanup 输出 `stream_cleanup_lightmaps sets=0 color_layers=0` 和 `resource-live live=0 leaked=0`。renderer 在 `lightmapRevision` 变化后分别重建 8×8 与 16×16 packed Texture2DArray。
- T2-05 D114 per-set layout（320×180，4 帧，D3D11/Vulkan，forward+deferred）：`--stream-test=1000 --stream-lightmap --stream-lightmap-layout` 让 alpha 使用 color-only stride=1，beta 使用 color+direction+shadowMask stride=3；两后端两管线均通过 `stream_lightmap chunks=1 sets=1 color_layers=1`、cleanup `sets=0 color_layers=0`、`resource-live live=0 leaked=0`，renderer 日志 `directions=1 shadowMasks=1 stride=3`。相关单测 **33/786**；既有 deferred color/direction/multi/shadow-mask 截图 hash 未变。
- T2-05 D115 per-array 分组（320×180，4 帧，D3D11/Vulkan，forward+deferred）：`--lightmap-sets=9 --shadows` 上传 9 个独立 lightmap set，default group 使用 set 8；两后端两管线均输出 `lightmap_sets=9 lightmap_groups=2`、`resource-live live=0 leaked=0`，deferred pass order 含 `Deferred Lightmap 0/1`。相关单测 **33/811**（含 10 个唯一 stream set 与卸载重映射）；既有 deferred color/direction/multi/shadow-mask、forward multi 和 deferred SH probe 截图 hash 未变；shader manifest **840/840**。
- T2-05 D116 GPU set cache（320×180，4 帧，D3D11/Vulkan）：`--lightmap-cache-test` 先建 3 个 set，frame 1 append 第 4 个，frame 2 删除 set0；D3D11/Vulkan 均输出 `lightmap_gpu_cache sets=3 creates=4 reuses=6 releases=1`、`lightmap_hash computes=0 reuses=10`、`resource-live live=0 leaked=0`。未变化 set 复用 Texture2DArray，删除后按新 set 顺序重映射，旧纹理只释放一次；既有 forward/deferred multi 与 9-set 截图 hash/输出不变。仅改 C++，未改 shader/build.zip。
- T2-05 D117 deferred 空组裁剪（320×180，4 帧，D3D11/Vulkan）：`--deferred --lightmap-sets=9 --lightmap-sparse` 让所有可见实例只引用 set0；两后端均输出 `lightmap_sets=9 lightmap_groups=2 lightmap_active_groups=1`、`resource-live live=0 leaked=0`，pass order 只含 `Deferred Lightmap 0`。正常 `--lightmap-sets=9 --shadows` 仍输出 `lightmap_active_groups=2`、`Deferred Lightmap 0/1`。仅改 C++，未改 shader/build.zip。
- T2-05 D118 lightmap hash 预计算（单测 + 320×180，4 帧，D3D11/Vulkan）：`LightmapSet::refreshContentHash()` 与 `loadLightmapSet` 预计算内容 hash，streamer/bridge 保留并复用；`ForwardRenderer` 仅在未预计算时回退扫描。相关 lightmap/SceneStreamer 单测 **34/819**；`--lightmap-cache-test` 新增 `lightmap_hash computes=0 reuses=10`，cache 输出与既有 deferred multi hash 不变；stream-lightmap-layout 双后端通过。仅改 C++，未改 shader/build.zip。
- T2-05 D119 lightmap changed set 原位更新（320×180，4 帧，D3D11/Vulkan）：`--lightmap-update-test` frame 1 修改 set1 像素并 bump revision；set0/set2 exact reuse，set1 使用同 shape 旧 Texture2DArray 逐 layer `updateTexture`。两后端均输出 `lightmap_gpu_update sets=3 creates=3 updates=1 reuses=2 releases=0`、`resource-live live=0 leaked=0`；D116 cache 输出不变。仅改 C++，未改 shader/build.zip。
- T2-05 D121 asset-side CPU 预打包（单测 + 320×180，4 帧，D3D11/Vulkan）：`loadLightmapSet` 在流式 worker 内生成 `LightmapSet::packed`，streamer/bridge 补齐未预打包 set，renderer 直接上传 packed 像素，缺失时同步回退。相关 lightmap/SceneStreamer 单测 **36/846**；`--lightmap-cache-test` 与 `--lightmap-update-test` 均新增 `lightmap_pack computes=0 reuses=4`；cache/update GPU 计数、deferred multi、shadowMask/direction 截图 hash 不变。仅改 C++，未改 shader/build.zip。
- T2-05 D122 动态驻留 Phase 1（320×180，4 帧，D3D11/Vulkan）：`--lightmap-residency-test` 使用 9 个 set、仅 set0 active、budget=1；D124 起首帧只创建 active set，不再先上传 9 个再释放 8 个。两后端均输出 `lightmap_resident sets=9 resident=1 budget=1`、`lightmap_resident_uploads creates=1 releases=0`、`lightmap_sets=9 lightmap_groups=2 lightmap_active_groups=1`、`resource-live live=0 leaked=0`；cache/update/9-set 与 deferred multi hash 不变。仅改 C++，未改 shader/build.zip。
- T2-05 D123 LRU 驻留（320×180，4 帧，D3D11/Vulkan）：同场景 budget=3，`--lightmap-residency-lru-test` 保留 active set0 + 2 个最近活跃 inactive set；D124 起首帧只创建 3 个 resident set。两后端均输出 `lightmap_resident sets=9 resident=3 budget=3`、`lightmap_resident_uploads creates=3 releases=0`、`resource-live live=0 leaked=0`；D122 budget=1、cache/update 与 deferred multi hash 不变。仅改 C++，未改 shader/build.zip。
- T2-05 D124 驻留感知上传（320×180，4 帧，D3D11/Vulkan）：init/revision 不再全量上传 `lightmapSets`，build draw list 后只为 active+LRU resident set 创建纹理；9-set budget=1/3 输出 `lightmap_resident_uploads creates=1 releases=0` / `creates=3 releases=0`，`pending=0`。cache/update 输出仍为 `creates=4 reuses=6 releases=1` / `creates=3 updates=1 reuses=2 releases=0`，deferred multi hash 不变。
- T2-05 D125 驻留恢复分帧（320×180，D3D11/Vulkan）：`--lightmap-residency-restore-test` 9-set/active1/budget4；frames1 只恢复 active + 2 个 LRU inactive，输出 `resident=3 pending=1 restore_budget=2 creates=3 releases=0`；frames4 补齐为 `resident=4 pending=0 creates=4 releases=0`。
- T2-05 D126 恢复预算与 LRU 顺序（320×180，D3D11/Vulkan）：`--lightmap-restore-budget=1 --frames=1` 时 budget4/active1 只恢复 active + 1 个 LRU inactive，输出 `resident=2 pending=2 restore_budget=1 creates=2 releases=0`；缺失非 active resident 按 `m_lightmapLastActiveFrame` 从新到旧恢复。
- T2-05 D127 恢复字节预算（320×180，D3D11/Vulkan）：`--lightmap-restore-budget=0 --lightmap-restore-bytes=1 --frames=1` 时 budget4/active1 不恢复任何 inactive set，输出 `resident=1 pending=3 restore_budget=0 restore_bytes_budget=1 creates=1 releases=0`；默认 64 MiB 下 D125/D126 输出不变。
- T2-05 Phase 2J（单测）：`PriorityTaskPool` 覆盖单 worker 下高 priority 优先、同 priority FIFO、pending `reprioritize`、pending 取消立即出队、运行中取消标记与析构 join；`SceneStreamer` 覆盖 async `requestLoad(desc, priority)`、`setLoadPriority`、`cancelLoad` 后重载、`release` 取消 Loading entry，以及 `queuedLoads/activeLoads` 归零。
- T2-05 Phase 2K（单测）：`AssetRegistry::unregister` 覆盖 refcount 非零拒绝、mesh/material/image/skin 退休、find/assetId/stats/refCount 行为与槽位不复用；`SceneStreamer` 覆盖 `evictAssetPack`、cache invalidation 与析构后的精确退休。
- M12 CI：`tools/ci_regression.ps1` 覆盖 ctest/IDL/shader manifest 校验/M11/M12 截图/CPU skin fallback/sparse/sparse+morph/sparse-12/1000 sparse/deformed bounds 静态裁剪对照/skinned pick/outline/entity filter/alpha-clip pick/alpha-clip property box/LPPV volume/stream switch/stream pack GPU 回收/stream lightmap layout/lightmap sets 9/lightmap GPU cache/lightmap hash/lightmap GPU update/lightmap pack/lightmap residency/deferred sparse groups/command/fallback/1M benchmark/material baseline+clear；D3D11+Vulkan 全量（含 1M benchmark）PASS，Vulkan transient failure 由重试处理；`-ShaderBuild` 仍为可选全量 O3 重建。1M 320×180 bench：`store_physical=512,000,000`、`batch_gpu_bytes=256,256,000`、`gpu_memory 约 0.64–1.33 GB（驱动记账波动）`、`rt_memory=56,675,752`。
- Shader seed：补齐 `forward.fs.2..7`、`forward_buffer.fs.1..5` 与全部 debug DXBC/SPIR-V；T2-04 新增 sparse skin DXBC/SPIR-V；T2-03 Phase 6 新增 `picking_alpha`，Phase 7 新增 `picking_instanced`/`picking_alpha_instanced` DXBC/SPIR-V；Phase 5D 新增 `probe_downsample` DXBC/SPIR-V；manifest **814/814**，`shader_build.py --check` 为 0 missing。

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
| `test_lightmap_probe` | 索引/ST/SH 插值、LPPV AABB 三线性/clamp、动态 volume 更新 | `docs/09` |
| `test_apv` | `.apv` 格式/哈希/覆盖校验、三线性/边界/fallback 采样、sidecar/导入/动态更新 | `docs/17` |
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
| `m_ecs_probe` | SH 探针（custom/blend/LPPV volume/APV Phase A/B/C/D/E） |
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














