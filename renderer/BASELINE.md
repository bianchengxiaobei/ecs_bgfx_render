# Renderer Baseline

This directory is a source snapshot of `E:\Learn\hdrp-bgfx` used as the rendering backend for `ecs-graphics`.

## Source

| Item | Value |
|---|---|
| Repository | `https://cnb.cool/tuanjie/com.unity.entities.graphics` (upstream reference), local `E:\Learn\hdrp-bgfx` |
| Commit | `5e74621fb6bbfa5ad56fd1785569a192a85dfad6` |
| Commit date | 2026-11-16 17:59:31 +0800 |
| Commit subject | `feat: complete HDRP-bgfx M8-M11 rendering milestones` |
| Copied at | 2026-11-17 |
| Copy contents | source tree only; `build/`, `.git/`, `.vs/`, root screenshot `m114_raw_d3d.png` excluded |
| Generated shader seed | `shaders/build/` copied (518 shader binaries + `manifest.json`) to make the first build fast; `hbg_shaders` still validates/rebuilds incrementally |

## Working tree state at copy time

The source tree was **dirty** when copied. The snapshot intentionally contains those working-tree changes.

- `git status --porcelain`: 62 entries (55 modified, 7 untracked)
- `git diff --stat`: 55 files changed, 2,003 insertions(+), 258 deletions(-)
- Full status: `baseline/git-status.txt`
- Full diff stat: `baseline/git-diff-stat.txt`
- Full binary-safe patch: `baseline/git-diff.patch`

This is the authoritative renderer baseline for all later regressions. Do not silently update it; record any intentional renderer change in `docs/11-hdrp-bgfx-changes.md`.

## Toolchain

- Windows 10/11 x64
- Visual Studio 2022 (v143), C++20
- CMake 3.24+
- Python 3 (IDL generation / shader build)
- GPU used for baseline: NVIDIA device `0x1f06` (D3D11 and Vulkan both available)

## Baseline validation (original tree)

Commands:

```powershell
ctest --test-dir E:\Learn\hdrp-bgfx\build\vs2022 -C Debug --output-on-failure
E:\Learn\hdrp-bgfx\build\vs2022\Debug\hbg.exe --backend=d3d11 --gfx-test
E:\Learn\hdrp-bgfx\build\vs2022\Debug\hbg.exe --backend=vulkan --gfx-test
```

Results:

- `ctest`: **2/2 passed** (`hbg_tests`, `hbg_idl_check`)
- `hbg_tests`: **232 test cases / 29,317 assertions, all passed**
- D3D11 `--gfx-test`: exit 0; renderer `Direct3D 11`; `draw=2 compute=1 textures=5 triangles=24`
- Vulkan `--gfx-test`: exit 0; renderer `Vulkan`; `draw=2 compute=1 textures=5 triangles=24`
- D3D11 caps: `compute=true imageRW=true indirect=true indirectCount=false`
- Vulkan caps: `compute=true imageRW=true indirect=true indirectCount=true`

> The upstream README at this commit mentions 231 cases / 29,299 assertions; the actual copied working tree reports 232 / 29,317. This snapshot's numbers are the reference.

## Local dependency sources used by `vs2022-local` preset

To avoid re-downloading ~280 MB on this machine, `CMakeUserPresets.json` points at the already-fetched source trees:

```text
E:/Learn/hdrp-bgfx/build/vs2022/_deps/bgfx.cmake-src
E:/Learn/hdrp-bgfx/build/vs2022/_deps/bgfx-src
E:/Learn/hdrp-bgfx/build/vs2022/_deps/bx-src
E:/Learn/hdrp-bgfx/build/vs2022/_deps/bimg-src
E:/Learn/hdrp-bgfx/build/vs2022/_deps/glfw-src
E:/Learn/hdrp-bgfx/build/vs2022/_deps/cgltf-src
E:/Learn/hdrp-bgfx/build/vs2022/_deps/mikktspace-src
E:/Learn/hdrp-bgfx/build/vs2022/_deps/nlohmann_json-src
E:/Learn/hdrp-bgfx/build/vs2022/_deps/doctest-src
```

The `vs2022` preset (without `-local`) uses normal `FetchContent` instead and is the portable path.

## New project build (M0)

Configured with `cmake --preset vs2022-local` (local dependency sources, shader compilation disabled).

Built with `cmake --build --preset vs2022-local-debug`.

Results (2026-11-18):

- Debug `ctest --preset vs2022-local-debug`: **3/3 passed**
  - `hbg_tests`: 232 cases / 29,317 assertions
  - `hbg_idl_check`: pass
  - `ecs_graphics_tests`: 82 cases / 1034 assertions
- RelWithDebInfo `ctest --preset vs2022-local-relwithdebinfo`: **3/3 passed** (same counts)
- `hbg.exe --backend=d3d11 --gfx-test`: exit 0
- `hbg.exe --backend=vulkan --gfx-test`: exit 0
- `hbg.exe --backend=d3d11 --render-test=...BoxTextured.gltf --frames=3`: exit 0
- `hbg.exe --backend=vulkan --render-test=...BoxTextured.gltf --frames=3`: exit 0
- D3D11/Vulkan screenshots: 1280×720, RGB mean `[103.49, 104.49, 121.752]`, **0 pixel diff**
- Shader seed validation: `518 variants, 0 compiled, 518 cached, 0 failed` (`tools/shader_build.py --root renderer`)

> The copied `shaders/build` was recompiled during M0 setup because the generated uniform header is newer than the copied binaries. After the repair run, both `E:\Learn\hdrp-bgfx\shaders\build` and `renderer/shaders/build` contain **518 nonzero binaries** (original tree: 12.6 MB; project seed: 12.2 MB). This is a generated-artifact change, not a renderer source change.

Executables:

```text
build/vs2022/renderer/Debug/hbg.exe
build/vs2022/renderer/tests/Debug/hbg_tests.exe
build/vs2022/tests/Debug/ecs_graphics_tests.exe
```

Shader note: the local preset sets `HBG_BUILD_SHADERS=OFF` and uses the copied `renderer/shaders/build` (529 local binaries; manifest has 552 entries because the seed is missing D3D11 `forward.fs.0..11`/`forward_buffer.fs.0..10`). M3 adds `forward_unlit.fs.0..15` for both backends (32 binaries). DXBC `forward.fs -O 3` takes roughly 8 minutes per variant with the available shaderc; full shader compilation is intentionally not part of the normal C++ build. See `docs/11-hdrp-bgfx-changes.md` §1.1.








