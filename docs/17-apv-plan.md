# 17 APV 自适应探针体积设计与实施计划

> 状态：2026-12-03 规划稿；Phase A（格式/loader/validator/采样/sidecar/导入/smoke）、Phase B（BVH/自适应 placement/去重/validity/dilation/virtual offset/`.apv` 序列化/`apv_bake` CLI）、Phase C（直接光 NEE/间接光路径追踪/常量天空/材质 albedo+emissive/SH 投影）、Phase D（sky occlusion 烘焙/运行时组合/动态实体/fallback/stats）、Phase E（CPU cell streaming/异步加载/引用计数/相机优先级/卸载 fallback）与 Phase F 核心（Texture3D、GPU brick pool、root indirection、deferred per-pixel SH ambient、FrameSettings opt-in）已实现；Phase F 另完成 resident-only GPU cell residency streaming（按 resident bricks 分配 pool slots，free-list 复用、resident 增长/低利用率时紧凑重建、空 resident 释放 pool）与基础 forward per-pixel（base + normal-map material variants/property texture，buffer 采样，8-corner trilinear probe；mask/alpha/double-sided 通过 runtime material flags 支持，property texture 路径也统一使用 runtime normal/mask/double-sided）。Phase G 已开始：L2（`shBands=2`）已接入 per-instance/deferred/forward GPU 路径；normal/view bias 已按 HDRP `ProbeVolume.hlsl` 语义接入 deferred/forward per-pixel（`u_apv_sampling`，默认 normal 0.05 m/view 0.1 m，可选按 `minDistanceBetweenProbes` 缩放；per-instance 仍在实体原点无 bias）；sky shading direction 已接入 deferred/forward per-pixel（从插值后 sky occlusion L1 的 `(x,y,z)` 求方向，零长度回退几何法线，`u_apv_sampling.w` 控制）；跨 brick/level blend 已接入 deferred/forward per-pixel（仅 level transition 的最近 brick 面，按 probe spacing 平滑混合；同 level 边界跳过，`volumeParams.w` 控制）；bake-time denoise 已接入（有效 probe 的距离加权空间平滑，默认关闭，`denoiseIterations/denoiseDistance/denoiseStrength` 控制）；bake-time probe occlusion 已接入（最多 4 个 `occlusionMaskChannel` 的 mixed light 逐 probe shadow ray 可见度，swizzle 到 4 通道，`.apv` 可选 section，forward/deferred per-pixel 应用）；APV debug view 已接入。Phase C 的 `sky=baked` 使用常量天空；Phase D 支持 `sky=occlusion` 的 L0/L1 visibility 与当前全局天空 SH 组合，环境贴图仍留后续。
> 范围：T2-02 APV（Adaptive Probe Volume）；LPPV Phase 1 保留为 fallback。
> 决策基线：
> - APV 使用项目自有 `.apv` 二进制格式和自有烘焙器，不导入 Unity APV 资产；C04 的“Unity APV 资产导入”仍冻结。
> - 运行时同时规划 **per-instance** 与 **per-pixel** 两种采样模式，按 volume/group 选择。
> - 天空同时规划 **baked** 与 **occlusion** 两种模式：前者把天空烘进 SH，后者存 sky occlusion，运行时与当前天空 SH 组合。
> - 先落地 per-instance + sky occlusion；per-pixel 作为独立阶段，不和 per-instance 混在一个 PR 里。
> 上游：`docs/16-t2-backlog.md` T2-02、`renderer/docs/m12-checklist.md` C04、`docs/14-risks-decisions.md` D73/D74/D86。

## 1. 背景与目标

### 1.1 当前状态

- LPPV Phase 1 已接：`LightProbeVolume` 是 AABB + 均匀 SH 网格，导入时按实体原点三线性采样，写入 `unity_SHCoefficients`；动态实体由 `updateProxyVolumeProbeEntities` 重新采样（`src/ecs_lighting/probes.h/.cpp`）。
- APV Phase A/B/C/D/E 已接：自有 `.apv` 格式/loader/采样、sidecar/导入、per-instance SH，BVH placement/`apv_bake` 工具，直接光/间接光/常量天空/材质 albedo+emissive 的 SH 烘焙，sky occlusion 烘焙、运行时组合、动态实体重采样和 fallback/stats，以及 CPU cell streaming（cell 级异步加载/卸载、引用计数、相机优先级、cell 偏移读取、卸载 fallback/重载重采样）。Phase F 已接 `gfx::Texture3D`、APV GPU brick pool/root indirection（`renderer/src/render/lighting/apv_gpu.*`）、`apv.sc` deferred per-pixel SH ambient、`FrameSettings::AdaptiveProbeVolume`，以及 `ApvCellStreamer`→bridge→GPU 的 resident-only cell residency streaming（`setApvStreamingVolumes`、`cellResident`、同 layout 增量上传/卸载/重载、free-list slot 复用与按 resident 数紧凑重建）；当前 opt-in，基础 forward APV 已接（base/normal-map variant/property texture，8-corner trilinear；mask/alpha/double-sided 由 runtime material flags 覆盖，property texture 路径同样支持 runtime normal/mask/double-sided/alpha）。Phase G L2 已接：`shBands=2` 时 `ApvGpuVolume` 携带 7 个 SH vec4，deferred 用可选 L2 3D texture（4 段）、forward 用 9 vec4/probe buffer；per-instance、deferred per-pixel 与 forward per-pixel 都使用同一组 L2 系数。Phase G 的 normal/view bias 已接：`u_apv_sampling` 携带 `(normalBias, viewBias, scaleByMinProbeDistance)`，采样位置按 `pos + normal * normalBias + viewDir * viewBias` 偏移（`viewDir` 为 surface→camera），并在 volume/cell/brick 边界判断前应用；默认值与 HDRP `ProbeVolumesOptions` 一致，per-instance CPU 路径不改。Phase G 的 sky shading direction 已接：`PipelineSettings::probeVolumeSkyShadingDirection` 默认 false，`u_apv_sampling.w` 控制；occlusion 仍按几何法线求 visibility，动态天空 SH 改为按 per-probe 方向求值，当前从插值后 sky occlusion L1 的 `(x,y,z)` 归一化得到方向，零长度回退法线；仅 deferred/forward per-pixel，per-instance CPU 不改。Phase G 的跨 brick/level blend 已接：root indirection 使用 cell 全局 finest-brick 坐标，shader 在相邻 brick level 不同的最近面按 `1-smoothstep` 混合当前与相邻 brick 的 irradiance，默认 `probeVolumeBrickBlend=true`，per-instance CPU 不变。Phase G 的 APV debug view 已接：新增 `DebugDisplayMode::ApvBrickLevel/ApvProbeValidity/ApvSkyOcclusion` 与 `debug_apv.fs` 全屏 pass，用深度重建世界位置，采样 root indirection/pool aux，按 brick level/validity/sky occlusion 着色；smoke 用 `--apv-debug=level|validity|sky` 驱动。Phase G 的 probe occlusion 4 灯已接：`bake.probeOcclusion` 对最多 4 个 `occlusionMaskChannel` 做逐 probe shadow ray，按 Unity `LightProbeOcclusion` swizzle 到 `.apv` 可选 unorm8 section；per-instance 写 `SHCoefficients::sh[7]`，forward/deferred per-pixel 写 `SurfaceData.shadowMask`。GPU 预算已接 `ApvGpuBudget`/`PipelineSettings::probeVolumeMaxBricks/probeVolumeMaxPoolBytes` 与 `FrameDiagnostics`。原阻塞项是 C04：Unity Lightmap/APV/Volume/DecalProjector 资产与烘焙依赖 Unity Editor，glTF 没有 APV 表示。
- 现有渲染路径已经是 per-instance SH texel（`BuiltinMaterialPropertyUnity_SHCoefficients`，shader 读 `unity_SHCoefficients` texel 7–14），所以 per-instance APV 不需要新增 sampler/uniform/shader 变体。
- `FrameSettingsField::AdaptiveProbeVolume` 和 `NormalizeReflectionProbeWithProbeVolume` 已存在，但 `supportProbeVolume=false` 时被 gate（`renderer/src/render/pipeline/frame_settings.cpp:758-759`）。

### 1.2 本计划的目标

1. 定义项目自有 APV 资产格式：sidecar 元数据 + `.apv` 二进制。
2. 定义项目自有 APV 烘焙器：自适应 brick 细分、probe 去重、validity/dilation、virtual offset、直接光/间接光/天空、可选 sky occlusion。
3. 定义 per-instance 运行时：实体原点采样 APV，写 per-instance SH，复用现有渲染路径；支持动态实体和 Phase E cell streaming fallback。
4. 定义 per-pixel 运行时：APV brick pool + indirection + 3D texture 采样，按像素求值；作为独立 opt-in 后端。
5. 定义 sky occlusion 模式：APV 存 static SH + sky occlusion，天空变化时不需要重烘焙。
6. 给出阶段划分、代码落点、测试/验收、风险和开放问题。

### 1.3 非目标

- 不导入 Unity APV 资产、不解析 Unity `ProbeVolumeAsset`/`ProbeVolumeBakingSet` 二进制。
- 不追求和 Unity APV 二进制兼容；只对齐概念和大致功能。
- 不做 Unity Editor 集成、不在编辑器里编辑 probe volume。
- v1 不做 probe adjustment volume、lighting scenario、rendering layer、L2 默认烘焙；probe occlusion 四灯已在 Phase G 补为可选 bake 输出。
- per-pixel 不做 Unity 的完整 indirection entry/anti-leak 算法；先实现可验证的最小 per-pixel 采样，再按质量需求补。

## 2. 运行模式矩阵

`sampling` 和 `sky` 是两个独立维度，可自由组合：

| sampling | sky | 大物体内部 | 天空变化 | 运行时路径 |
|---|---|---|---|---|
| `instance` | `baked` | 无梯度 | 需要重烘焙 | CPU 采样，现有 per-instance SH |
| `instance` | `occlusion` | 无梯度 | 不重烘焙，重新组合 SH | CPU 采样 + 天空变化更新 |
| `pixel` | `baked` | 有梯度 | 需要重烘焙 | GPU 3D texture + per-pixel shader |
| `pixel` | `occlusion` | 有梯度 | 不重烘焙，shader 组合 | GPU 3D texture + 动态天空 occlusion |

落地顺序：

1. `instance + baked`：格式/烘焙/运行时最小闭环。
2. `instance + occlusion`：去掉天空重烘焙限制，仍然不改 shader。
3. `pixel + baked`：独立 GPU 后端，解决大物体内部梯度。
4. `pixel + occlusion`：最终组合。

目标默认：`sampling=instance`，`sky=occlusion`。Phase D 已实现 `sky=occlusion` 的烘焙与运行时组合；`sampling=pixel` 只对需要的 volume/group 开启。

## 3. 数据格式

### 3.1 Sidecar

在 `ecs` 下新增 `apvVolumes[]`，与现有 `probeVolumes[]`（LPPV）并存：

```json
{
  "ecs": {
    "apvVolumes": [
      {
        "name": "main",
        "data": "main.apv",
        "min": [-40, -1, -40],
        "max": [40, 15, 40],
        "minDistanceBetweenProbes": 1.0,
        "simplificationLevels": 3,
        "probeOffset": [0, 0, 0],
        "shBands": 1,
        "sampling": "instance",
        "sky": "occlusion",
        "skyOcclusionBands": 1,
        "fallback": { "mode": "ambient" },
        "bake": {
          "samplesPerProbe": 256,
          "indirectBounces": 2,
          "virtualOffsetDistance": 0.0,
          "dilationDistance": 2.0,
          "maxProbes": 500000,
          "seed": 1234,
          "splitTriangleThreshold": 1,
          "denoiseIterations": 0,
          "denoiseDistance": 0.0,
          "denoiseStrength": 0.5,
          "probeOcclusion": false
        }
      }
    ],
    "instanceGroups": [
      {
        "name": "rocks",
        "mesh": "rock",
        "material": "rock_mat",
        "count": 1000,
        "transforms": "rocks.ecsinst",
        "probe": {
          "mode": "apv",
          "volume": "main",
          "fallback": "ambient"
        }
      }
    ]
  }
}
```

字段：

| 字段 | 必填 | 说明 |
|---|---|---|
| `name` | 是 | volume 唯一名 |
| `data` | 是 | `.apv` 路径，相对 sidecar 目录 |
| `min`/`max` | 是 | authoring bounds；烘焙器 pad 到 cell 网格 |
| `minDistanceBetweenProbes` | 是 | 最细 probe 间距，>0 |
| `simplificationLevels` | 是 | `S`，2..5；cell 为 `3^S` 个最细 brick |
| `probeOffset` | 否 | 探针网格偏移，烘焙时应用；运行时以 header 为准 |
| `shBands` | 否 | `1`=L1（默认），`2`=L2 |
| `sampling` | 否 | `instance`（默认）或 `pixel` |
| `sky` | 否 | `baked`（Phase D 前默认）或 `occlusion`（Phase D 起支持的目标默认） |
| `skyOcclusionBands` | 否 | v1 固定 `1`（4 float/probe） |
| `fallback` | 否 | `ambient` 或 `volume`；`volume` 需 `fallbackVolume` |
| `bake` | 否 | 仅烘焙器读取 |

Phase A 的导入闭环最初使用 `sky=baked`；Phase D 起 `sky=occlusion` 可加载并由运行时与当前天空 SH 组合。

`instanceGroups[].probe`：

- 新增 `ProbeUsage::AdaptiveProbeVolume`。
- `"mode": "apv"`，`volume` 引用 `apvVolumes[].name`。
- `fallback` 可以是 `"ambient"` 或 `"volume"`；`"volume"` 时用 `"fallbackVolume": "room"` 指向 LPPV。

### 3.2 `.apv` 二进制

小端、不压缩、version 1。文件结构：

```text
[Header 128B]
[ApvCellDesc * cellCount]
[ApvBrick * brickCount]
[SH * probeCount * 3 * coeffCount]
[Validity * probeCount]
[SkyOcclusion * probeCount * 4]   // sky=occlusion 时存在
[Support * probeCount * 3]       // virtual offset，可选
```

所有 section 16 字节对齐；header 中的 offset 是文件绝对偏移。

#### Header

```cpp
struct ApvHeader {
    uint32_t magic;                  // "HAPV" = 0x56504148
    uint16_t version;                // 1
    uint16_t headerSize;             // 128
    uint32_t flags;
    uint32_t shBands;                // 1 = L1, 2 = L2
    uint32_t simplificationLevels;   // S
    uint32_t cellCount;
    uint32_t brickCount;
    uint32_t probeCount;             // = brickCount * 64
    float    minDistanceBetweenProbes;
    Vec3     min;                    // grid origin
    uint32_t cellCounts[3];
    uint32_t reserved0;
    uint64_t cellTableOffset;
    uint64_t brickTableOffset;
    uint64_t shOffset;
    uint64_t validityOffset;
    uint64_t skyOcclusionOffset;     // 0 表示没有
    uint64_t supportOffset;          // 0 表示没有
    uint64_t contentHash;            // FNV-1a，hash 字段自身按 0 计算
    uint64_t probeOcclusionOffset;   // 0 表示没有；每 probe unorm8×4
};
static_assert(sizeof(ApvHeader) == 128);
```

`flags`：

| bit | 名称 | 说明 |
|---|---|---|
| 0 | `HasVirtualOffsets` | Support section 存在 |
| 1 | `HasSkyOcclusion` | SkyOcclusion section 存在 |
| 2 | `HalfSH` | 保留，v1 为 0（float32） |
| 3 | `HasL2` | `shBands=2` 的镜像位，便于快速判断 |
| 4 | `HasProbeOcclusion` | ProbeOcclusion section 存在（每 probe 4 个 light channel） |
| 5..31 | reserved | 必须为 0 |

#### CellDesc

```cpp
struct ApvCellDesc {
    int32_t coord[3];
    uint32_t brickStart;   // global brick index
    uint32_t brickCount;
    uint32_t flags;        // runtime-only，序列化为 0
    uint32_t reserved;
    uint32_t reserved2;    // 补齐到 32B
};
static_assert(sizeof(ApvCellDesc) == 32);
```

#### Brick

```cpp
struct ApvBrick {
    int32_t position[3];      // 最细 brick 单位，相对 cell min
    uint32_t subdivisionLevel; // 0..S
};
static_assert(sizeof(ApvBrick) == 16);
```

### 3.3 几何语义

```text
brickSize0       = 3 * minDistanceBetweenProbes
cellSizeInBricks = 3^S
cellSizeMeters   = brickSize0 * 3^S
brickSize(L)     = brickSize0 * 3^L
cellMin          = header.min + cell.coord * cellSizeMeters
brickMin         = cellMin + brick.position * brickSize0
```

- `level S` 的 brick 覆盖整个 cell，是根 brick。
- `level 0` 是最细 brick，内部 probe 间距 = `minDistanceBetweenProbes`。
- 每个 brick 固定 4×4×4 = 64 个 probe，局部索引 `x + 4 * (y + 4 * z)`。
- probe 世界位置 = `brickMin + (local / 3) * brickSize(level)`。
- 同一 cell 的 bricks 必须**互不重叠且完整铺满 cell**；细分时父 brick 被 27 个子 brick 替换。
- `probeIndex = brickIndex * 64 + local`。
- SH 段布局：`[probe][channel][coefficient]`，`coefficientCount = shBands == 1 ? 4 : 9`。
- Validity：每 probe 1 byte，0 = invalid，1..255 = confidence。
- SkyOcclusion：每 probe 4 个 float，布局 `(DC, x, y, z)`，与 Unity APV 的 L0/L1 visibility 概念对齐；`sky=baked` 时为 0。
- Support：每 probe 3 个 float，virtual offset，仅调试/可视化；运行时采样仍用原 lattice。
- `contentHash` 覆盖 header（hash 字段置 0）+ 所有 section。

### 3.4 per-pixel 的格式关系

per-pixel 不改变 `.apv` 文件格式。运行时加载同一份 per-probe 数据，额外上传到 GPU brick pool/3D texture，并维护 cell/brick indirection。`sampling` 只影响运行时路径，不影响烘焙输出。

### 3.5 校验规则

加载时必须校验：

- magic/version/headerSize、offset 在文件内、section 大小不溢出；
- `cellCount == cellCounts[0] * cellCounts[1] * cellCounts[2]`；
- `probeCount == brickCount * 64`；
- `subdivisionLevel <= simplificationLevels`；
- brick position 非负、按自身尺寸对齐，`position + 3^L <= cellSizeInBricks`；
- 同一 cell 的 brick 无重叠且完整覆盖 cell；cell coord 在 `cellCounts` 内且无重复；
- probe SH 全部 finite，validity/skyOcclusion 范围合法；
- `contentHash` 匹配；
- `shBands`、`simplificationLevels`、`minDistance` 与 sidecar 声明一致；不一致报错或明确警告。

## 4. 烘焙器

新增 `tools/apv_bake.cpp`，CMake target `apv_bake`。输入 scene + sidecar，读取 `apvVolumes[].bake`，输出 `apvVolumes[].data`。

### 4.1 输入

- 静态 renderer 的三角形、世界变换、材质 baseColor/emissive；
- directional/point/spot/area 灯光；
- sky environment map / 全局 ambient SH；
- 忽略动态/skinned/Morph 物体（v1）；
- 可选 layer mask、min renderer volume size。

### 4.2 自适应细分

对每个 cell：

```text
root = { position=(0,0,0), level=S }
stack = [root]
while stack:
  b = pop
  if b.level > 0 and ShouldSplit(b) and budget allows:
    push 27 children at level-1:
      child.position = b.position + childOffset * 3^(b.level-1)
  else:
    bricks.push(b)
```

`ShouldSplit(b)`：

- brick AABB 按 `probeSpacing(level) + dilationDistance` 膨胀后与静态几何相交；
- 或三角形数量超过 `splitTriangleThreshold`；
- 或可选 importance（lightmap texel density / reflection probe / 手动标记）超过阈值；
- 全局 `maxProbes` 预算还允许。

结果必须保持 bricks 对 cell 的完整、无重叠覆盖。空旷区域保持粗 brick，几何表面附近细分到 level 0。

### 4.3 Probe 生成与去重

- 每个 brick 生成 64 个 probe。
- 按量化世界位置去重（epsilon ≈ `1e-3 * minDistance`）。
- **只对唯一 probe 烘焙一次**，再把 SH/validity 写回所有重复的 brick slot。
- 相邻 brick / 相邻 cell 的共享边界 probe 必须完全一致，避免接缝。
- 文件仍然按 Unity 风格每 brick 存 64 份（重复数据换简单寻址）；后续可加 unique probe table 优化。

### 4.4 Virtual offset（可选）

- 对落在几何内部的 probe：
  - 在 26/32 个方向搜索 `virtualOffsetDistance`；
  - 找最近几何外位置；
  - 移动 probe，记录 offset 到 Support 段；
  - 找不到则 validity=0。
- Phase B 已实现可选项：`virtualOffsetDistance > 0` 时按 26 方向搜索并写 Support；默认 0，先走 invalid+dilation。

### 4.5 Validity / dilation

- probe 在体积外或几何内部：validity=0。
- 否则 validity=255。
- 对无效 probe，在 `dilationDistance` 内找有效 probe，按距离加权平均 SH；给较小 validity（例如 32），减少黑缝。
- 参考 Unity `ProbeGIBaking.cs:1646-1820` 的 dilation/anti-leak 思路，不要求算法完全一致。

### 4.6 光照烘焙

每个唯一有效 probe 输出 Unity 约定的 SH 系数（最终给 `packUnitySHCoefficients` 的 `3×9`）：

- **直接光**：directional/point/spot 做 NEE + shadow ray；area 以 8 个面积采样点近似，并做逐样本遮挡。直接光按 clamped-cosine lobe 投影，directional/point/spot 使用与渲染器一致的 range/spot attenuation。
- **间接光**：每个 probe 在球面均匀采样，命中 diffuse 三角形后继续余弦半球路径；默认 `indirectBounces` 次 surface bounce，v1 不做 Russian roulette。
- **天空**：`sky=baked` 时 ray miss 累加常量 `skyColor * skyIntensity`；`sky=occlusion` 时 static SH 不累加天空，改由 Phase D 的 visibility section 运行时组合。
- **材质**：静态 group 的 `baseColorFactor` 作 albedo，`emissiveFactor * emissiveStrength` 计入自发光；v1 只做 diffuse，不采样贴图。
- **SH 投影**：标准 real SH，按 Unity `SphericalHarmonicsL2` 系数顺序输出。
- `shBands=1` 写 L1 的 0..3，4..8 补 0；`shBands=2` 写 9 个。
- 运行时统一 `packUnitySHCoefficients(c, Vec4(1,1,1,1))`；如果后续有 probe occlusion，再传对应 occlusion。
- 空 BVH 且无光源时直接走常量天空快路径；有几何时 path trace 负责天空可见性/间接光。

校准：

- 空场景 + 常数天空 `skyColor`：每个 probe 必须得到 `c[ch][0] = skyColor[ch]`，其余为 0；`evaluateSH9` 任意法线返回 `skyColor`。
- 方向光 `L`、方向 `l`：L1 取 clamped-cosine 最小二乘近似，峰值约 `0.75L`；L2 峰值约 `1.06L`，背向仍有少量 ringing。测试按容差验收，不要求逐方向精确。
- 点光/聚光按 `1/r² * range window` 衰减；遮挡由 BVH shadow ray 决定。
- 两次烘焙字节一致，`contentHash` 一致。

### 4.7 Sky occlusion 烘焙

`sky=occlusion` 时：

1. 对每个唯一 probe，从 probe 位置向天空方向采样 N 条 ray（默认 2048，可配）。
2. 记录每条 ray 是否可见天空（命中几何则为 0，否则为 1）。
3. 把 visibility 投影成 L0/L1 SH：4 个 float `(DC, x, y, z)`。
4. 光照烘焙不再把天空累加进 static SH；static SH 只包含直接光 + 间接光 + emissive。
5. 序列化到 SkyOcclusion section。

运行时组合：

```text
SH_static  = APV static SH
skySH      = 当前 sky 的 irradiance SH（全局）
SH_final   = SH_static + combine(skyOcclusion, skySH)
```

- 本项目把 SkyOcclusion 存为未归一化的 visibility moments
  `(DC, x, y, z) = (avg v, avg v*dir.x, avg v*dir.y, avg v*dir.z)`，
  因此 `visibility(n) = clamp(DC + x*n.x + y*n.y + z*n.z, 0, 1)`；这与 Unity 的 L0/L1 概念对齐，但不追求二进制/数值完全一致。
- 常量天空（`makeConstantSH`）走精确路径：`SH_final[ch] += visibility(n) * skyColor[ch]` 投影到 L1；非恒定 sky SH 用固定方向采样投影到 L1/L2（`shBands=1/2`）。
- `skyOcclusionSamples=2048` 默认；空 BVH 直接写 `(1,0,0,0)`，避免采样噪声。
- 参考 Unity `ProbeVolume.hlsl:705-718`（`EvalSHSkyOcclusion`）和 `ProbeGIBaking.SkyOcclusion.cs`。

### 4.8 Probe occlusion 四灯（Phase G）

- 参考 Unity APV 的 `LightProbeOcclusion`/`occlusionMaskChannel`：每个 probe 存 4 个 `[0,1]` visibility，按 `light.occlusionMaskChannel`（0..3）swizzle；没有 light 占用的 channel 填 1（neutral），避免把未参与 shadow mask 的灯完全压黑。
- sidecar `bake.probeOcclusion=true` 时启用；bake light 需带 `occlusionMaskChannel`，重复 channel 报错。与 Unity 一致，只对有效 probe 烘焙；invalid probe 通过 dilation 补，未补的保持 neutral。
- directional/point/spot 从 probe 位置向灯做 BVH shadow ray（point/spot 超 range 或 spot 超 cone 时返回 1）；area 用 8 个面积采样点求可见比例。统计 `probeOcclusionRays/probeOcclusionProbes`；默认关闭，既有 bake 输出不变。
- `.apv` 新增可选 `ProbeOcclusion` section：每 probe 4×unorm8，`ApvFlagHasProbeOcclusion` + `probeOcclusionOffset`；loader/lod cell streaming/序列化/校验同步支持。
- GPU forward buffer 每 probe 增加 1 个 vec4（stride 9→10 vec4）；`u_apv_occlusion.x` 表示数据可用。per-instance CPU 采样把 APV occlusion 写入 `SHCoefficients::sh[7]`（Unity `unity_ProbesOcclusion` texel）；forward APV 在 light loop 前写入 `SurfaceData.shadowMask`，deferred 在 `GBufferLightmap` 的 SH 分支写同一 mask，再由 `light_loop.sc` 按 `occlusionMaskChannel` 选择；`--apv-occlusion` smoke 使用 sun channel 2。

### 4.9 序列化与确定性

- cell 按 `coord` 稳定排序（x fastest、再 y、再 z）。
- brick 按 `level desc, z, y, x` 稳定排序。
- probe 按 brick 顺序 + 局部 `x fastest`。
- section 16 字节对齐，padding 置 0。
- 计算 `contentHash` 时把 header 的 hash 字段置 0。
- 同一平台、同一 seed、同一输入必须字节一致。

### 4.9 CLI 与 bake 配置

```text
apv_bake --scene <scene.gltf> --sidecar <scene.hdrp.json>
         [--volume <name>] [--jobs <N>] [--force] [--validate-only]
         [--samples <N>] [--bounces <N>]
         [--sky-color <r,g,b>] [--sky-intensity <value>]
         [--constant-sh <r,g,b>]
```

`--validate-only` 只加载并校验已有 `.apv`，不需要 `--scene`；`--force` 覆盖已有输出，否则跳过；`--jobs` 暂为预留；`--samples/--bounces/--max-probes/--probe-occlusion` 覆盖 sidecar `bake`；`--sky-color` 默认 `0.5,0.5,0.5`、`--sky-intensity` 默认 `1`；`--constant-sh` 显式关闭光照烘焙并写常数 SH，用于 Phase B 回归/fixture。

`bakeApvPlacement` 保留 Phase B 常数路径；Phase C 通过 `bakeApvVolume(desc, bvh, const ApvBakeLighting&, ...)` 接收灯光/常量天空/材质输入。

默认读取 sidecar 的 `ecs.apvVolumes[].bake`；缺省值：

```json
{
  "samplesPerProbe": 256,
  "indirectBounces": 2,
  "virtualOffsetDistance": 0.0,
  "dilationDistance": 2.0,
  "maxProbes": 500000,
  "seed": 1234,
  "splitTriangleThreshold": 1,
  "skyOcclusionSamples": 2048,
  "denoiseIterations": 0,
  "denoiseDistance": 0.0,
  "denoiseStrength": 0.5,
  "probeOcclusion": false
}
```

输出 stats：cells/bricks/probes/unique/valid/invalid/dilated/denoised/denoiseSamples/probeOcclusionRays/probeOcclusionProbes/offsets/sharedSlots、bake 秒数、文件字节数、contentHash；`rootBudgetExceeded`/`budgetLimited` 走 stderr warning。

## 5. 运行时

### 5.1 per-instance 路径

新增 `src/ecs_lighting/apv.{h,cpp}`：

```cpp
bool loadApvVolume(const std::filesystem::path& path, ApvVolume& volume, std::string* error);
bool writeApvVolume(const std::filesystem::path& path, const ApvVolume& volume,
                    std::string* error); // Phase A 测试/fixture 用
bool validateApvVolume(const ApvVolume& volume, std::string* error);
bool validateApvVolumeDesc(const ApvVolumeDesc& desc, const ApvVolume& volume,
                           std::string* error);
bool sampleApvVolumeSH(const ApvVolume& volume, Vec3 position,
                       ecs::SHCoefficients& out, std::string* error);
std::size_t updateApvProbeEntities(entt::registry& registry,
                                   const std::vector<ApvVolume>& volumes,
                                   std::string* error);
```

采样流程：

1. 找 cell：`cellCoord = floor((p - header.min) / cellSizeMeters)`；越界返回 false。
2. 在该 cell 的 bricks 中找包含 `p` 的唯一 brick（bricks 不重叠）。
3. `u = (p - brickMin) / (brickSize / 3)`，取 8 个 probe 做三线性。
4. 权重 = 三线性权重 × `validity / 255`。
5. 如果总权重太小，找同 brick 内最近有效 probe；仍没有则 fallback。
6. `SH_static = packUnitySHCoefficients(c, occlusion)`。
7. 如果 `sky=occlusion`：`SH_final = SH_static + combine(skyOcclusion, currentSkySH)`；Phase D 已接 `sampleApvVolumeSHWithSky` / `combineApvSkyOcclusion`。
8. 写 `BuiltinMaterialPropertyUnity_SHCoefficients`。

导入/更新：

- `ProbeUsage::AdaptiveProbeVolume`；`ecs::ApvProbeTag` 除 `volumeIndex` 外缓存 `lastPosition`/`lastSkyRevision`。
- 导入时按实体原点采样，写 SH 组件；`ApvVolume` 运行时字段保存 sidecar 的 fallback 配置。
- `updateApvProbeEntities` 以 `moveEpsilon` 跳过静止实体；天空 revision 变化只重采样 `sky=occlusion` 实体；只 patch SH 真正变化的实体。
- `ApvRuntimeSettings` 提供 `sky`（SH + enabled + revision）、`ambientSH`、`fallbackVolumes` 与 `moveEpsilon`；`ApvUpdateStats` 记录 `entities/sampled/skipped/moved/skyUpdates/patched/fallbacks/volumeFallbacks/ambientFallbacks/invalidProbes`。
- 采样顺序：APV 有效 → `fallbackVolume` 指向的 LPPV → `ambientSH`。一次性 `ApvVolume` 的 fallback 不写 lastPosition；Phase E streaming 更新额外记录 cell index/revision，cell 卸载后写 fallback，cell 重载导致 revision 变化时自动重采样，不会每帧重复 fallback。
- 渲染器/shader 不改，因为复用现有 per-instance SH texel。

### 5.2 per-pixel 路径

目标：按像素采样 APV，解决大物体内部无梯度。作为独立 opt-in 后端。

当前实现（Phase F 核心）：

- `gfx::Texture3D` 已补：`TextureDesc.depth/is3D`、`Texture::update3D`、`ResourceManager::updateTexture3D`；shader 用 `SAMPLER3D`/`texture3DLod`。
- GPU pool 用 2 张 packed RGBA32F 3D texture：SH texture 的 depth 分 3 段存 R/G/B L1 SH，aux texture 的 depth 分 2 段存 sky occlusion/validity weight；`shBands=2` 时另建可选 L2 3D texture，depth 分 4 段存 R/G/B/C（对应 HDRP `ProbeVolume.hlsl` 的 L2_0..L2_3 语义），L1 volume 不分配该纹理；SH/sky/L2 在 CPU 侧预乘 validity，shader 采样后除以 weight，保留三线性 invalid 权重语义。
- Volume 元数据（min/cellCounts/root dims/cell size/sky mode/shBands）进 `ApvUniforms` 数组；root brick→pool slot indirection 进 `Buffer<uint>`，按 `slot | level` 打包。
- Brick pool 按 4×4×4 probe 分块；当前 L1/L2、最多 8 个 volume、8192 bricks；超出即回退 per-instance/global。
- `ApvCellStreamer` 的 `volumeInfo/volumeName/loadedCellPayload` 暴露已加载 cell；`EcsRenderSceneBridge::setApvStreamingVolumes` 把 metadata 与 resident cell payload 转成 renderer DTO，未加载 cell 写零 validity 并标记 `cellResident=0`。
- `ApvGpu` 对相同 volume/cell/brick layout 复用 GPU pool，只上传 resident cell 的 brick probe 并增量更新 root indirection；卸载 cell 清零 root entry，重载重新上传。pool 只按 resident bricks 分配 slots，卸载释放到 free-list，重载复用；resident 增长到容量外或利用率 ≤25% 时按 resident 数重建紧凑 pool（defrag），resident 归零时释放 pool。
- `EcsRenderSceneBridge::setApvVolumes` 仍支持整 volume DTO；`ForwardRenderer::updateApv` 在 revision 变化时调用 `ApvGpu::update`，同 layout 走增量 cell 路径；`ApvGpuStats`/`FrameDiagnostics` 增加 `residentBricks/slotCapacity/slotReuses/slotDefrags`。

Shader / pass：

- `renderer/shaders/lighting/apv.sc` 输出 per-pixel irradiance，`sky=occlusion` 在 shader 内按 `visibility(n)=clamp(DC+x*n.x+y*n.y+z*n.z)` 组合当前天空 SH。
- 当前接入 `Deferred SH Ambient`（只影响非 lightmap 的 SH 像素），因为该 pass 有 stage 5–9/15 空闲；forward 使用独立 `forward_apv*.fs` 变体，`ApvGpu::bindForward` 在 stage 13 绑定 root+probe 数据 buffer，`apv_buffer.sc` 按 4³ probe 网格做 8-corner trilinear 读取（与 CPU `sampleApvVolumeSH` 的 brick 内三线性一致）。
- Forward APV 对所有非 lightmap/unlit/transparent 的 lit 对象启用；base 与 normal-map 使用 APV fragment variant，mask map、alpha clip、double-sided 通过 `u_object_lightLayerMask.z` runtime flags 处理（不再编译 16 个材质组合），property texture 的 APV 路径同样支持 base/normal + runtime mask/alpha/double-sided；非 APV property texture 路径也共享 runtime normal/mask/double-sided 处理。lightmap、unlit、transparent 回退 per-instance。APV forward pass 保留 contact shadow（`HBG_CONTACT_SHADOW_TEXTURE`/stage 11）、compare shadow、cookie、reflection probe 和 property texture，PCSS/point raw sampler 仍关闭；`ForwardRenderer::FrameDiagnostics.apvForwardDraws` 报告使用次数。
- `ApvGpu::updateForwardBuffer` 将 root entries 与 resident probe 的 R/G/B/L2/sky/weight 打包为一个 `Buffer<float>`；L1 每 probe 5 个 vec4（80 bytes），L2 为 9 个 vec4（144 bytes），full/incremental cell 更新都会刷新，空 resident 释放。
- `FrameSettingsField::AdaptiveProbeVolume` + `PipelineSettings::supportProbeVolume` gate；无数据/关闭时绑定 fallback 3D texture，走原 per-instance SH，smoke 对常量 APV 验证 0 diff。
- `--probe=apv --apv-per-pixel --deferred` 是 deferred opt-in smoke；`--apv-forward` 无 `--deferred` 时驱动 forward APV；`--apv-gradient` 只用于测试体积内梯度，`--apv-l2` 使用 `shBands=2` fixture 驱动 L2，`--apv-streaming` 用真实 3-cell `.apv` 文件驱动连续加载、部分卸载、槽位复用、紧凑重建和空 resident 释放/重载。
- normal/view bias 参考 HDRP `ProbeVolume.hlsl`：`biasedPosWS = posWS + normalWS * normalBias + viewDirWS * viewBias`，`viewDirWS` 是 surface→camera（本项目的 `viewWS` 归一化）；`PipelineSettings` 新增 `probeVolumeNormalBias`（默认 0.05）、`probeVolumeViewBias`（默认 0.1）与 `probeVolumeScaleBiasWithMinProbeDistance`（默认 false），smoke 可用 `--apv-normal-bias/--apv-view-bias/--apv-bias-scale` 覆盖；只影响 per-pixel GPU 路径，per-instance CPU 采样仍按实体原点。
- sky shading direction 参考 HDRP `EvaluateOccludedSky`：occlusion 仍按几何法线 `N` 求 visibility，动态天空 SH 改为按 per-probe sky direction 求值；当前从插值后 sky occlusion L1 的 `(x,y,z)` 归一化得到方向，零长度回退 `N`，不引入 bake-time direction index table。`PipelineSettings::probeVolumeSkyShadingDirection` 默认 false，`u_apv_sampling.w` 控制；smoke 用 `--apv-sky` 生成渐变 sky occlusion fixture 和 64×32 synthetic equirect TGA，`--apv-sky-direction` 打开方向求值；只影响 deferred/forward per-pixel。
- cross-brick/level blend：GPU root indirection 改用 cell 全局 finest-brick 坐标（`cellCoord * 3^S + local`），避免多 cell 采样误读 cell0。per-pixel 在包含点的 brick 最近面附近检测相邻 root brick；仅当 `level/slot` 不同时，按当前 brick 的 probe spacing 用 `1 - smoothstep(0, spacing, distance)` 采样并混合相邻 brick 的 irradiance，结果与当前 irradiance 归一化；同 level/同 slot 边界跳过。`PipelineSettings::probeVolumeBrickBlend` 默认 true，经 `volumeParams.w` 下发；per-instance CPU 采样不变。smoke 新增 `--apv-brick-blend`（53 bricks/3392 probes 混合 level fixture）、`--apv-no-brick-blend` 和 `--apv-multi-cell`（2 cells/128 probes）。
- APV debug view：新增 `debug_apv.fs` 全屏 pass（`PassId::DebugAPV`），在 presentation 阶段用 depth 重建 world position，绑定 APV pool aux 与 root index buffer；三种模式分别显示 brick subdivision level（按 level 调色 + brick 起始坐标 checker）、probe validity（绿/黄/红）和 sky occlusion（L0 visibility × L1 gradient 调色）。`DebugDisplayMode` 新增 `ApvBrickLevel/ApvProbeValidity/ApvSkyOcclusion` 并出现在 DebugUI 列表中；smoke 用 `--apv-debug=level|validity|sky`，要求 `--probe=apv --apv-per-pixel`。
- `--apv-streaming` 依次请求 cell0/1/2，卸载 cell0 后重载以复用 free slot，再卸载 cell1/2 触发 defrag，最后卸载全部触发 pool 释放并重载 cell0；D3D11/Vulkan 均得到 `revision=10 loads=5 unloads=4 loadedCells=1 stage=10 residentBricks=1 slots=1 reuses=2 defrags=3`、`resource-live live=0 leaked=0`，最终截图与非流式 per-pixel **0 diff**。

后续项：完整动态 allocator/碎片策略；性能压力入口与 1M/4096 brick 基准已补，probe occlusion 与预算门禁已完成；L2 已覆盖 per-instance/deferred/forward（APV property texture 与非 APV property texture 路径一致）；normal/view bias、sky shading direction 与跨 brick/level blend 已覆盖 deferred/forward per-pixel（per-instance 仍在实体原点采样，sky direction 当前是 L1 方向近似而非 HDRP bake-time direction table）；APV debug view 走独立 fullscreen pass，显示 brick level/probe validity/sky occlusion。

### 5.3 Fallback 链

```text
APV cell 已加载且采样有效
  → APV
APV volume 存在但 cell 未加载/全部 invalid
  → 如果 group 指定 fallbackVolume：LPPV
  → 否则 ambient SH / 全局 sky
没有 APV volume
  → 现有 LPPV/ambient 路径
```

fallback 必须可观测：`ApvUpdateStats` 记录 `sampled / fallbacks / invalidProbes / volumeFallbacks / ambientFallbacks / cellFallbacks / cellsLoaded / skipped / moved / skyUpdates / patched`；`ApvCellStreamerStats` 记录 loaded/loading/failed cells、queued/active loads、cellLoads/cellUnloads 与 loadedProbes。

### 5.4 Streaming 与动态更新

- `.apv` 的 cell table 支持按 cell 偏移加载；Phase E 的 `loadApvVolumeInfo` 只缓存 header/cell/brick 元数据，`loadApvVolumeCell` 按 `probeStart = brickStart * 64` seek 到 SH/validity/sky/support 的 cell slice，不解析其他 cell 的 probe 数据。
- `ApvCellStreamer` 以 volume + cell 为 key：
  - `requestCell/releaseCell` 引用计数；`poll` 在 worker 完成后只把 payload 移入主线程缓存；
  - `setCamera(volume, camera, maxCells)` 按 camera 到 cell AABB 的平方距离选最近 N 个，距离越近 priority 越高；`clearCamera` 释放相机租约；
  - cell 未加载或加载失败时 `ApvUpdateStats.cellFallbacks` 计数并走 `fallbackVolume`/`ambientSH`；
  - `ApvProbeTag` 缓存 `lastCellIndex/lastCellRevision`；cell 卸载/重载 revision 改变后，即使实体静止也会重采样；
  - 卸载时 `payload` 被销毁，只保留 header/cell/brick 元数据和 cell 状态。
- 动态实体只更新 move 超过 epsilon 的实体；天空变化只更新 `sky=occlusion` 的实体。
- per-pixel 的 streaming 只按 resident cell bricks 分配 GPU slots，支持 free-list 复用、低利用率紧凑重建/空 resident 释放；Phase E 的 CPU cache 仍是 miss/fallback 判定来源。

## 6. 代码落点

| 模块 | 文件 | 工作 |
|---|---|---|
| APV 数据/采样 | `src/ecs_lighting/apv.h/.cpp` | 新结构、loader/validator、采样、动态更新 |
| APV 组件 | `src/ecs/components.h` | `ApvProbeTag` |
| Sidecar | `src/ecs_asset/sidecar.h/.cpp` | `apvVolumes` 解析/校验 |
| 导入 | `src/ecs_asset/scene_importer.cpp` | `ProbeUsage::AdaptiveProbeVolume`、导入采样、stats |
| 流式 | `src/ecs_lighting/apv.*`、`src/ecs_asset/scene_streaming.*` | Phase E 的 APV cell cache/refcount/priority 在 `apv.*`（与 cell 文件偏移/采样耦合）；`scene_streaming.*` 继续负责 chunk 级资产流式 |
| 烘焙工具 | `tools/apv_bake.cpp` | `apv_bake` target；scene/sidecar 读取、输出 stats/warning |
| 烘焙几何/placement | `src/ecs_lighting/apv_bake.{h,cpp}`、`src/ecs_asset/apv_bake_input.{h,cpp}` | BVH、静态 group、细分、去重、validity/dilation/offset |
| 烘焙光照 | `src/ecs_lighting/apv_bake.*` | 直接光/间接光/常量天空/材质 albedo+emissive SH、sky occlusion（Phase C/D 已实现） |
| per-pixel gfx | `renderer/src/gfx/texture.h/.cpp`、`resource_manager.*` | Texture3D 创建/更新、fallback 3D texture |
| per-pixel GPU pool | `renderer/src/render/lighting/apv_gpu.h/.cpp`、`render_scene.h`、`ecs_render_scene.*` | brick pool、root indirection、volume DTO、`setApvVolumes` |
| per-pixel shader | `renderer/shaders/lighting/apv.sc`、`deferred_sh_ambient.fs.sc`、`direct_lighting.sc` | APV irradiance、sky occlusion 组合、deferred SH ambient |
| per-pixel uniforms | `renderer/config/uniforms/apv.idl` | pool/indirection/volume 参数 |
| 配置 | `renderer/src/render/pipeline/pipeline_settings.*`、`frame_settings.*`、`renderer/config/pipeline.json` | `supportProbeVolume`、`AdaptiveProbeVolume`、`probeVolumeBrickBlend`、`probeVolumeSkyShadingDirection` |
| 测试 | `tests/ecs_lighting/test_apv.cpp`、`tests/ecs_lighting/test_apv_bake.cpp`、`tests/ecs_lighting/test_apv_light.cpp`、`tools/ecs_render_smoke.cpp`、`tools/ci_regression.ps1` | 单测/smoke/CI |

## 7. 阶段计划

### Phase A：格式与运行时最小闭环

状态：**已完成（2026-12-01）**。

交付：

- `.apv` header/cell/brick/probe/skyOcclusion 结构（`ApvCellDesc` 以 `reserved2` 补齐 32B）；
- `src/ecs_lighting/apv.{h,cpp}`：loader/validator、contentHash、`writeApvVolume` 测试/fixture 工具；
- `sampleApvVolumeSH`、`updateApvProbeEntities`、per-instance 采样；
- sidecar `apvVolumes` 解析、`ProbeUsage::AdaptiveProbeVolume`、导入写入 SH、`ApvProbeTag`；
- 手写 `.apv` fixture + 单测（`tests/ecs_lighting/test_apv.cpp`）；
- smoke `--probe=apv`（1 cell / 1 brick / 64 probe，常数 SH）与 CI D3D11/Vulkan 条目。

验收：

- 坏文件/坏 brick 覆盖/坏 offset/坏 hash 全部报错；
- 常数 SH、线性梯度、brick/cell 边界、invalid fallback、越界采样均覆盖；
- `--probe=apv` D3D11/Vulkan smoke 通过，截图 hash 与 `probe=custom` 基线一致；
- 全量 `ecs_graphics_tests` 278/278 通过；关闭 APV 时现有路径不变。

Phase A/C 完成时只消费 `sky=baked` 的静态 SH；Phase D 已补齐 `sky=occlusion` 的烘焙、加载与运行时组合。

### Phase B：烘焙 placement（2026-12-01 已完成）

交付：

- BVH + 静态几何收集：`src/ecs_lighting/apv_bake.{h,cpp}` 的 `ApvBvh`；`src/ecs_asset/apv_bake_input.{h,cpp}` 负责 mesh 闭合检测、三角形变换和 sidecar 静态 `instanceGroups` 读取；
- 自适应细分（3×3×3、level S→0、budget）：brick AABB 按 `probeSpacing(level) + dilationDistance` 膨胀查询 BVH，按 `level desc, z, y, x` 稳定输出；
- probe 去重、validity、dilation、可选 virtual offset：量化世界位置去重，写回所有 brick slot；无效 probe 在 `dilationDistance` 内按距离加权平均并写 validity=32；`virtualOffsetDistance > 0` 时按 26 方向搜索并写 Support；
- `.apv` 序列化 + `apv_bake` CLI：`tools/apv_bake.cpp`，支持 `--scene/--sidecar/--volume/--force/--validate-only/--constant-sh`，`--jobs` 预留；
- 先写常数 SH，验证结构和采样；光照烘焙留 Phase C。

实现约束：

- Phase B 当时只接受 `sky=baked`；Phase D 已支持 `sky=occlusion`。
- `ApvBakeSettings` 新增 `splitTriangleThreshold`，sidecar `bake` 解析；`virtualOffsetDistance` 默认 0。
- `maxProbes` 预算按当前/剩余 cell 的最小 root 成本预留；root 已超预算时仍写完整 cell 覆盖，并通过 `rootBudgetExceeded` 报 stats 与 CLI warning。
- 静态 mesh 只有边全部成对（闭合）时才做内部点判定；开放平面只按表面距离判 invalid，避免把平面一侧误判为实体内部。

验收（已通过）：

- 平面/方块场景的 brick 层级符合预期；
- brick 无重叠/无空洞（`validateApvVolume` + 自适应覆盖测试）；
- 共享边界 probe 一致（量化位置去重 + 测试遍历）；
- 两次烘焙字节一致（`contentHash` 与文件字节比较）；
- `maxProbes` 截断有 warning/stats；
- APV 相关单测 17 cases 通过；`apv_bake` 手工 scene+sidecar 烘焙与 `--validate-only` 通过。

### Phase C：光照烘焙（2026-12-01 已完成）

交付：

- 直接光 NEE：directional/point/spot 使用与渲染器一致的 range/spot attenuation；area 使用 8 点面积采样近似；所有光源从 probe 和路径命中点分别做 BVH 遮挡。
- 间接光 path tracing：probe 球面均匀采样，命中 diffuse 三角形后余弦半球继续；支持 1–3 次 surface bounce，固定 bounce，不做 Russian roulette。
- `sky=baked`：常量 `skyColor * skyIntensity` 在 ray miss 时累加；`sky=occlusion` 在 Phase D 中改为静态 SH 不含天空 + SkyOcclusion section。
- 材质：静态 group `baseColorFactor` 作为 diffuse albedo，emissive 作为自发光；v1 不采样贴图/不做 specular。
- SH 投影：`packUnitySHCoefficients` 输出；`shBands=1` 写 L1，`shBands=2` 写 L2；clamped-cosine lobe 用于直接光，路径 radiance 用于天空/间接光。
- CLI：新增 `--samples/--bounces/--sky-color/--sky-intensity`；`--constant-sh` 保留为 Phase B 回归/fixture 快路径。
- CLI 当前从 glTF `KHR_lights_punctual` 读取 directional/point/spot；area 已由 `ApvBakeLighting` API 支持，CLI 尚未解析 sidecar/scene loader 的 area light。
- stats：`lightSamples/pathRays/shadowRays/emissiveHits` 随 CLI 输出。

实现约束：

- 空 BVH 且无光源时使用常量天空快路径，不产生 path ray。
- 方向光 SH 是近似投影：L1 峰值约 `0.75L`，L2 约 `1.06L` 且背向有 ringing；验收使用容差，不把 SH 当作精确 clamped-cosine。
- 环境贴图、Russian roulette 暂不实现；间接光固定采样数/bounce 数保证确定性。
- bake-time denoise 已在 Phase G 实现：对有效 unique probes 按 26 邻域/距离加权平滑 SH 与 sky occlusion，常数场保持不变；`denoiseIterations=0` 默认关闭，`denoiseDistance=0` 时按 `3 * minDistanceBetweenProbes` 自动取邻域半径，`denoiseStrength` 限制在 `[0,1]`。
- CPU 烘焙目前单线程，`--jobs` 仍预留。

验收（已通过）：

- 空场景 + 常量天空在任意法线返回 `skyColor`；
- 方向光 L1/L2 投影在容差内，背向接近 0；
- 点光 + 自发光地面无 NaN，BVH shadow ray 有统计；
- 同一输入两次烘焙 `probes/validity/contentHash` 一致；
- APV 相关单测 **24 cases / 4,916 assertions** 通过；未重跑全量 smoke；
- 手工 scene+sidecar 以 `--samples 8 --bounces 1 --sky-color 0.2,0.4,0.6` 烘焙，输出 `lightSamples=15448 pathRays=15448`、`hash=d886f26458cebd7a`，`--validate-only` 通过。

### Phase D：per-instance + sky occlusion + 动态实体（2026-12-01 已完成）

交付：

- `bakeApvVolume` 支持 `sky=occlusion`：对每个唯一 valid probe 用 `skyOcclusionSamples`（默认 2048）条 BVH visibility ray，写 `(DC, x, y, z)`；static SH 排除天空，只含直接光/间接光/emissive；dilation 同步传播 occlusion；
- `combineApvSkyOcclusion` 与 `sampleApvVolumeSHWithSky`：常量天空精确组合，非恒定 sky SH 用固定方向采样重投影；`sampleApvVolumeSH` 保持静态语义；
- `updateApvProbeEntities(registry, volumes, ApvRuntimeSettings, ApvUpdateStats*, error)`：`ApvSkyLighting.revision` 驱动 sky=occlusion 实体更新，`moveEpsilon` 跳过静止实体，只 patch 变化 SH；
- `ApvProbeTag` 缓存最后位置/天空 revision；fallback 顺序 APV → `fallbackVolume` LPPV → `ambientSH`；
- `ApvUpdateStats` 输出 `entities/sampled/skipped/moved/skyUpdates/patched/fallbacks/volumeFallbacks/ambientFallbacks/invalidProbes`；
- `apv_bake` 输出 `skyOcclusionRays/skyOcclusionProbes`；旧 `updateApvProbeEntities(..., error)` 包装保持兼容。

验收（已通过）：

- 空 BVH + 常量天空下 baked 与 occlusion 组合在任意法线一致；地面遮挡产生 `DC≈0.5`、向上 L1 分量，static SH 不含天空；
- 天空 revision/颜色变化后 `*APV*` 实体重采样并 patch，无需重烘焙；
- 静止实体 `skipped`、移动实体 `moved/patched` 计数正确；LPPV 与 ambient fallback 均覆盖；
- APV 相关子集（`--test-case="*APV*"`）**31 cases / 15,169 assertions** 通过；未重跑全量 smoke；
- 手工 `apv_bake --scene ... --sidecar ... --samples 8 --bounces 1 --sky-color 0.2,0.4,0.6 --force`（`sky=occlusion`）输出 `skyOcclusionRays=3954688 skyOcclusionProbes=1931`、`hash=26cc8d5560b3266b`，`--validate-only` 通过；同场景 `sky=baked` 仍为 `hash=d886f26458cebd7a`。
- 关闭 APV 的渲染路径未改，预期 0 diff；未跑截图 smoke。

### Phase E：cell streaming（2026-12-01 已完成）

交付：

- `loadApvVolumeInfo`：只读 header/cell table/brick table，校验 section/hash/topology；`loadApvVolumeCell` 按 cell 的 probe slice 从文件偏移读取 SH/validity/sky/support，一次只构造一个 cell 的 `ApvVolume`；
- `ApvCellStreamer`：volume + cell 状态机（NotLoaded/Loading/Loaded/Failed）、`PriorityTaskPool` 异步加载、引用计数、失败/取消清理；`requestCell/releaseCell/setCellPriority/poll`；
- `setCamera`/`clearCamera`：按 camera 到 cell AABB 距离排序，最近的 `maxCells` 个 cell 获得相机引用和更高 priority；
- `ApvCellStreamer::sampleSH` 在已加载 cell slice 上采样；cell 未加载返回 `MissingCell`；
- streaming 版 `updateApvProbeEntities(registry, streamer, settings, stats, error)`：`ApvProbeTag` 缓存 `lastCellIndex/lastCellRevision`，cell 加载/卸载 revision 变化触发重采样；`ApvUpdateStats.cellFallbacks/cellsLoaded` 可观测；
- 卸载只销毁 cell payload，保留 header/cell/brick 元数据；加载后自动恢复。

验收（已通过）：

- `loadApvVolumeInfo/loadApvVolumeCell` 覆盖 cell 偏移、sky occlusion/support slice、坏 cell index；
- streamer 覆盖异步加载、重复 request/release 引用计数、unload 后 sample 返回 `MissingCell`、重载恢复、8 轮 cell 切换后 `loadedCells/loadedProbes` 归零；
- streaming update 覆盖未加载 cell → ambient fallback、加载后 SH 恢复、卸载再次 fallback、重载再次恢复；相机优先级测试覆盖最近 cell 选择与 `cellLoads/cellUnloads`；
- APV 相关子集（`--test-case="*APV*"`）**36 cases / 15,359 assertions** 通过；未重跑全量 smoke；
- CPU cell cache 通过 `setApvStreamingVolumes` 映射到 resident-only GPU slots；`--apv-streaming` smoke 覆盖 3-cell 连续加载、卸载后槽位复用、低利用率 defrag、空 resident 释放/重载与 `resource-live live=0 leaked=0`；
- 1M 实例/多 cell 压力基准未跑，仅做 8 轮 load/unload 生命周期测试。

### Phase F：per-pixel GPU 后端（核心、GPU cell residency 与 slot 复用/defrag 已完成，2026-12-02）

已交付：

- `gfx::Texture3D`（`TextureDesc.depth/is3D`、`Texture::update3D`、`ResourceManager::updateTexture3D`）；
- `render::ApvGpu` brick pool/root indirection/CPU→GPU 上传；volume 参数进 `ApvUniforms`，root 表进 `Buffer<uint>`；
- `apv.sc` per-pixel L1 irradiance、validity 权重、sky occlusion 组合；
- 接入 `Deferred SH Ambient`；`FrameSettingsField::AdaptiveProbeVolume` gate；
- `ApvCellStreamer::volumeInfo/volumeName/loadedCellPayload` 与 `EcsRenderSceneBridge::setApvStreamingVolumes`；`ApvGpuVolume::cellResident` 表达 cell 驻留；
- `ApvGpu` 同 layout 时复用 pool，按 resident cell 增量上传 3D texture 与 root entry，卸载清零 root，重载恢复；
- GPU 预算门禁：`ApvGpuBudget` 默认 maxVolumes=8、maxBricks=8192、maxRootEntries=4M、maxPoolBytes=256 MiB；`PipelineSettings::probeVolumeMaxBricks/probeVolumeMaxPoolBytes` 下发，`ApvGpu::setBudget` 变更时强制重建；超预算返回明确错误并释放 pool，`FrameDiagnostics` 输出实际/预算字节、brick budget、occlusion 与 `apvUpdateMs`。bake 侧 `maxProbes` 已作为 probe 预算，CLI `--max-probes` 可覆盖。`--apv-max-pool-bytes=1` smoke 验证拒绝路径。
- ApvGpu pool 只按 resident bricks 分配 slots；卸载释放 free slot，重载复用；resident 超出容量或利用率 ≤25% 时按 resident 数紧凑重建，空 resident 释放 pool；`ApvGpuStats`/`FrameDiagnostics` 增加 `residentBricks/slotCapacity/slotReuses/slotDefrags`；
- `EcsRenderSceneBridge::setApvVolumes` 与 smoke `--probe=apv --apv-per-pixel --deferred`；无数据/常量 APV 回退 0 diff，D3D11/Vulkan 截图 0 diff；
- forward APV：`ApvGpu::updateForwardBuffer` root+probe data buffer、`apv_buffer.sc` 4³ probe 8-corner trilinear、`--apv-forward` smoke；D3D11/Vulkan 常量 APV 0 diff，梯度 APV forward 相对 deferred 442 px / max1 / mean0.002645、相对 per-instance 1506 px / max1 / mean0.010527，`apvForwardDraws=1`；
- smoke `--apv-streaming` 使用 3-cell `.apv` 文件，异步加载 cell0/1/2 → 卸载/重载 cell0 → 卸载 cell1/2 触发 defrag → 释放全部并重载 cell0。

验收/边界：

- 常数 APV：per-instance vs per-pixel D3D11/Vulkan **0 diff**；梯度 APV smoke 有像素差异（当前 fixture 物体很小，差异有限）；无 APV/关闭 FrameSettings 回退 0 diff；
- `--apv-streaming`：3-cell 流式最终与非流式 per-pixel **0 diff**；D3D11/Vulkan 均 `revision=10 loads=5 unloads=4 loadedCells=1 stage=10 residentBricks=1 slots=1 reuses=2 defrags=3`、`resource-live live=0 leaked=0`；中途 resident=0 时 pool 释放，重载恢复 `resident=1`；
- Forward APV 当前覆盖 base 与 normal-map material variant/property texture 的 opaque lit 对象，采样为 **4³ probe 8-corner trilinear**；mask map、alpha clip、double-sided 通过 `u_object_lightLayerMask.z` runtime flags（normal bit=2、double-sided bit=1）覆盖，property texture 的 APV 与非 APV 路径都支持 runtime normal/mask/double-sided/alpha；lightmap、unlit、transparent 回退 per-instance。contact shadow 已在 APV forward 变体接线，PCSS/point raw sampler 仍关闭；当前 APV smoke fixture 的 contact on/off 仍为 0 diff（fixture 没有产生非零 contact mask），仅证明资源/define 管线可运行；L2 已接入 per-instance/deferred/forward；normal/view bias 已接入 deferred/forward per-pixel（HDRP 默认值与可选 min-distance scale），sky shading direction 与跨 brick/level blend 已接入 deferred/forward per-pixel（前者从 sky occlusion L1 派生方向，后者只在相邻 brick level 不同的最近面混合），per-instance 仍在实体原点采样；GPU allocator 已补 `maxBricks`/`maxPoolBytes` 预算拒绝与诊断，完整动态 allocator/碎片策略仍待做；
- Forward APV 验证：D3D11/Vulkan 常量 APV **0 diff**、D3D11/Vulkan forward 梯度 **0 diff**；梯度 forward 相对 deferred 442 px / max1 / mean0.002645，相对 per-instance 1506 px / max1 / mean0.010527；`apvForwardDraws=1`；`--apv-forward --apv-streaming` 最终与非流式 **0 diff**，`resource-live live=0 leaked=0`；D3D11/Vulkan 下 mask/alpha/double-sided/mask+alpha/mask+double 及 property texture 的 base/normal/mask/alpha/double 组合 APV vs per-instance 均 **0 diff**；新增 smoke `--contact-shadows` 仅用于打开 contact 路径；
- Forward APV normal-map：D3D11/Vulkan normal-map gradient **0 diff**，normal-map APV 相对 base APV 均 **2990 px / max3 / mean0.103495**，相对 per-instance **2990 px / max3 / mean0.109589**；`forwardDraws=1`；normal-map 常量 APV D3D11/Vulkan **0 diff**，normal-map streaming 最终与非流式 **0 diff**；
- Phase G L2：D3D11/Vulkan `--apv-l2` 常数 per-instance vs forward/deferred per-pixel **0 diff**；L2 property texture/alpha 与 normal-map 路径通过；L2 streaming 最终与非流式 **0 diff**；梯度 fixture L1/L2 有像素差异（D3D/VK 均 1834 px / max1 / mean0.013131 forward，deferred 2125 px / max1 / mean0.015249）；L2 normal-map instance/pixel 仅 763 px / max1 精度差异；`apv_gpu ... bytes=9216`、`resource-live live=0 leaked=0`；
- Phase G normal/view bias：D3D11/Vulkan 梯度 forward default bias vs zero **597 px / max1 / mean0.010365**；default vs strong(1,1) **2990 px / max2 / mean0.059392**；strong D3D11/Vulkan **0 diff**；normal-map strong 与 property+alpha L2 strong 双后端 **0 diff**；常数 L2 per-instance/forward/deferred 仍 **0 diff**；`--apv-bias-scale` 与按 fixture minDistance=0.5 手算值输出 **0 diff**；`resource-live live=0 leaked=0`；
- Phase G sky shading direction：D3D11/Vulkan 梯度 forward off/on **2175 px / max1 / mean0.037760**，deferred **2279 px / max1 / mean0.039566**；direction on 与 off 均双后端 **0 diff**，`resource-live live=0 leaked=0`；fixture 使用 synthetic 64×32 equirect TGA（intensity=4）和渐变 sky occlusion；per-instance CPU 未启用该路径；
- Phase G cross-brick/level blend：D3D11 forward blend on/off **735 px / max5 / mean5.778**，deferred **730 px / max5 / mean5.596**；blend on 与 off 均分别通过 D3D11/Vulkan **0 diff**；multi-cell（2 cells/2 bricks/128 probes）D3D11/Vulkan per-pixel **0 diff**；`resource-live live=0 leaked=0`。`forward_apv` 16 个输出约 1666s，`deferred_sh_ambient` 2 个输出约 10s；只跑 APV 定向 smoke，未跑全量。
- Phase G APV debug view（320×180，5 帧）：`--apv-debug=level/validity/sky` 在 D3D11 均输出 **2990** 个非黑 APV 像素，`apv_debug view=0/1/2`；level 模式 D3D11/Vulkan **0 diff**；validity/sky 的 D3D11 输出分别覆盖 2990 个 APV 像素；`resource-live live=0 leaked=0`。新增 `debug_apv` shader 2 个输出，manifest **878/878**，`build.zip` **882 entries**；hobi render lane **118/120** 通过，2 个失败为既有 `hbn.render.planar_volume_*` golden 缺失（非 APV）。
- Phase G bake-time denoise：常数 APV 场在 2 次迭代/强度 0.75 下保持原值（误差 <1e-5）；点光+cube 场景 `denoisedProbes>0`、`denoiseSamples>0` 且邻域 probe 亮度 variation 下降；sidecar 解析 `denoiseIterations/denoiseDistance/denoiseStrength`；APV 单测 **39 cases / 17,433 assertions** 通过。默认 `denoiseIterations=0`，未改变既有 bake 输出。
- Phase G probe occlusion 4 灯（320×180，5 帧）：D3D11 forward `--apv-occlusion` on/off **2990 px / max16 / mean0.726736**，deferred **2990 px / max16 / mean0.744039**；D3D11/Vulkan on 截图 **0 diff**，property path D3D11/Vulkan **0 diff**，均 `resource-live live=0 leaked=0`。bake/format/sidecar 单测覆盖 4 channel swizzle、rainbow wall shadow、unorm8 round-trip；`--apv-max-pool-bytes=1` 验证超预算输出 `APV GPU pool exceeds the byte budget` 且 `apv_gpu active=0`。
- 默认预算 8 volumes/8192 bricks/256 MiB pool（可经 PipelineSettings 调整）。性能压力入口 `--apv-stress=N` 生成 N 个 resident cell（每 cell 1 brick）并报告 `apv_stress_result`；`--apv-stress-cycle` 每帧在 100%/50%/100%/25% resident 之间切换，验证 free slot 复用与 grow/shrink defrag。1920×1080 D3D11 deferred：4,096 bricks 首次上传 `updateMs≈183–197`、pool `64x64x64`/4096 slots/20,971,520 bytes；cycle 最终 `reuses=2048 defrags=2 updateMs≈162–174`，缩容到 1,024 resident 时 pool `44x44x36`/1089 slots/5,575,680 bytes，再增长恢复。`--ecs-bench --static=1000000 --visible=100000 --apv-stress=4096`（1920×1080 D3D11 deferred，8 帧）稳态 `steady_frame_ms=20.200`、`fps=49.5`、`draw=335`、`gpu_frame_ms=28.818`、APV `updateMs=186.828`、`resource-live live=0 leaked=0`；1M 实例 + 默认单 brick APV 的稳态为 `12.813 ms / 78.0 fps`、APV `0.153 ms`。以上是初始化/流式更新与组合压力记录，不作为 60fps 门禁。
- 回归：本轮只跑相关测试，未跑全量 smoke：APV 子集 **43 cases / 40,942 assertions**；`hbg_tests` 的 `PipelineSettings APV*` **1/23** 与 `ApvGpu rejects invalid budgets` **1/4**；`gbuffer_lightmap` 4 个变体 2.8s，`forward_apv` 16 个变体（7 编译/9 缓存）1158.8s；manifest **878/878**，`build.zip` **882 entries / 0 empty**。D3D forward APV DXBC 编译受本机 shaderc/fxc 慢速影响：上轮 16 个输出 jobs=8 约 1666 秒，本轮约 1159 秒；deferred 2 个输出约 10 秒。

### Phase G：质量与扩展

- L2（`shBands=2`）——已完成：per-instance/deferred/forward GPU、property texture/alpha、streaming；
- normal/view bias——已完成（HDRP `ProbeVolume.hlsl` 语义，deferred/forward per-pixel；`u_apv_sampling`；默认 0.05/0.1，可选按 min probe distance 缩放）；
- sky shading direction——已完成（deferred/forward per-pixel；occlusion 按 N，sky SH 按插值后 sky occlusion L1 方向求值；`u_apv_sampling.w`；当前为 L1 近似）；
- probe occlusion 4 灯——已完成（bake 逐 probe 4 channel visibility；`.apv` 可选 section；forward/deferred per-pixel；`--probe-occlusion`/`--apv-occlusion`）；
- cross-level/邻接 brick 边界 blend——已完成（最近面单邻居混合）；
- denoise——已完成（bake-time，有效 unique probe 的距离加权 SH/sky occlusion 平滑；默认关闭；`--denoise-iterations/--denoise-distance/--denoise-strength`）；
- debug view——已完成：APV brick level / probe validity / sky occlusion 三个全屏模式；
- 预算与压力策略——已完成：bake `maxProbes`/`--max-probes`；GPU `probeVolumeMaxBricks`/`probeVolumeMaxPoolBytes`、`ApvGpuBudget`、超预算拒绝与 `FrameDiagnostics` 字节/砖数/更新耗时；`--apv-stress=N`/`--apv-stress-cycle` 覆盖 4,096 brick 初始上传、free slot 复用、grow/shrink defrag、1M 实例组合压力。完整动态 allocator/碎片策略仍待做。

## 8. 测试与验收

### 8.1 单元测试

- `loadApvVolume`：magic/version/header/offset/section 越界；
- `validateApvVolume`：cellCounts、probeCount、brick 覆盖/重叠/level、SH finite、hash；
- `sampleApvVolumeSH`：常数、线性梯度、brick 边界、cell 边界、invalid fallback、越界；
- `updateApvProbeEntities`：移动/静止/天空变化 patch 计数；Phase D 已覆盖 `moveEpsilon`/sky revision/ambient+LPPV fallback；
- `apv_bake`：细分、去重、determinism、dilation、virtual offset（Phase B）、sky occlusion/static SH 分离与 baked 对照（Phase D）、denoise 常数保持/统计与几何邻域平滑、probe occlusion 4 灯 swizzle/墙面遮挡/序列化（Phase G）。

### 8.2 渲染/smoke

- `--probe=apv` 使用 fixture APV，D3D11/Vulkan 截图；
- APV 数据与 LPPV 数据等价的场景：截图 hash/PSNR 对齐；
- per-instance vs per-pixel：大物体内部差异可见；per-pixel 关闭时 0 diff；
- sky occlusion：天空旋转/强度变化前后，APV 实体更新、静态物体不变；
- streaming：cell 卸载/重载、fallback、`loadedCells/loadedProbes` 归零；`--apv-streaming` 已覆盖 GPU resident=0/1 与 `resource-live live=0 leaked=0`；
- stress：`--apv-stress=N` 覆盖 4,096 brick 首次上传；`--apv-stress-cycle` 覆盖 free slot 复用和 grow/shrink defrag；`--ecs-bench --static=1000000 --visible=100000 --apv-stress=4096` 已记录组合压力；
- 1M 实例导入/更新耗时、内存。

### 8.3 CI

- 新增 `apv-*` smoke/截图测试；
- 保持现有 M12 基线在 APV 关闭时 0 diff；
- 记录 D3D11/Vulkan 差异和性能；
- 全量 Vulkan 需要先稳定既有 device lost 问题（见 `docs/12-testing-benchmarks.md`）。

## 9. 风险与开放问题

### 9.1 风险

| 风险 | 影响 | 缓解 |
|---|---|---|
| C04 文档同步 | APV 状态可能仍被误标 blocked | 已记录 D120 并更新 `docs/16`、`README`、`docs/00`、`docs/09`、`renderer/docs/m12`；后续实现变更需同步 |
| per-pixel 需要 Texture3D | gfx 层当前不支持 | Phase F 已补 Texture3D；当前用 2 张 packed 3D texture（SH 3 段/aux 2 段），L2 额外按需一张 4 段 3D texture |
| per-pixel shader/perf | 1080p 60fps 风险 | 先 per-instance；per-pixel 单独性能门禁 |
| sky occlusion 组合是近似 | 与 Unity 有差异 | Phase D 已用 L0/L1 moments；常量天空精确，非恒定 sky SH 用固定方向采样投影；用 baked 对照 |
| sky shading direction 是 L1 近似 | 与 HDRP bake-time direction index 有差异 | 当前从插值后 SkyOcclusion `(x,y,z)` 归一化，零长度回退法线；先只覆盖 per-pixel，后续可补 bake-time direction section 与 CPU 路径 |
| `.apv` 数据量大 | 大场景内存/IO | L1 默认、half/压缩、Phase E CPU cell streaming 与 Phase F resident-only GPU residency/slot 复用已接；unique probe table/GPU 预算后续 |
| CPU per-instance 采样 | 1M 动态实体开销 | 只更新移动实体；空间索引；批处理 |
| 大物体无梯度 | per-instance 质量限制 | 静态用 lightmap；动态拆实例；per-pixel opt-in |
| 烘焙耗时 | 迭代慢 | BVH、线程池、样本/预算可配、增量/缓存 |
| Unity 兼容性 | 不能直接吃 Unity APV | 明确非目标；后续可写 converter |

### 9.2 开放问题

1. 默认 `shBands`：L1（推荐 v1）还是 L2？
2. `sampling` 按 volume 还是按 group？建议 v1 按 volume，后续可 per-group。
3. 是否在 Phase B 就做 virtual offset，还是先 invalid+dilation？
4. sky occlusion 先 scalar 还是直接 L0/L1？Phase D 已直接实现 L0/L1 moments；后续可再补 sky 旋转的更高阶拟合。
5. per-pixel 用 Texture3D 还是 structured buffer？Phase F deferred 用 2 张 packed Texture3D（L2 另有按需 4 段 texture）+ `Buffer<uint>` root；forward 用 `Buffer<float>` root+probe data，并按 4³ probe 网格做 8-corner trilinear。
6. `.apv` 是否支持 inline JSON（小场景/单测）还是只支持二进制？建议二进制 + 测试工具生成。
7. 是否把 APV cell 作为 chunk-owned 资产？建议 Phase E 先全局 volume，Phase F/后续再 chunk-owned。
8. probe occlusion 已落 bake-time 四 channel 与 forward/deferred per-pixel；最大 4 灯由 shadow mask channel 约束；denoise 已落 bake-time，运行时 denoise/时间滤波仍待评估。

## 10. 文档/决策同步状态

已完成：

- `docs/14-risks-decisions.md`：已记录 D120（D119 已被 lightmap changed set 使用）：
  “APV 采用项目自有 `.apv` 格式与自有烘焙器；Unity APV/Lightmap/Volume 资产导入仍冻结；运行时支持 per-instance/per-pixel 与 baked/occlusion 两种模式。”
- `docs/16-t2-backlog.md` T2-02：已从 `blocked` 改为 `in-progress`，链接本文档；关闭条件改为格式、烘焙、per-instance、sky occlusion、per-pixel、streaming 分项；Phase E 回填后 streaming 分项关闭，剩 Phase F/G。
- `README.md` docs 表：已加入 `docs/17-apv-plan.md`，并更新 APV 状态说明。
- `docs/00-scope.md`、`docs/09-occlusion-picking-lightmaps-probes.md`：已从“APV 仍冻结”改为“项目自有 APV 规划；Unity 资产导入仍冻结”。
- `renderer/docs/m12-checklist.md` C04/M13：已注明 Unity 资产导入冻结；APV 自有实现见本文档。
- `docs/12-testing-benchmarks.md`：已补 Phase A 单测/smoke、Phase B placement/CLI 与 Phase C 光照单测/CLI；后续阶段补性能/内存基线。
- 实现落点：`src/ecs_lighting/apv.{h,cpp}`、`src/ecs_lighting/apv_bake.{h,cpp}`、`src/ecs_asset/apv_bake_input.{h,cpp}`、`src/ecs_asset/sidecar.*`、`src/ecs_asset/scene_importer.*`、`src/ecs/components.h`、`tests/ecs_lighting/test_apv.cpp`、`tests/ecs_lighting/test_apv_bake.cpp`、`tests/ecs_lighting/test_apv_light.cpp`、`tools/apv_bake.cpp`、`tools/ecs_render_smoke.cpp`、`tools/ci_regression.ps1`。

待后续阶段补：

- 各阶段完成后回填 `docs/16-t2-backlog.md` T2-02 关闭条件和状态。

## 11. 第一个实现切片

Phase A 已完成，对应第一个切片：

1. `ApvHeader/ApvCellDesc/ApvBrick` + loader/validator + `contentHash`；已完成。
2. `sampleApvVolumeSH` + `packUnitySHCoefficients` 转换；已完成。
3. 手写一个 1 cell/1 brick/64 probe 的 fixture（常数 SH）；已完成。
4. `ProbeUsage::AdaptiveProbeVolume` + sidecar 解析 + 导入写 SH；已完成。
5. 单测 + `--probe=apv` smoke；已完成。

Phase A 把“格式、采样、per-instance SH、fallback”闭环；Phase B 已把 fixture 替换为真实 placement 烘焙输出；Phase C 已把常数 SH 替换为直接光/间接光/常量天空/材质的 SH；Phase D 已补 sky occlusion/动态实体/fallback；Phase E 已补 CPU cell streaming/卸载 fallback；Phase F 已补 deferred per-pixel GPU pool、resident-only GPU cell residency、slot free-list 复用与紧凑重建/defrag，以及基础 forward per-pixel（buffer、4³ probe 8-corner trilinear、base+normal-map 变体、runtime mask/alpha/double-sided；property texture 与非 APV property texture 路径一致）；Phase G 已补 L2 的 per-instance/deferred/forward/property/streaming 路径、normal/view bias 与 sky shading direction（后两者 deferred/forward per-pixel）。
