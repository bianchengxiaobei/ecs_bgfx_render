#!/usr/bin/env python3
"""Compile the HBG shader variants and write shaders/manifest.json."""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import threading
import time
from concurrent.futures import Future, ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional, Sequence

_EXECUTOR: Optional[ThreadPoolExecutor] = None
_FUTURES: List[Future[None]] = []
_BUILD_TIMEOUT: Optional[float] = None
_OPTIMIZATION = 3
_PROGRESS_ENABLED = True
_ONLY_FILTER = ""
_WRITE_MANIFEST = True
_PROGRESS_LOCK = threading.Lock()
_PROGRESS = {"scheduled": 0, "completed": 0, "cached": 0, "compiled": 0, "failed": 0, "total": 0}
_FAILURES: List["BuildFailure"] = []


@dataclass
class BuildFailure:
    source: str
    backend: str
    shader_type: str
    output: str
    elapsed: float
    reason: str
    command: str
    stdout: str
    stderr: str


VARIANT_BITS = (
    (0, "HAS_NORMAL_MAP"),
    (1, "HAS_MASK_MAP"),
    (2, "ALPHA_CLIP"),
    (3, "DOUBLE_SIDED"),
)
INSTANCE_PROPERTY_VARIANT_MASKS = tuple(
    mask for mask in range(1 << len(VARIANT_BITS)) if not (mask & (1 << 2))
)
LIGHTMAP_VARIANT_MASKS = INSTANCE_PROPERTY_VARIANT_MASKS[:4]
INSTANCE_PROPERTY_ALPHA_VARIANT_MASKS = tuple(
    mask for mask in range(1 << len(VARIANT_BITS)) if mask & (1 << 2)
)
BACKENDS = {
    "dxbc": ["--platform", "windows", "-p", "s_5_0"],
    "spirv": ["--platform", "linux", "-p", "spirv"],
}


def compile_shader(shaderc: Path, root: Path, bgfx_src: Path, source: Path, output: Path,
                   shader_type: str, backend: str, defines: Sequence[str], force: bool,
                   newest_input: float, varying_def: Optional[Path] = None) -> None:
    if _EXECUTOR is None:
        raise RuntimeError("shader compile executor is not initialized")
    output_display = output.relative_to(root).as_posix()
    if _ONLY_FILTER and _ONLY_FILTER not in output_display:
        return
    output.parent.mkdir(parents=True, exist_ok=True)
    source_display = source.relative_to(root).as_posix()
    newest = max(newest_input, source.stat().st_mtime)
    with _PROGRESS_LOCK:
        _PROGRESS["scheduled"] += 1
    if not force and output.exists() and output.stat().st_size > 0 and output.stat().st_mtime >= newest:
        with _PROGRESS_LOCK:
            _PROGRESS["completed"] += 1
            _PROGRESS["cached"] += 1
        return
    temporary = output.with_name(output.name + ".tmp")
    command: List[str] = [
        str(shaderc),
        "-f", str(source),
        "-o", str(temporary),
        "--type", shader_type,
        "-i", str(root / "shaders"),
        "-i", str(root / "shaders/include"),
        "-i", str(bgfx_src / "src"),
        *BACKENDS[backend],
        "-O", str(2 if "texture" in output_display else _OPTIMIZATION),
        "--Werror",
    ]
    if shader_type != "compute":
        command.extend(["--varyingdef", str(varying_def or (root / "shaders/include/varying.def.sc"))])
    if defines:
        command.extend(["--define", ";".join(defines)])

    def run() -> None:
        started = time.monotonic()
        failure_reason: Optional[str] = None
        stdout = ""
        stderr = ""
        try:
            result = subprocess.run(command, cwd=root, text=True, capture_output=True,
                                    timeout=_BUILD_TIMEOUT)
        except subprocess.TimeoutExpired as error:
            failure_reason = f"timeout after {_BUILD_TIMEOUT:g}s"
            stdout = error.stdout.decode(errors="replace") if isinstance(error.stdout, bytes) else (error.stdout or "")
            stderr = error.stderr.decode(errors="replace") if isinstance(error.stderr, bytes) else (error.stderr or "")
        except OSError as error:
            failure_reason = f"failed to launch shaderc: {error}"
        else:
            if result.returncode != 0:
                failure_reason = f"exit code {result.returncode}"
                stdout = result.stdout
                stderr = result.stderr
        elapsed = time.monotonic() - started
        if failure_reason is None:
            if not temporary.exists() or temporary.stat().st_size == 0:
                failure_reason = "empty output"
            else:
                try:
                    temporary.replace(output)
                except OSError as error:
                    failure_reason = f"failed to replace output: {error}"
        if failure_reason is not None:
            try:
                temporary.unlink(missing_ok=True)
            except OSError:
                pass
            failure = BuildFailure(
                source=source_display,
                backend=backend,
                shader_type=shader_type,
                output=output_display,
                elapsed=elapsed,
                reason=failure_reason,
                command=subprocess.list2cmdline(command),
                stdout=stdout[-4000:],
                stderr=stderr[-4000:],
            )
            with _PROGRESS_LOCK:
                _PROGRESS["failed"] += 1
                _FAILURES.append(failure)
        else:
            with _PROGRESS_LOCK:
                _PROGRESS["compiled"] += 1
        with _PROGRESS_LOCK:
            _PROGRESS["completed"] += 1
            completed = _PROGRESS["completed"]
            total = _PROGRESS["total"]
        if _PROGRESS_ENABLED:
            prefix = f"[{completed}/{total}]" if total > 0 else f"[{completed}]"
            status = "FAILED" if failure_reason is not None else "ok"
            print(f"shader build {prefix} {source_display} ({backend}, {shader_type}) "
                  f"{status} {elapsed:.2f}s", flush=True)

    _FUTURES.append(_EXECUTOR.submit(run))



def variant_defines(mask: int) -> List[str]:
    return [f"{name}=1" for bit, name in VARIANT_BITS if mask & (1 << bit)]


def manifest_paths(node: object) -> List[str]:
    paths: List[str] = []
    if isinstance(node, str):
        paths.append(node)
    elif isinstance(node, dict):
        for value in node.values():
            paths.extend(manifest_paths(value))
    elif isinstance(node, list):
        for value in node:
            paths.extend(manifest_paths(value))
    return paths


def validate_manifest_outputs(root: Path, manifest: Dict[str, object]) -> List[str]:
    missing: List[str] = []
    seen: set[str] = set()
    for relative in manifest_paths(manifest["passes"]):
        if not relative.startswith("build/") or relative in seen:
            continue
        seen.add(relative)
        output = root / "shaders" / relative
        if not output.is_file() or output.stat().st_size == 0:
            missing.append(relative)
    return missing


def clean_stale_outputs(root: Path, manifest: Dict[str, object]) -> List[str]:
    expected = {root / "shaders" / relative for relative in manifest_paths(manifest["passes"])
                if relative.startswith("build/")}
    removed: List[str] = []
    for backend in BACKENDS:
        backend_root = root / "shaders" / "build" / backend
        if not backend_root.is_dir():
            continue
        for output in backend_root.rglob("*.bin"):
            if output not in expected:
                output.unlink()
                removed.append(output.relative_to(root).as_posix())
    return removed


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--shaderc", type=Path)
    parser.add_argument("--bgfx-src", type=Path)
    parser.add_argument("--check", action="store_true",
                        help="validate shaders/manifest.json outputs without compiling")
    parser.add_argument("--force", action="store_true", help="ignore cached outputs")
    parser.add_argument("--jobs", type=int, default=max(1, min(8, os.cpu_count() or 1)))
    parser.add_argument("--optimization", type=int, choices=range(4), default=3,
                        help="shaderc optimization level (default: 3; lower levels are not release builds)")
    parser.add_argument("--timeout", type=float, default=600.0,
                        help="per-variant timeout in seconds; 0 disables (default: 600)")
    parser.add_argument("--no-progress", action="store_true")
    parser.add_argument("--only", default="",
                        help="diagnostic: build only outputs whose path contains this text")
    parser.add_argument("--no-manifest", action="store_true",
                        help="diagnostic: do not write or validate shaders/manifest.json")
    args = parser.parse_args()
    if args.jobs < 1:
        print("--jobs must be at least 1", file=sys.stderr)
        return 1
    if args.timeout < 0:
        print("--timeout must be zero or positive", file=sys.stderr)
        return 1
    if args.only and not args.no_manifest:
        print("--only requires --no-manifest", file=sys.stderr)
        return 1
    if args.optimization < 3:
        print(f"warning: shader build optimization is O{args.optimization}, not release O3", file=sys.stderr)

    root = args.root.resolve()
    if args.check:
        manifest_path = root / "shaders" / "manifest.json"
        if not manifest_path.is_file():
            print(f"shader manifest not found: {manifest_path}", file=sys.stderr)
            return 1
        try:
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as error:
            print(f"failed to read shader manifest: {error}", file=sys.stderr)
            return 1
        passes = manifest.get("passes")
        if not isinstance(passes, dict):
            print("shader manifest has no passes object", file=sys.stderr)
            return 1
        expected: List[str] = []
        for relative in manifest_paths(passes):
            if relative.startswith("build/") and relative not in expected:
                expected.append(relative)
        missing = validate_manifest_outputs(root, manifest)
        print(f"shader manifest: {len(expected)} outputs, {len(missing)} missing")
        for relative in missing:
            print(f"shader manifest missing or empty output: {relative}", file=sys.stderr)
        return 1 if missing else 0

    if args.shaderc is None or args.bgfx_src is None:
        print("--shaderc and --bgfx-src are required unless --check is used", file=sys.stderr)
        return 1
    shaderc = args.shaderc.resolve()
    bgfx_src = args.bgfx_src.resolve()
    if not shaderc.exists():
        print(f"shaderc not found: {shaderc}", file=sys.stderr)
        return 1

    global _BUILD_TIMEOUT, _OPTIMIZATION, _PROGRESS_ENABLED, _ONLY_FILTER, _WRITE_MANIFEST
    _BUILD_TIMEOUT = args.timeout if args.timeout > 0 else None
    _OPTIMIZATION = args.optimization
    _PROGRESS_ENABLED = not args.no_progress
    _ONLY_FILTER = args.only
    _WRITE_MANIFEST = not args.no_manifest
    started_at = time.monotonic()

    manifest: Dict[str, object] = {
        "version": 1,
        "generated_by": "tools/shader_build.py",
        "optimization": args.optimization,
        "passes": {},
    }

    passes = manifest["passes"]
    assert isinstance(passes, dict)

    source_dirs = {
        root / "shaders" / "passes",
        root / "shaders" / "post",
        root / "shaders" / "ui",
    }

    def is_compiled_source(path: Path) -> bool:
        return path.parent in source_dirs and not path.name.endswith(".def.sc")

    shader_inputs = [path for path in (root / "shaders").rglob("*.sc") if not is_compiled_source(path)]
    shader_inputs.extend([
        bgfx_src / "src" / "bgfx_shader.sh",
        bgfx_src / "src" / "bgfx_compute.sh",
    ])
    newest_input = max((path.stat().st_mtime for path in shader_inputs if path.exists()), default=0.0)

    global _EXECUTOR
    _EXECUTOR = ThreadPoolExecutor(max_workers=args.jobs)
    for backend in BACKENDS:
        backend_root = root / "shaders" / "build" / backend
        forward_vertex = backend_root / "forward.vs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward.vs.sc",
                       forward_vertex, "vertex", backend, [], args.force, newest_input)
        forward_instanced_vertex = backend_root / "forward_instanced.vs.bin"
        instanced_varying_def = root / "shaders/include/varying_instanced.def.sc"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_instanced.vs.sc",
                       forward_instanced_vertex, "vertex", backend, [], args.force, newest_input,
                       instanced_varying_def)
        forward_basecolor_instanced_vertex = backend_root / "forward_basecolor_instanced.vs.bin"
        basecolor_instanced_varying_def = root / "shaders/include/varying_basecolor_instanced.def.sc"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_basecolor_instanced.vs.sc",
                       forward_basecolor_instanced_vertex, "vertex", backend, [], args.force,
                       newest_input, basecolor_instanced_varying_def)
        forward_fragments = []
        forward_buffer_fragments = []
        for mask in range(1 << len(VARIANT_BITS)):
            fragment = backend_root / f"forward.fs.{mask}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward.fs.sc",
                           fragment, "fragment", backend, variant_defines(mask) + ["HBG_SHADOW_POINT_SAMPLER=1", "HBG_CONTACT_SHADOW_TEXTURE=1"],
                           args.force, newest_input)
            forward_fragments.append(fragment.relative_to(root / "shaders").as_posix())
            buffer_fragment = backend_root / f"forward_buffer.fs.{mask}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward.fs.sc",
                           buffer_fragment, "fragment", backend,
                           variant_defines(mask) + ["HBG_SHADOW_POINT_SAMPLER=1", "HBG_CONTACT_SHADOW_TEXTURE=1",
                                                    "HBG_LIGHT_LIST_BUFFER=1"],
                           args.force, newest_input)
            forward_buffer_fragments.append(buffer_fragment.relative_to(root / "shaders").as_posix())

        forward_apv_fragment = backend_root / "forward_apv.fs.0.bin"
        forward_apv_buffer_fragment = backend_root / "forward_apv_buffer.fs.0.bin"
        forward_apv_normal_fragment = backend_root / "forward_apv_normal.fs.0.bin"
        forward_apv_normal_buffer_fragment = backend_root / "forward_apv_normal_buffer.fs.0.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_apv.fs.sc",
                       forward_apv_fragment, "fragment", backend,
                       ["HBG_APV_FORWARD=1", "HBG_CONTACT_SHADOW_TEXTURE=1"],
                       args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_apv.fs.sc",
                       forward_apv_buffer_fragment, "fragment", backend,
                       ["HBG_APV_FORWARD=1", "HBG_CONTACT_SHADOW_TEXTURE=1",
                        "HBG_LIGHT_LIST_BUFFER=1"], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_apv.fs.sc",
                       forward_apv_normal_fragment, "fragment", backend,
                       ["HBG_APV_FORWARD=1", "HBG_CONTACT_SHADOW_TEXTURE=1", "HAS_NORMAL_MAP=1"],
                       args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_apv.fs.sc",
                       forward_apv_normal_buffer_fragment, "fragment", backend,
                       ["HBG_APV_FORWARD=1", "HBG_CONTACT_SHADOW_TEXTURE=1", "HAS_NORMAL_MAP=1",
                        "HBG_LIGHT_LIST_BUFFER=1"], args.force, newest_input)
        forward_apv_fragments = [
            forward_apv_fragment.relative_to(root / "shaders").as_posix(),
            forward_apv_normal_fragment.relative_to(root / "shaders").as_posix()
        ]
        forward_apv_buffer_fragments = [
            forward_apv_buffer_fragment.relative_to(root / "shaders").as_posix(),
            forward_apv_normal_buffer_fragment.relative_to(root / "shaders").as_posix()
        ]


        forward_unlit_fragments = []
        for mask in range(1 << len(VARIANT_BITS)):
            fragment = backend_root / f"forward_unlit.fs.{mask}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_unlit.fs.sc",
                           fragment, "fragment", backend, variant_defines(mask), args.force,
                           newest_input)
            forward_unlit_fragments.append(fragment.relative_to(root / "shaders").as_posix())

        basecolor_varying_def = root / "shaders/include/varying_basecolor.def.sc"
        forward_apv_property_fragment = backend_root / "forward_apv_property.fs.bin"
        forward_apv_property_buffer_fragment = backend_root / "forward_apv_property_buffer.fs.bin"
        forward_apv_property_normal_fragment = backend_root / "forward_apv_property_normal.fs.bin"
        forward_apv_property_normal_buffer_fragment = backend_root / "forward_apv_property_normal_buffer.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_apv_property.fs.sc",
                       forward_apv_property_fragment, "fragment", backend,
                       ["HBG_APV_FORWARD=1", "HBG_CONTACT_SHADOW_TEXTURE=1",
                        "HBG_INSTANCE_PROPERTY_TEXTURE=1"],
                       args.force, newest_input, basecolor_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_apv_property.fs.sc",
                       forward_apv_property_buffer_fragment, "fragment", backend,
                       ["HBG_APV_FORWARD=1", "HBG_CONTACT_SHADOW_TEXTURE=1",
                        "HBG_INSTANCE_PROPERTY_TEXTURE=1", "HBG_LIGHT_LIST_BUFFER=1"],
                       args.force, newest_input, basecolor_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_apv_property.fs.sc",
                       forward_apv_property_normal_fragment, "fragment", backend,
                       ["HBG_APV_FORWARD=1", "HBG_CONTACT_SHADOW_TEXTURE=1", "HAS_NORMAL_MAP=1",
                        "HBG_INSTANCE_PROPERTY_TEXTURE=1"],
                       args.force, newest_input, basecolor_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_apv_property.fs.sc",
                       forward_apv_property_normal_buffer_fragment, "fragment", backend,
                       ["HBG_APV_FORWARD=1", "HBG_CONTACT_SHADOW_TEXTURE=1", "HAS_NORMAL_MAP=1",
                        "HBG_INSTANCE_PROPERTY_TEXTURE=1", "HBG_LIGHT_LIST_BUFFER=1"],
                       args.force, newest_input, basecolor_varying_def)
        forward_apv_property_fragments = [
            forward_apv_property_fragment.relative_to(root / "shaders").as_posix(),
            forward_apv_property_normal_fragment.relative_to(root / "shaders").as_posix()
        ]
        forward_apv_property_buffer_fragments = [
            forward_apv_property_buffer_fragment.relative_to(root / "shaders").as_posix(),
            forward_apv_property_normal_buffer_fragment.relative_to(root / "shaders").as_posix()
        ]
        forward_basecolor_fragments = []
        for index, mask in enumerate(INSTANCE_PROPERTY_VARIANT_MASKS):
            fragment = backend_root / f"forward_basecolor.fs.{index}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_basecolor.fs.sc",
                           fragment, "fragment", backend,
                           variant_defines(mask) +
                           ["HBG_SHADOW_POINT_SAMPLER=1", "HBG_CONTACT_SHADOW_TEXTURE=1"],
                           args.force, newest_input, basecolor_varying_def)
            forward_basecolor_fragments.append(fragment.relative_to(root / "shaders").as_posix())
        forward_unlit_basecolor_fragment = backend_root / "forward_unlit_basecolor.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_unlit_basecolor.fs.sc",
                       forward_unlit_basecolor_fragment, "fragment", backend, [], args.force,
                       newest_input, basecolor_varying_def)
        forward_property_alpha_fragments = []
        for index, mask in enumerate(INSTANCE_PROPERTY_ALPHA_VARIANT_MASKS):
            fragment = backend_root / f"forward_basecolor_alpha.fs.{index}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/forward_basecolor_alpha.fs.sc",
                           fragment, "fragment", backend,
                           variant_defines(mask) +
                           ["HBG_SHADOW_POINT_SAMPLER=1", "HBG_CONTACT_SHADOW_TEXTURE=1"],
                           args.force, newest_input, basecolor_varying_def)
            forward_property_alpha_fragments.append(fragment.relative_to(root / "shaders").as_posix())
        forward_unlit_property_alpha_fragment = backend_root / "forward_unlit_basecolor_alpha.fs.bin"
        compile_shader(shaderc, root, bgfx_src,
                       root / "shaders/passes/forward_unlit_basecolor_alpha.fs.sc",
                       forward_unlit_property_alpha_fragment, "fragment", backend, [], args.force,
                       newest_input, basecolor_varying_def)

        forward_property_texture_fragments = []
        forward_property_texture_buffer_fragments = []
        forward_texture_fragment = backend_root / "forward_basecolor_texture.fs.bin"
        compile_shader(shaderc, root, bgfx_src,
                       root / "shaders/passes/forward_basecolor.fs.sc",
                       forward_texture_fragment, "fragment", backend,
                       ["HBG_INSTANCE_PROPERTY_TEXTURE=1", "HBG_SHADOW_POINT_SAMPLER=1",
                        "HBG_CONTACT_SHADOW_TEXTURE=1"],
                       args.force, newest_input, basecolor_varying_def)
        forward_property_texture_fragments.append(
            forward_texture_fragment.relative_to(root / "shaders").as_posix())
        forward_texture_buffer_fragment = backend_root / "forward_buffer_basecolor_texture.fs.bin"
        compile_shader(shaderc, root, bgfx_src,
                       root / "shaders/passes/forward_basecolor.fs.sc",
                       forward_texture_buffer_fragment, "fragment", backend,
                       ["HBG_INSTANCE_PROPERTY_TEXTURE=1", "HBG_SHADOW_POINT_SAMPLER=1",
                        "HBG_CONTACT_SHADOW_TEXTURE=1", "HBG_LIGHT_LIST_BUFFER=1"],
                       args.force, newest_input, basecolor_varying_def)
        forward_property_texture_buffer_fragments.append(
            forward_texture_buffer_fragment.relative_to(root / "shaders").as_posix())
        lightmap_varying_def = root / "shaders/include/varying_lightmap_instanced.def.sc"
        forward_lightmap_vertex = backend_root / "forward_lightmap_instanced.vs.bin"
        forward_lightmap_fragments = []
        forward_lightmap_buffer_fragments = []
        compile_shader(shaderc, root, bgfx_src,
                       root / "shaders/passes/forward_lightmap_instanced.vs.sc",
                       forward_lightmap_vertex, "vertex", backend, [], args.force,
                       newest_input, lightmap_varying_def)
        for index, mask in enumerate(LIGHTMAP_VARIANT_MASKS):
            forward_lightmap_fragment = (
                backend_root / f"forward_lightmap_texture.fs.{index}.bin")
            forward_lightmap_buffer_fragment = (
                backend_root / f"forward_lightmap_texture_buffer.fs.{index}.bin")
            compile_shader(shaderc, root, bgfx_src,
                           root / "shaders/passes/forward_lightmap_instanced.fs.sc",
                           forward_lightmap_fragment, "fragment", backend,
                           variant_defines(mask) + ["HBG_INSTANCE_PROPERTY_TEXTURE=1",
                                                    "HBG_CONTACT_SHADOW_TEXTURE=1"],
                           args.force, newest_input, lightmap_varying_def)
            forward_lightmap_fragments.append(
                forward_lightmap_fragment.relative_to(root / "shaders").as_posix())
            compile_shader(shaderc, root, bgfx_src,
                           root / "shaders/passes/forward_lightmap_instanced.fs.sc",
                           forward_lightmap_buffer_fragment, "fragment", backend,
                           variant_defines(mask) + ["HBG_INSTANCE_PROPERTY_TEXTURE=1",
                                                    "HBG_CONTACT_SHADOW_TEXTURE=1",
                                                    "HBG_LIGHT_LIST_BUFFER=1"],
                           args.force, newest_input, lightmap_varying_def)
            forward_lightmap_buffer_fragments.append(
                forward_lightmap_buffer_fragment.relative_to(root / "shaders").as_posix())
        forward_unlit_property_texture_fragment = backend_root / "forward_unlit_basecolor_texture.fs.bin"
        compile_shader(shaderc, root, bgfx_src,
                       root / "shaders/passes/forward_unlit_basecolor.fs.sc",
                       forward_unlit_property_texture_fragment, "fragment", backend,
                       ["HBG_INSTANCE_PROPERTY_TEXTURE=1"], args.force, newest_input,
                       basecolor_varying_def)
        forward_property_alpha_texture_fragments = []
        forward_property_alpha_texture_buffer_fragments = []
        forward_property_alpha_texture_fragment = (
            backend_root / "forward_basecolor_alpha_texture.fs.bin")
        compile_shader(shaderc, root, bgfx_src,
                       root / "shaders/passes/forward_basecolor_alpha.fs.sc",
                       forward_property_alpha_texture_fragment, "fragment", backend,
                       ["HBG_INSTANCE_PROPERTY_TEXTURE=1", "HBG_SHADOW_POINT_SAMPLER=1",
                        "HBG_CONTACT_SHADOW_TEXTURE=1"],
                       args.force, newest_input, basecolor_varying_def)
        forward_property_alpha_texture_fragments.append(
            forward_property_alpha_texture_fragment.relative_to(root / "shaders").as_posix())
        forward_property_alpha_texture_buffer_fragment = (
            backend_root / "forward_buffer_basecolor_alpha_texture.fs.bin")
        compile_shader(shaderc, root, bgfx_src,
                       root / "shaders/passes/forward_basecolor_alpha.fs.sc",
                       forward_property_alpha_texture_buffer_fragment, "fragment", backend,
                       ["HBG_INSTANCE_PROPERTY_TEXTURE=1", "HBG_SHADOW_POINT_SAMPLER=1",
                        "HBG_CONTACT_SHADOW_TEXTURE=1", "HBG_LIGHT_LIST_BUFFER=1"],
                       args.force, newest_input, basecolor_varying_def)
        forward_property_alpha_texture_buffer_fragments.append(
            forward_property_alpha_texture_buffer_fragment.relative_to(root / "shaders").as_posix())
        forward_unlit_property_alpha_texture_fragment = (
            backend_root / "forward_unlit_basecolor_alpha_texture.fs.bin")
        compile_shader(shaderc, root, bgfx_src,
                       root / "shaders/passes/forward_unlit_basecolor_alpha.fs.sc",
                       forward_unlit_property_alpha_texture_fragment, "fragment", backend,
                       ["HBG_INSTANCE_PROPERTY_TEXTURE=1"], args.force, newest_input,
                       basecolor_varying_def)


        prepass_fragments = []
        for mask in range(1 << len(VARIANT_BITS)):
            fragment = backend_root / f"prepass.fs.{mask}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/prepass.fs.sc",
                           fragment, "fragment", backend, variant_defines(mask), args.force,
                           newest_input)
            prepass_fragments.append(fragment.relative_to(root / "shaders").as_posix())

        prepass_property_fragments = []
        for index, mask in enumerate(INSTANCE_PROPERTY_ALPHA_VARIANT_MASKS):
            fragment = backend_root / f"prepass_property.fs.{index}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/prepass_property.fs.sc",
                           fragment, "fragment", backend, variant_defines(mask), args.force,
                           newest_input, basecolor_instanced_varying_def)
            prepass_property_fragments.append(fragment.relative_to(root / "shaders").as_posix())

        prepass_property_texture_fragments = []
        for index, mask in enumerate(INSTANCE_PROPERTY_ALPHA_VARIANT_MASKS):
            fragment = backend_root / f"prepass_property_texture.fs.{index}.bin"
            compile_shader(shaderc, root, bgfx_src,
                           root / "shaders/passes/prepass_property.fs.sc",
                           fragment, "fragment", backend,
                           variant_defines(mask) + ["HBG_INSTANCE_PROPERTY_TEXTURE=1"],
                           args.force, newest_input, basecolor_instanced_varying_def)
            prepass_property_texture_fragments.append(
                fragment.relative_to(root / "shaders").as_posix())


        gbuffer_fragments = []
        for mask in range(1 << len(VARIANT_BITS)):
            fragment = backend_root / f"gbuffer.fs.{mask}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/gbuffer.fs.sc",
                           fragment, "fragment", backend, variant_defines(mask), args.force,
                           newest_input)
            gbuffer_fragments.append(fragment.relative_to(root / "shaders").as_posix())
        for mask in range(1 << len(VARIANT_BITS)):
            fragment = backend_root / f"gbuffer.fs.{16 + mask}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/gbuffer.fs.sc",
                           fragment, "fragment", backend,
                           variant_defines(mask) + ["HAS_LIGHT_LAYERS=1"], args.force, newest_input)
            gbuffer_fragments.append(fragment.relative_to(root / "shaders").as_posix())

        gbuffer_property_fragments = []
        for index, mask in enumerate(INSTANCE_PROPERTY_VARIANT_MASKS):
            fragment = backend_root / f"gbuffer_property.fs.{index}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/gbuffer_property.fs.sc",
                           fragment, "fragment", backend, variant_defines(mask), args.force,
                           newest_input, basecolor_instanced_varying_def)
            gbuffer_property_fragments.append(fragment.relative_to(root / "shaders").as_posix())
        gbuffer_property_light_layers_fragments = []
        for index, mask in enumerate(INSTANCE_PROPERTY_VARIANT_MASKS):
            fragment = backend_root / f"gbuffer_property_lightlayers.fs.{index}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/gbuffer_property.fs.sc",
                           fragment, "fragment", backend,
                           variant_defines(mask) + ["HAS_LIGHT_LAYERS=1"], args.force,
                           newest_input, basecolor_instanced_varying_def)
            gbuffer_property_light_layers_fragments.append(
                fragment.relative_to(root / "shaders").as_posix())
        gbuffer_property_alpha_fragments = []
        for index, mask in enumerate(INSTANCE_PROPERTY_ALPHA_VARIANT_MASKS):
            fragment = backend_root / f"gbuffer_property_alpha.fs.{index}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/gbuffer_property.fs.sc",
                           fragment, "fragment", backend, variant_defines(mask), args.force,
                           newest_input, basecolor_instanced_varying_def)
            gbuffer_property_alpha_fragments.append(
                fragment.relative_to(root / "shaders").as_posix())
        gbuffer_property_alpha_light_layers_fragments = []
        for index, mask in enumerate(INSTANCE_PROPERTY_ALPHA_VARIANT_MASKS):
            fragment = backend_root / f"gbuffer_property_alpha_lightlayers.fs.{index}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/gbuffer_property.fs.sc",
                           fragment, "fragment", backend,
                           variant_defines(mask) + ["HAS_LIGHT_LAYERS=1"], args.force,
                           newest_input, basecolor_instanced_varying_def)
            gbuffer_property_alpha_light_layers_fragments.append(
                fragment.relative_to(root / "shaders").as_posix())

        gbuffer_property_texture_fragments = []
        for index, mask in enumerate(INSTANCE_PROPERTY_VARIANT_MASKS):
            fragment = backend_root / f"gbuffer_property_texture.fs.{index}.bin"
            compile_shader(shaderc, root, bgfx_src,
                           root / "shaders/passes/gbuffer_property.fs.sc",
                           fragment, "fragment", backend,
                           variant_defines(mask) + ["HBG_INSTANCE_PROPERTY_TEXTURE=1"],
                           args.force, newest_input, basecolor_instanced_varying_def)
            gbuffer_property_texture_fragments.append(
                fragment.relative_to(root / "shaders").as_posix())
        gbuffer_property_texture_light_layers_fragments = []
        for index, mask in enumerate(INSTANCE_PROPERTY_VARIANT_MASKS):
            fragment = backend_root / f"gbuffer_property_lightlayers_texture.fs.{index}.bin"
            compile_shader(shaderc, root, bgfx_src,
                           root / "shaders/passes/gbuffer_property.fs.sc",
                           fragment, "fragment", backend,
                           variant_defines(mask) +
                           ["HBG_INSTANCE_PROPERTY_TEXTURE=1", "HAS_LIGHT_LAYERS=1"],
                           args.force, newest_input, basecolor_instanced_varying_def)
            gbuffer_property_texture_light_layers_fragments.append(
                fragment.relative_to(root / "shaders").as_posix())
        gbuffer_property_alpha_texture_fragments = []
        for index, mask in enumerate(INSTANCE_PROPERTY_ALPHA_VARIANT_MASKS):
            fragment = backend_root / f"gbuffer_property_alpha_texture.fs.{index}.bin"
            compile_shader(shaderc, root, bgfx_src,
                           root / "shaders/passes/gbuffer_property.fs.sc",
                           fragment, "fragment", backend,
                           variant_defines(mask) + ["HBG_INSTANCE_PROPERTY_TEXTURE=1"],
                           args.force, newest_input, basecolor_instanced_varying_def)
            gbuffer_property_alpha_texture_fragments.append(
                fragment.relative_to(root / "shaders").as_posix())
        gbuffer_property_alpha_texture_light_layers_fragments = []
        for index, mask in enumerate(INSTANCE_PROPERTY_ALPHA_VARIANT_MASKS):
            fragment = backend_root / f"gbuffer_property_alpha_lightlayers_texture.fs.{index}.bin"
            compile_shader(shaderc, root, bgfx_src,
                           root / "shaders/passes/gbuffer_property.fs.sc",
                           fragment, "fragment", backend,
                           variant_defines(mask) +
                           ["HBG_INSTANCE_PROPERTY_TEXTURE=1", "HAS_LIGHT_LAYERS=1"],
                           args.force, newest_input, basecolor_instanced_varying_def)
            gbuffer_property_alpha_texture_light_layers_fragments.append(
                fragment.relative_to(root / "shaders").as_posix())


        gbuffer_clear_fragment = backend_root / "gbuffer_clear.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/gbuffer_clear.fs.sc",
                       gbuffer_clear_fragment, "fragment", backend, [], args.force,
                       newest_input)
        gbuffer_lightmap_varying_def = root / "shaders/include/varying_gbuffer_lightmap.def.sc"
        gbuffer_lightmap_instanced_vertex = backend_root / "gbuffer_lightmap_instanced.vs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/gbuffer_lightmap_instanced.vs.sc",
                       gbuffer_lightmap_instanced_vertex, "vertex", backend, [], args.force,
                       newest_input, gbuffer_lightmap_varying_def)
        gbuffer_lightmap_fragment = backend_root / "gbuffer_lightmap.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/gbuffer_lightmap.fs.sc",
                       gbuffer_lightmap_fragment, "fragment", backend,
                       ["HBG_INSTANCE_PROPERTY_TEXTURE=1"], args.force, newest_input,
                       gbuffer_lightmap_varying_def)
        gbuffer_shadow_mask_fragment = backend_root / "gbuffer_shadow_mask.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/gbuffer_shadow_mask.fs.sc",
                       gbuffer_shadow_mask_fragment, "fragment", backend, [], args.force,
                       newest_input)

        gbuffer_decals_fragments = []
        for mask in range(1 << len(VARIANT_BITS)):
            fragment = backend_root / f"gbuffer_decals.fs.{mask}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/gbuffer.fs.sc",
                           fragment, "fragment", backend, variant_defines(mask) + ["HAS_DECALS=1"],
                           args.force, newest_input)
            gbuffer_decals_fragments.append(fragment.relative_to(root / "shaders").as_posix())
        for mask in range(1 << len(VARIANT_BITS)):
            fragment = backend_root / f"gbuffer_decals.fs.{16 + mask}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/gbuffer.fs.sc",
                           fragment, "fragment", backend,
                           variant_defines(mask) + ["HAS_DECALS=1", "HAS_LIGHT_LAYERS=1"],
                           args.force, newest_input)
            gbuffer_decals_fragments.append(fragment.relative_to(root / "shaders").as_posix())

        decal_fragment = backend_root / "decal.fs.bin"
        decal_clear_fragment = backend_root / "decal_clear.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/decal.fs.sc",
                       decal_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/decal_clear.fs.sc",
                       decal_clear_fragment, "fragment", backend, [], args.force, newest_input)

        deferred_lighting_fragment = backend_root / "deferred_lighting.fs.bin"
        deferred_lighting_buffer_fragment = backend_root / "deferred_lighting_buffer.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/deferred_lighting.fs.sc",
                       deferred_lighting_fragment, "fragment", backend, ["HBG_SHADOW_POINT_SAMPLER=1"],
                       args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/deferred_lighting.fs.sc",
                       deferred_lighting_buffer_fragment, "fragment", backend,
                       ["HBG_SHADOW_POINT_SAMPLER=1", "HBG_LIGHT_LIST_BUFFER=1"], args.force, newest_input)
        deferred_lightmap_fragment = backend_root / "deferred_lightmap.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/deferred_lightmap.fs.sc",
                       deferred_lightmap_fragment, "fragment", backend, [], args.force, newest_input)
        deferred_sh_ambient_fragment = backend_root / "deferred_sh_ambient.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/deferred_sh_ambient.fs.sc",
                       deferred_sh_ambient_fragment, "fragment", backend, [], args.force, newest_input)

        ssao_fragment = backend_root / "ssao.fs.bin"
        ssao_blur_fragment = backend_root / "ssao_blur.fs.bin"
        ssao_temporal_fragment = backend_root / "ssao_temporal.fs.bin"
        ssao_upsample_fragment = backend_root / "ssao_upsample.fs.bin"
        ssr_trace_fragment = backend_root / "ssr_trace.fs.bin"
        ssr_temporal_fragment = backend_root / "ssr_temporal.fs.bin"
        ssr_composite_fragment = backend_root / "ssr_composite.fs.bin"
        ssgi_trace_fragment = backend_root / "ssgi_trace.fs.bin"
        ssgi_denoise_fragment = backend_root / "ssgi_denoise.fs.bin"
        ssgi_temporal_fragment = backend_root / "ssgi_temporal.fs.bin"
        ssgi_composite_fragment = backend_root / "ssgi_composite.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ssao.fs.sc",
                       ssao_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ssao_blur.fs.sc",
                       ssao_blur_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ssao_temporal.fs.sc",
                       ssao_temporal_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ssao_upsample.fs.sc",
                       ssao_upsample_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ssr_trace.fs.sc",
                       ssr_trace_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ssr_temporal.fs.sc",
                       ssr_temporal_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ssr_composite.fs.sc",
                       ssr_composite_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ssgi_trace.fs.sc",
                       ssgi_trace_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ssgi_denoise.fs.sc",
                       ssgi_denoise_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ssgi_temporal.fs.sc",
                       ssgi_temporal_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ssgi_composite.fs.sc",
                       ssgi_composite_fragment, "fragment", backend, [], args.force, newest_input)

        motion_varying_def = root / "shaders/include/motion_varying.def.sc"
        motion_vertex = backend_root / "motion_vectors.vs.bin"
        motion_fragment = backend_root / "motion_vectors.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/motion_vectors.vs.sc",
                       motion_vertex, "vertex", backend, [], args.force, newest_input,
                       motion_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/motion_vectors.fs.sc",
                       motion_fragment, "fragment", backend, [], args.force, newest_input,
                       motion_varying_def)
        motion_compute_vertex = backend_root / "motion_vectors_compute.vs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/motion_vectors_compute.vs.sc",
                       motion_compute_vertex, "vertex", backend, [], args.force, newest_input,
                       motion_varying_def)
        motion_instanced_vertex = backend_root / "motion_vectors_instanced.vs.bin"
        motion_instanced_varying_def = root / "shaders/include/motion_varying_instanced.def.sc"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/motion_vectors_instanced.vs.sc",
                       motion_instanced_vertex, "vertex", backend, [], args.force, newest_input,
                       motion_instanced_varying_def)

        camera_motion_vertex = backend_root / "camera_motion_vectors.vs.bin"
        camera_motion_fragment = backend_root / "camera_motion_vectors.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/camera_motion_vectors.vs.sc",
                       camera_motion_vertex, "vertex", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/camera_motion_vectors.fs.sc",
                       camera_motion_fragment, "fragment", backend, [], args.force, newest_input)

        depth_pyramid_vertex = backend_root / "depth_pyramid.vs.bin"
        depth_pyramid_copy_fragment = backend_root / "depth_pyramid_copy.fs.bin"
        depth_pyramid_downsample_fragment = backend_root / "depth_pyramid_downsample.fs.bin"
        depth_pyramid_max_fragment = backend_root / "depth_pyramid_max.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/depth_pyramid.vs.sc",
                       depth_pyramid_vertex, "vertex", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/depth_pyramid_copy.fs.sc",
                       depth_pyramid_copy_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/depth_pyramid_downsample.fs.sc",
                       depth_pyramid_downsample_fragment, "fragment", backend, [], args.force,
                       newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/depth_pyramid_max.fs.sc",
                       depth_pyramid_max_fragment, "fragment", backend, [], args.force,
                       newest_input)

        sky_fragment = backend_root / "sky.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/sky.fs.sc",
                       sky_fragment, "fragment", backend, [], args.force, newest_input)

        volumetric_fog_fragment = backend_root / "volumetric_fog.fs.bin"
        volumetric_fog_buffer_fragment = backend_root / "volumetric_fog_buffer.fs.bin"
        volumetric_fog_composite_fragment = backend_root / "volumetric_fog_composite.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/volumetric_fog.fs.sc",
                       volumetric_fog_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/volumetric_fog.fs.sc",
                       volumetric_fog_buffer_fragment, "fragment", backend, ["HBG_LIGHT_LIST_BUFFER=1"],
                       args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/volumetric_fog_composite.fs.sc",
                       volumetric_fog_composite_fragment, "fragment", backend, [], args.force, newest_input)

        debug_normal_fragment = backend_root / "debug_normal.fs.bin"
        debug_motion_fragment = backend_root / "debug_motion_vectors.fs.bin"
        debug_depth_fragment = backend_root / "debug_depth.fs.bin"
        debug_depth_pyramid_fragment = backend_root / "debug_depth_pyramid.fs.bin"
        debug_light_cluster_fragment = backend_root / "debug_light_cluster.fs.bin"
        debug_light_cluster_buffer_fragment = backend_root / "debug_light_cluster_buffer.fs.bin"
        debug_shadow_atlas_fragment = backend_root / "debug_shadow_atlas.fs.bin"
        debug_color_fragment = backend_root / "debug_color.fs.bin"
        debug_ssao_fragment = backend_root / "debug_ssao.fs.bin"
        debug_ssr_fragment = backend_root / "debug_ssr.fs.bin"
        debug_decals_fragment = backend_root / "debug_decals.fs.bin"
        debug_ssgi_fragment = backend_root / "debug_ssgi.fs.bin"
        debug_ssgi_raw_fragment = backend_root / "debug_ssgi_raw.fs.bin"
        debug_gbuffer_fragment = backend_root / "debug_gbuffer.fs.bin"
        debug_apv_fragment = backend_root / "debug_apv.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_normal.fs.sc",
                       debug_normal_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_motion_vectors.fs.sc",
                       debug_motion_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_depth.fs.sc",
                       debug_depth_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_depth_pyramid.fs.sc",
                       debug_depth_pyramid_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_light_cluster.fs.sc",
                       debug_light_cluster_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_light_cluster.fs.sc",
                       debug_light_cluster_buffer_fragment, "fragment", backend, ["HBG_LIGHT_LIST_BUFFER=1"],
                       args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_shadow_atlas.fs.sc",
                       debug_shadow_atlas_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_color.fs.sc",
                       debug_color_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_ssao.fs.sc",
                       debug_ssao_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_ssr.fs.sc",
                       debug_ssr_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_decals.fs.sc",
                       debug_decals_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_ssgi.fs.sc",
                       debug_ssgi_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_ssgi_raw.fs.sc",
                       debug_ssgi_raw_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_gbuffer.fs.sc",
                       debug_gbuffer_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_apv.fs.sc",
                       debug_apv_fragment, "fragment", backend, [], args.force, newest_input)
        debug_contact_shadows_fragment = backend_root / "debug_contact_shadows.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_contact_shadows.fs.sc",
                       debug_contact_shadows_fragment, "fragment", backend, [], args.force, newest_input)
        debug_shadow_cascade_fragment = backend_root / "debug_shadow_cascade.fs.bin"
        debug_shadow_filter_fragment = backend_root / "debug_shadow_filter.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_shadow_cascade.fs.sc",
                       debug_shadow_cascade_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_shadow_filter.fs.sc",
                       debug_shadow_filter_fragment, "fragment", backend, [], args.force, newest_input)

        contact_shadows_compute = backend_root / "contact_shadows.cs.bin"
        contact_shadows_buffer_compute = backend_root / "contact_shadows_buffer.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/contact_shadows.cs.sc",
                       contact_shadows_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/contact_shadows.cs.sc",
                       contact_shadows_buffer_compute, "compute", backend, ["HBG_LIGHT_LIST_BUFFER=1"],
                       args.force, newest_input)

        probe_downsample_fragment = backend_root / "probe_downsample.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/probe_downsample.fs.sc",
                       probe_downsample_fragment, "fragment", backend, [], args.force, newest_input)
        probe_convolve_compute = backend_root / "probe_convolve.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/probe_convolve.cs.sc",
                       probe_convolve_compute, "compute", backend, [], args.force, newest_input)

        light_screen_aabb_compute = backend_root / "light_screen_aabb.cs.bin"
        light_big_tile_compute = backend_root / "light_big_tile.cs.bin"
        light_fptl_compute = backend_root / "light_fptl.cs.bin"
        light_cluster_compute = backend_root / "light_cluster.cs.bin"
        light_screen_aabb_buffer_compute = backend_root / "light_screen_aabb_buffer.cs.bin"
        light_big_tile_buffer_compute = backend_root / "light_big_tile_buffer.cs.bin"
        light_fptl_buffer_compute = backend_root / "light_fptl_buffer.cs.bin"
        light_cluster_buffer_compute = backend_root / "light_cluster_buffer.cs.bin"
        light_indirect_args_compute = backend_root / "light_indirect_args.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/light_screen_aabb.cs.sc",
                       light_screen_aabb_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/light_big_tile.cs.sc",
                       light_big_tile_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/light_fptl.cs.sc",
                       light_fptl_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/light_cluster.cs.sc",
                       light_cluster_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/light_screen_aabb_buffer.cs.sc",
                       light_screen_aabb_buffer_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/light_big_tile_buffer.cs.sc",
                       light_big_tile_buffer_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/light_fptl_buffer.cs.sc",
                       light_fptl_buffer_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/light_cluster_buffer.cs.sc",
                       light_cluster_buffer_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/light_indirect_args.cs.sc",
                       light_indirect_args_compute, "compute", backend, [], args.force, newest_input)

        debug_albedo_fragments = []
        debug_roughness_fragments = []
        for mask in range(1 << len(VARIANT_BITS)):
            albedo_fragment = backend_root / f"debug_albedo.fs.{mask}.bin"
            roughness_fragment = backend_root / f"debug_roughness.fs.{mask}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_material.fs.sc",
                           albedo_fragment, "fragment", backend, variant_defines(mask), args.force,
                           newest_input)
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_material.fs.sc",
                           roughness_fragment, "fragment", backend, variant_defines(mask) + ["DEBUG_ROUGHNESS=1"],
                           args.force, newest_input)
            debug_albedo_fragments.append(albedo_fragment.relative_to(root / "shaders").as_posix())
            debug_roughness_fragments.append(roughness_fragment.relative_to(root / "shaders").as_posix())

        tonemap_vertex = backend_root / "tonemap.vs.bin"
        tonemap_fragment = backend_root / "tonemap.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/tonemap.vs.sc",
                       tonemap_vertex, "vertex", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/tonemap.fs.sc",
                       tonemap_fragment, "fragment", backend, [], args.force, newest_input)

        final_fragments = []
        for name, defines in (("final.fs.bin", []), ("final.fs.fxaa.bin", ["HBG_FXAA=1"])):
            fragment = backend_root / name
            compile_shader(shaderc, root, bgfx_src, root / "shaders/post/final.fs.sc",
                           fragment, "fragment", backend, defines, args.force, newest_input)
            final_fragments.append(fragment.relative_to(root / "shaders").as_posix())

        uber_post_fragment = backend_root / "uber_post.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/uber_post.fs.sc",
                       uber_post_fragment, "fragment", backend, [], args.force, newest_input)

        debug_color_grading_fragment = backend_root / "debug_color_grading.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/debug_color_grading.fs.sc",
                       debug_color_grading_fragment, "fragment", backend, [], args.force, newest_input)

        bloom_prefilter_fragments = []
        for name, defines in (("bloom_prefilter.fs.low.bin", []), ("bloom_prefilter.fs.hq.bin", ["BLOOM_HQ=1"])):
            fragment = backend_root / name
            compile_shader(shaderc, root, bgfx_src, root / "shaders/post/bloom_prefilter.fs.sc",
                           fragment, "fragment", backend, defines, args.force, newest_input)
            bloom_prefilter_fragments.append(fragment.relative_to(root / "shaders").as_posix())

        bloom_blur_fragments = []
        for name, defines in (("bloom_blur.fs.h.bin", []), ("bloom_blur.fs.v.bin", ["BLOOM_VERTICAL=1"])):
            fragment = backend_root / name
            compile_shader(shaderc, root, bgfx_src, root / "shaders/post/bloom_blur.fs.sc",
                           fragment, "fragment", backend, defines, args.force, newest_input)
            bloom_blur_fragments.append(fragment.relative_to(root / "shaders").as_posix())

        bloom_downsample_fragment = backend_root / "bloom_downsample.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/bloom_downsample.fs.sc",
                       bloom_downsample_fragment, "fragment", backend, [], args.force, newest_input)

        bloom_upsample_fragments = []
        for name, defines in (("bloom_upsample.fs.tent.bin", []), ("bloom_upsample.fs.bicubic.bin", ["BLOOM_BICUBIC=1"])):
            fragment = backend_root / name
            compile_shader(shaderc, root, bgfx_src, root / "shaders/post/bloom_upsample.fs.sc",
                           fragment, "fragment", backend, defines, args.force, newest_input)
            bloom_upsample_fragments.append(fragment.relative_to(root / "shaders").as_posix())

        debug_bloom_fragment = backend_root / "debug_bloom.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/debug_bloom.fs.sc",
                       debug_bloom_fragment, "fragment", backend, [], args.force, newest_input)

        taa_fragment = backend_root / "taa.fs.bin"
        taa_sharpen_fragment = backend_root / "taa_sharpen.fs.bin"
        debug_taa_history_fragment = backend_root / "debug_taa_history.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/taa.fs.sc",
                       taa_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/taa_sharpen.fs.sc",
                       taa_sharpen_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/debug_taa_history.fs.sc",
                       debug_taa_history_fragment, "fragment", backend, [], args.force, newest_input)

        dof_coc_fragment = backend_root / "dof_coc.fs.bin"
        dof_gather_fragments = []
        for name, defines in (("dof_gather.fs.low.bin", []), ("dof_gather.fs.high.bin", ["DOF_HQ=1"])):
            fragment = backend_root / name
            compile_shader(shaderc, root, bgfx_src, root / "shaders/post/dof_gather.fs.sc",
                           fragment, "fragment", backend, defines, args.force, newest_input)
            dof_gather_fragments.append(fragment.relative_to(root / "shaders").as_posix())
        dof_combine_fragment = backend_root / "dof_combine.fs.bin"
        debug_dof_coc_fragment = backend_root / "debug_dof_coc.fs.bin"
        debug_fxaa_fragment = backend_root / "debug_fxaa.fs.bin"
        motion_blur_fragment = backend_root / "motion_blur.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/dof_coc.fs.sc",
                       dof_coc_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/dof_combine.fs.sc",
                       dof_combine_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/debug_dof_coc.fs.sc",
                       debug_dof_coc_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/debug_fxaa.fs.sc",
                       debug_fxaa_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/motion_blur.fs.sc",
                       motion_blur_fragment, "fragment", backend, [], args.force, newest_input)

        postprocess_exposure_compute = backend_root / "postprocess_exposure.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/postprocess_exposure.cs.sc",
                       postprocess_exposure_compute, "compute", backend, [], args.force, newest_input)

        exposure_prepass_compute = backend_root / "exposure_prepass.cs.bin"
        exposure_reduce_compute = backend_root / "exposure_reduce.cs.bin"
        exposure_reduce_final_compute = backend_root / "exposure_reduce_final.cs.bin"
        histogram_clear_compute = backend_root / "histogram_clear.cs.bin"
        histogram_gen_compute = backend_root / "histogram_gen.cs.bin"
        histogram_reduce_compute = backend_root / "histogram_reduce.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/exposure_prepass.cs.sc",
                       exposure_prepass_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/exposure_reduce.cs.sc",
                       exposure_reduce_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/exposure_reduce_final.cs.sc",
                       exposure_reduce_final_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/histogram_clear.cs.sc",
                       histogram_clear_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/histogram_gen.cs.sc",
                       histogram_gen_compute, "compute", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/histogram_reduce.cs.sc",
                       histogram_reduce_compute, "compute", backend, [], args.force, newest_input)

        apply_exposure_fragment = backend_root / "apply_exposure.fs.bin"
        debug_exposure_fragment = backend_root / "debug_exposure.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/apply_exposure.fs.sc",
                       apply_exposure_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/post/debug_exposure.fs.sc",
                       debug_exposure_fragment, "fragment", backend, [], args.force, newest_input)

        shadow_vertex = backend_root / "shadowcaster.vs.bin"
        shadow_varying_def = root / "shaders/include/varying_shadow.def.sc"
        shadow_instanced_varying_def = root / "shaders/include/varying_shadow_instanced.def.sc"
        shadow_fragments = []
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/shadowcaster.vs.sc",
                       shadow_vertex, "vertex", backend, [], args.force, newest_input,
                       shadow_varying_def)
        shadow_instanced_vertex = backend_root / "shadowcaster_instanced.vs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/shadowcaster_instanced.vs.sc",
                       shadow_instanced_vertex, "vertex", backend, [], args.force, newest_input,
                       shadow_instanced_varying_def)
        shadow_property_varying_def = root / "shaders/include/varying_shadow_property.def.sc"
        shadow_property_vertex = backend_root / "shadowcaster_property.vs.bin"
        shadow_property_fragment = backend_root / "shadowcaster_property.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/shadowcaster_property.vs.sc",
                       shadow_property_vertex, "vertex", backend, [], args.force, newest_input,
                       shadow_property_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/shadowcaster_property.fs.sc",
                       shadow_property_fragment, "fragment", backend, [], args.force, newest_input,
                       shadow_property_varying_def)
        shadow_property_texture_fragment = backend_root / "shadowcaster_property_texture.fs.bin"
        compile_shader(shaderc, root, bgfx_src,
                       root / "shaders/passes/shadowcaster_property.fs.sc",
                       shadow_property_texture_fragment, "fragment", backend,
                       ["HBG_INSTANCE_PROPERTY_TEXTURE=1"], args.force, newest_input,
                       shadow_property_varying_def)
        for mask in range(1 << len(VARIANT_BITS)):
            fragment = backend_root / f"shadowcaster.fs.{mask}.bin"
            compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/shadowcaster.fs.sc",
                           fragment, "fragment", backend, variant_defines(mask), args.force,
                           newest_input, shadow_varying_def)
            shadow_fragments.append(fragment.relative_to(root / "shaders").as_posix())

        shadow_cull_compute = backend_root / "shadow_cull.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/shadow_cull.cs.sc",
                       shadow_cull_compute, "compute", backend, [], args.force, newest_input)
        ecs_indirect_args_compute = backend_root / "ecs_indirect_args.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ecs_indirect_args.cs.sc",
                       ecs_indirect_args_compute, "compute", backend, [], args.force, newest_input)
        ecs_compact_instances_compute = backend_root / "ecs_compact_instances.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ecs_compact_instances.cs.sc",
                       ecs_compact_instances_compute, "compute", backend, [], args.force, newest_input)
        ecs_shadow_cull_compute = backend_root / "ecs_shadow_cull.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ecs_shadow_cull.cs.sc",
                       ecs_shadow_cull_compute, "compute", backend, [], args.force, newest_input)
        ecs_deform_skin_compute = backend_root / "ecs_deform_skin.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ecs_deform_skin.cs.sc",
                       ecs_deform_skin_compute, "compute", backend, ["SKIN_INFLUENCES=4"],
                       args.force, newest_input)
        ecs_deform_skin1_compute = backend_root / "ecs_deform_skin1.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ecs_deform_skin.cs.sc",
                       ecs_deform_skin1_compute, "compute", backend, ["SKIN_INFLUENCES=1"],
                       args.force, newest_input)
        ecs_deform_skin2_compute = backend_root / "ecs_deform_skin2.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ecs_deform_skin.cs.sc",
                       ecs_deform_skin2_compute, "compute", backend, ["SKIN_INFLUENCES=2"],
                       args.force, newest_input)
        ecs_deform_skin_sparse_compute = backend_root / "ecs_deform_skin_sparse.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ecs_deform_skin.cs.sc",
                       ecs_deform_skin_sparse_compute, "compute", backend, ["SKIN_SPARSE=1"],
                       args.force, newest_input)
        ecs_deform_bounds_compute = backend_root / "ecs_deform_bounds.cs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/ecs_deform_bounds.cs.sc",
                       ecs_deform_bounds_compute, "compute", backend, [], args.force, newest_input)

        debug_vertex = backend_root / "debug_light_data.vs.bin"
        debug_fragment = backend_root / "debug_light_data.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_light_data.vs.sc",
                       debug_vertex, "vertex", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/debug_light_data.fs.sc",
                       debug_fragment, "fragment", backend, [], args.force, newest_input)

        wireframe_vertex = backend_root / "wireframe.vs.bin"
        wireframe_fragment = backend_root / "wireframe.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/wireframe.vs.sc",
                       wireframe_vertex, "vertex", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/wireframe.fs.sc",
                       wireframe_fragment, "fragment", backend, [], args.force, newest_input)

        sprite_varying_def = root / "shaders/include/sprite_varying.def.sc"
        sprite_vertex = backend_root / "sprite.vs.bin"
        sprite_fragment = backend_root / "sprite.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/sprite.vs.sc",
                       sprite_vertex, "vertex", backend, [], args.force, newest_input,
                       sprite_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/sprite.fs.sc",
                       sprite_fragment, "fragment", backend, [], args.force, newest_input,
                       sprite_varying_def)

        planar_light_vertex = backend_root / "planar_light.vs.bin"
        planar_light_fragment = backend_root / "planar_light.fs.bin"
        planar_light_volume_vertex = backend_root / "planar_light_volume.vs.bin"
        planar_light_volume_fragment = backend_root / "planar_light_volume.fs.bin"
        planar_shadow_vertex = backend_root / "planar_shadow.vs.bin"
        planar_shadow_fragment = backend_root / "planar_shadow.fs.bin"
        sprite_planar_normal_vertex = backend_root / "sprite_planar_normal.vs.bin"
        sprite_planar_normal_fragment = backend_root / "sprite_planar_normal.fs.bin"
        sprite_planar_lit_vertex = backend_root / "sprite_planar_lit.vs.bin"
        sprite_planar_lit_fragment = backend_root / "sprite_planar_lit.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/planar_light.vs.sc",
                       planar_light_vertex, "vertex", backend, [], args.force, newest_input,
                       sprite_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/planar_light.fs.sc",
                       planar_light_fragment, "fragment", backend, [], args.force, newest_input,
                       sprite_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/planar_light_volume.vs.sc",
                       planar_light_volume_vertex, "vertex", backend, [], args.force, newest_input,
                       sprite_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/planar_light_volume.fs.sc",
                       planar_light_volume_fragment, "fragment", backend, [], args.force,
                       newest_input, sprite_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/planar_shadow.vs.sc",
                       planar_shadow_vertex, "vertex", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/planar_shadow.fs.sc",
                       planar_shadow_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/sprite_planar_normal.vs.sc",
                       sprite_planar_normal_vertex, "vertex", backend, [], args.force,
                       newest_input, sprite_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/sprite_planar_normal.fs.sc",
                       sprite_planar_normal_fragment, "fragment", backend, [], args.force,
                       newest_input, sprite_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/sprite_planar_lit.vs.sc",
                       sprite_planar_lit_vertex, "vertex", backend, [], args.force, newest_input,
                       sprite_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/sprite_planar_lit.fs.sc",
                       sprite_planar_lit_fragment, "fragment", backend, [], args.force,
                       newest_input, sprite_varying_def)

        picking_vertex = backend_root / "picking.vs.bin"
        picking_fragment = backend_root / "picking.fs.bin"
        picking_alpha_vertex = backend_root / "picking_alpha.vs.bin"
        picking_alpha_fragment = backend_root / "picking_alpha.fs.bin"
        picking_instanced_vertex = backend_root / "picking_instanced.vs.bin"
        picking_instanced_fragment = backend_root / "picking_instanced.fs.bin"
        picking_alpha_instanced_vertex = backend_root / "picking_alpha_instanced.vs.bin"
        picking_alpha_instanced_fragment = backend_root / "picking_alpha_instanced.fs.bin"
        selection_outline_fragment = backend_root / "selection_outline.fs.bin"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/picking.vs.sc",
                       picking_vertex, "vertex", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/picking.fs.sc",
                       picking_fragment, "fragment", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/picking_alpha.vs.sc",
                       picking_alpha_vertex, "vertex", backend, [], args.force, newest_input)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/picking_alpha.fs.sc",
                       picking_alpha_fragment, "fragment", backend, [], args.force, newest_input)
        picking_instanced_varying_def = root / "shaders/include/varying_picking_instanced.def.sc"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/picking_instanced.vs.sc",
                       picking_instanced_vertex, "vertex", backend, [], args.force,
                       newest_input, picking_instanced_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/picking_instanced.fs.sc",
                       picking_instanced_fragment, "fragment", backend, [], args.force,
                       newest_input, picking_instanced_varying_def)
        picking_alpha_instanced_varying_def = root / "shaders/include/varying_picking_alpha_instanced.def.sc"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/picking_alpha_instanced.vs.sc",
                       picking_alpha_instanced_vertex, "vertex", backend, [], args.force,
                       newest_input, picking_alpha_instanced_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/picking_alpha_instanced.fs.sc",
                       picking_alpha_instanced_fragment, "fragment", backend, [], args.force,
                       newest_input, picking_alpha_instanced_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/passes/selection_outline.fs.sc",
                       selection_outline_fragment, "fragment", backend, [], args.force, newest_input)

        ui_vertex = backend_root / "imgui.vs.bin"
        ui_fragment = backend_root / "imgui.fs.bin"
        ui_varying_def = root / "shaders/ui/varying.def.sc"
        compile_shader(shaderc, root, bgfx_src, root / "shaders/ui/imgui.vs.sc",
                       ui_vertex, "vertex", backend, [], args.force, newest_input, ui_varying_def)
        compile_shader(shaderc, root, bgfx_src, root / "shaders/ui/imgui.fs.sc",
                       ui_fragment, "fragment", backend, [], args.force, newest_input, ui_varying_def)

        backend_entry = {
            "forward": {
                "vertex": forward_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": forward_fragments,
                "bufferFragments": forward_buffer_fragments,
                "apvFragments": forward_apv_fragments,
                "apvBufferFragments": forward_apv_buffer_fragments,
            },
            "forwardInstanced": {
                "vertex": forward_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": forward_fragments,
                "bufferFragments": forward_buffer_fragments,
                "apvFragments": forward_apv_fragments,
                "apvBufferFragments": forward_apv_buffer_fragments,
            },
            "forwardUnlit": {
                "vertex": forward_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": forward_unlit_fragments,
                "bufferFragments": forward_unlit_fragments,
            },
            "forwardUnlitInstanced": {
                "vertex": forward_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": forward_unlit_fragments,
                "bufferFragments": forward_unlit_fragments,
            },
            "forwardBaseColorInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": forward_basecolor_fragments,
                "bufferFragments": forward_basecolor_fragments,
            },
            "forwardUnlitBaseColorInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": [forward_unlit_basecolor_fragment.relative_to(root / "shaders").as_posix()],
                "bufferFragments": [forward_unlit_basecolor_fragment.relative_to(root / "shaders").as_posix()],
            },
            "forwardPropertyAlphaClipInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": forward_property_alpha_fragments,
                "bufferFragments": forward_property_alpha_fragments,
            },
            "forwardUnlitPropertyAlphaClipInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": [forward_unlit_property_alpha_fragment.relative_to(root / "shaders").as_posix()],
                "bufferFragments": [forward_unlit_property_alpha_fragment.relative_to(root / "shaders").as_posix()],
            },
            "forwardPropertyTextureInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": forward_property_texture_fragments,
                "bufferFragments": forward_property_texture_buffer_fragments,
                "apvFragments": forward_apv_property_fragments,
                "apvBufferFragments": forward_apv_property_buffer_fragments,
            },
            "forwardUnlitPropertyTextureInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": [forward_unlit_property_texture_fragment.relative_to(root / "shaders").as_posix()],
                "bufferFragments": [forward_unlit_property_texture_fragment.relative_to(root / "shaders").as_posix()],
            },
            "forwardPropertyAlphaClipTextureInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": forward_property_alpha_texture_fragments,
                "bufferFragments": forward_property_alpha_texture_buffer_fragments,
                "apvFragments": forward_apv_property_fragments,
                "apvBufferFragments": forward_apv_property_buffer_fragments,
            },
            "forwardLightmapTextureInstanced": {
                "vertex": forward_lightmap_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": forward_lightmap_fragments,
                "bufferFragments": forward_lightmap_buffer_fragments,
            },
            "forwardUnlitPropertyAlphaClipTextureInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": [forward_unlit_property_alpha_texture_fragment.relative_to(root / "shaders").as_posix()],
                "bufferFragments": [forward_unlit_property_alpha_texture_fragment.relative_to(root / "shaders").as_posix()],
            },
            "tonemap": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": tonemap_fragment.relative_to(root / "shaders").as_posix(),
            },
            "final": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": final_fragments,
            },
            "uberPost": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": uber_post_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugColorGrading": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_color_grading_fragment.relative_to(root / "shaders").as_posix(),
            },
            "bloomPrefilter": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": bloom_prefilter_fragments,
            },
            "bloomBlur": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": bloom_blur_fragments,
            },
            "bloomDownsample": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": bloom_downsample_fragment.relative_to(root / "shaders").as_posix(),
            },
            "bloomUpsample": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": bloom_upsample_fragments,
            },
            "debugBloom": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_bloom_fragment.relative_to(root / "shaders").as_posix(),
            },
            "taa": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": taa_fragment.relative_to(root / "shaders").as_posix(),
            },
            "taaSharpen": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": taa_sharpen_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugTaaHistory": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_taa_history_fragment.relative_to(root / "shaders").as_posix(),
            },
            "dofCoc": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": dof_coc_fragment.relative_to(root / "shaders").as_posix(),
            },
            "dofGather": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": dof_gather_fragments,
            },
            "dofCombine": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": dof_combine_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugDofCoc": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_dof_coc_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugFxaa": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_fxaa_fragment.relative_to(root / "shaders").as_posix(),
            },
            "motionBlur": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": motion_blur_fragment.relative_to(root / "shaders").as_posix(),
            },
            "postProcessExposure": {
                "compute": postprocess_exposure_compute.relative_to(root / "shaders").as_posix(),
            },
            "postProcessExposurePrepass": {
                "compute": exposure_prepass_compute.relative_to(root / "shaders").as_posix(),
            },
            "postProcessExposureReduce": {
                "compute": exposure_reduce_compute.relative_to(root / "shaders").as_posix(),
            },
            "postProcessExposureReduceFinal": {
                "compute": exposure_reduce_final_compute.relative_to(root / "shaders").as_posix(),
            },
            "postProcessHistogramClear": {
                "compute": histogram_clear_compute.relative_to(root / "shaders").as_posix(),
            },
            "postProcessHistogramGen": {
                "compute": histogram_gen_compute.relative_to(root / "shaders").as_posix(),
            },
            "postProcessHistogramReduce": {
                "compute": histogram_reduce_compute.relative_to(root / "shaders").as_posix(),
            },
            "applyExposure": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": apply_exposure_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugExposure": {
                "vertex": tonemap_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_exposure_fragment.relative_to(root / "shaders").as_posix(),
            },
            "shadow": {
                "vertex": shadow_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": shadow_fragments,
            },
            "shadowInstanced": {
                "vertex": shadow_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": shadow_fragments,
            },
            "shadowPropertyInstanced": {
                "vertex": shadow_property_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": [shadow_property_fragment.relative_to(root / "shaders").as_posix()],
            },
            "shadowPropertyTextureInstanced": {
                "vertex": shadow_property_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": [shadow_property_texture_fragment.relative_to(root / "shaders").as_posix()],
            },
            "shadowCull": {
                "compute": shadow_cull_compute.relative_to(root / "shaders").as_posix(),
            },
            "ecsIndirectArgs": {
                "compute": ecs_indirect_args_compute.relative_to(root / "shaders").as_posix(),
            },
            "ecsCompactInstances": {
                "compute": ecs_compact_instances_compute.relative_to(root / "shaders").as_posix(),
            },
            "ecsShadowCull": {
                "compute": ecs_shadow_cull_compute.relative_to(root / "shaders").as_posix(),
            },
            "ecsDeformSkin": {
                "compute": ecs_deform_skin_compute.relative_to(root / "shaders").as_posix(),
            },
            "ecsDeformSkin1": {
                "compute": ecs_deform_skin1_compute.relative_to(root / "shaders").as_posix(),
            },
            "ecsDeformSkin2": {
                "compute": ecs_deform_skin2_compute.relative_to(root / "shaders").as_posix(),
            },
            "ecsDeformSkinSparse": {
                "compute": ecs_deform_skin_sparse_compute.relative_to(root / "shaders").as_posix(),
            },
            "ecsDeformBounds": {
                "compute": ecs_deform_bounds_compute.relative_to(root / "shaders").as_posix(),
            },
            "prepass": {
                "vertex": forward_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": prepass_fragments,
            },
            "prepassInstanced": {
                "vertex": forward_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": prepass_fragments,
            },
            "prepassPropertyInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": prepass_property_fragments,
            },
            "prepassPropertyTextureInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": prepass_property_texture_fragments,
            },
            "gbuffer": {
                "vertex": forward_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": gbuffer_fragments,
            },
            "gbufferInstanced": {
                "vertex": forward_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": gbuffer_fragments,
            },
            "gbufferPropertyInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": gbuffer_property_fragments,
            },
            "gbufferPropertyAlphaClipInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": gbuffer_property_alpha_fragments,
            },
            "gbufferPropertyInstancedLightLayers": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": gbuffer_property_light_layers_fragments,
            },
            "gbufferPropertyAlphaClipInstancedLightLayers": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": gbuffer_property_alpha_light_layers_fragments,
            },
            "gbufferPropertyTextureInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": gbuffer_property_texture_fragments,
            },
            "gbufferPropertyAlphaClipTextureInstanced": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": gbuffer_property_alpha_texture_fragments,
            },
            "gbufferPropertyTextureInstancedLightLayers": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": gbuffer_property_texture_light_layers_fragments,
            },
            "gbufferPropertyAlphaClipTextureInstancedLightLayers": {
                "vertex": forward_basecolor_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": gbuffer_property_alpha_texture_light_layers_fragments,
            },
            "gbufferClear": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": gbuffer_clear_fragment.relative_to(root / "shaders").as_posix(),
            },
            "gbufferLightmap": {
                "vertex": gbuffer_lightmap_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": gbuffer_lightmap_fragment.relative_to(root / "shaders").as_posix(),
            },
            "gbufferShadowMask": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": gbuffer_shadow_mask_fragment.relative_to(root / "shaders").as_posix(),
            },
            "gbufferDecals": {
                "vertex": forward_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": gbuffer_decals_fragments,
            },
            "decal": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": decal_fragment.relative_to(root / "shaders").as_posix(),
            },
            "decalClear": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": decal_clear_fragment.relative_to(root / "shaders").as_posix(),
            },
            "deferredLighting": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": deferred_lighting_fragment.relative_to(root / "shaders").as_posix(),
                "bufferFragment": deferred_lighting_buffer_fragment.relative_to(root / "shaders").as_posix(),
            },
            "deferredLightmap": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": deferred_lightmap_fragment.relative_to(root / "shaders").as_posix(),
            },
            "deferredShAmbient": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": deferred_sh_ambient_fragment.relative_to(root / "shaders").as_posix(),
            },
            "ssao": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": ssao_fragment.relative_to(root / "shaders").as_posix(),
            },
            "ssaoBlur": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": ssao_blur_fragment.relative_to(root / "shaders").as_posix(),
            },
            "ssaoTemporal": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": ssao_temporal_fragment.relative_to(root / "shaders").as_posix(),
            },
            "ssaoUpsample": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": ssao_upsample_fragment.relative_to(root / "shaders").as_posix(),
            },
            "ssrTrace": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": ssr_trace_fragment.relative_to(root / "shaders").as_posix(),
            },
            "ssrTemporal": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": ssr_temporal_fragment.relative_to(root / "shaders").as_posix(),
            },
            "ssrComposite": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": ssr_composite_fragment.relative_to(root / "shaders").as_posix(),
            },
            "ssgiTrace": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": ssgi_trace_fragment.relative_to(root / "shaders").as_posix(),
            },
            "ssgiDenoise": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": ssgi_denoise_fragment.relative_to(root / "shaders").as_posix(),
            },
            "ssgiTemporal": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": ssgi_temporal_fragment.relative_to(root / "shaders").as_posix(),
            },
            "ssgiComposite": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": ssgi_composite_fragment.relative_to(root / "shaders").as_posix(),
            },
            "motionVectors": {
                "vertex": motion_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": motion_fragment.relative_to(root / "shaders").as_posix(),
            },
            "motionVectorsCompute": {
                "vertex": motion_compute_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": motion_fragment.relative_to(root / "shaders").as_posix(),
            },
            "motionVectorsInstanced": {
                "vertex": motion_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": motion_fragment.relative_to(root / "shaders").as_posix(),
            },
            "cameraMotionVectors": {
                "vertex": camera_motion_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": camera_motion_fragment.relative_to(root / "shaders").as_posix(),
            },
            "depthPyramidCopy": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": depth_pyramid_copy_fragment.relative_to(root / "shaders").as_posix(),
            },
            "depthPyramidDownsample": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": depth_pyramid_downsample_fragment.relative_to(root / "shaders").as_posix(),
            },
            "depthPyramidMaxDownsample": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": depth_pyramid_max_fragment.relative_to(root / "shaders").as_posix(),
            },
            "sky": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": sky_fragment.relative_to(root / "shaders").as_posix(),
            },
            "volumetricFog": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": volumetric_fog_fragment.relative_to(root / "shaders").as_posix(),
                "bufferFragment": volumetric_fog_buffer_fragment.relative_to(root / "shaders").as_posix(),
            },
            "volumetricFogComposite": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": volumetric_fog_composite_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugLightData": {
                "vertex": debug_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugNormal": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_normal_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugMotionVectors": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_motion_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugDepth": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_depth_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugDepthPyramid": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_depth_pyramid_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugLightCluster": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_light_cluster_fragment.relative_to(root / "shaders").as_posix(),
                "bufferFragment": debug_light_cluster_buffer_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugShadowAtlas": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_shadow_atlas_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugColor": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_color_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugSsao": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_ssao_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugSsr": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_ssr_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugDecals": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_decals_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugSsgi": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_ssgi_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugSsgiRaw": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_ssgi_raw_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugApv": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_apv_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugGbuffer": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_gbuffer_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugContactShadows": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_contact_shadows_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugShadowCascade": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_shadow_cascade_fragment.relative_to(root / "shaders").as_posix(),
            },
            "debugShadowFilter": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": debug_shadow_filter_fragment.relative_to(root / "shaders").as_posix(),
            },
            "contactShadows": {
                "compute": contact_shadows_compute.relative_to(root / "shaders").as_posix(),
                "bufferCompute": contact_shadows_buffer_compute.relative_to(root / "shaders").as_posix(),
            },
            "lightScreenAabb": {
                "compute": light_screen_aabb_compute.relative_to(root / "shaders").as_posix(),
            },
            "lightBigTile": {
                "compute": light_big_tile_compute.relative_to(root / "shaders").as_posix(),
            },
            "lightFptl": {
                "compute": light_fptl_compute.relative_to(root / "shaders").as_posix(),
            },
            "lightCluster": {
                "compute": light_cluster_compute.relative_to(root / "shaders").as_posix(),
            },
            "lightScreenAabbBuffer": {
                "compute": light_screen_aabb_buffer_compute.relative_to(root / "shaders").as_posix(),
            },
            "lightBigTileBuffer": {
                "compute": light_big_tile_buffer_compute.relative_to(root / "shaders").as_posix(),
            },
            "lightFptlBuffer": {
                "compute": light_fptl_buffer_compute.relative_to(root / "shaders").as_posix(),
            },
            "lightClusterBuffer": {
                "compute": light_cluster_buffer_compute.relative_to(root / "shaders").as_posix(),
            },
            "lightIndirectArgs": {
                "compute": light_indirect_args_compute.relative_to(root / "shaders").as_posix(),
            },
            "debugAlbedo": {
                "vertex": forward_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": debug_albedo_fragments,
            },
            "debugRoughness": {
                "vertex": forward_vertex.relative_to(root / "shaders").as_posix(),
                "fragments": debug_roughness_fragments,
            },
            "wireframe": {
                "vertex": wireframe_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": wireframe_fragment.relative_to(root / "shaders").as_posix(),
            },
            "sprite": {
                "vertex": sprite_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": sprite_fragment.relative_to(root / "shaders").as_posix(),
            },
            "spritePlanarNormal": {
                "vertex": sprite_planar_normal_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": sprite_planar_normal_fragment.relative_to(root / "shaders").as_posix(),
            },
            "spritePlanarLit": {
                "vertex": sprite_planar_lit_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": sprite_planar_lit_fragment.relative_to(root / "shaders").as_posix(),
            },
            "planarLight": {
                "vertex": planar_light_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": planar_light_fragment.relative_to(root / "shaders").as_posix(),
            },
            "planarLightVolume": {
                "vertex": planar_light_volume_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": planar_light_volume_fragment.relative_to(root / "shaders").as_posix(),
            },
            "planarShadow": {
                "vertex": planar_shadow_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": planar_shadow_fragment.relative_to(root / "shaders").as_posix(),
            },
            "planarShadowVolume": {
                "vertex": planar_shadow_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": planar_shadow_fragment.relative_to(root / "shaders").as_posix(),
            },
            "picking": {
                "vertex": picking_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": picking_fragment.relative_to(root / "shaders").as_posix(),
            },
            "pickingAlphaClip": {
                "vertex": picking_alpha_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": picking_alpha_fragment.relative_to(root / "shaders").as_posix(),
            },
            "pickingInstanced": {
                "vertex": picking_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": picking_instanced_fragment.relative_to(root / "shaders").as_posix(),
            },
            "pickingAlphaClipInstanced": {
                "vertex": picking_alpha_instanced_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": picking_alpha_instanced_fragment.relative_to(root / "shaders").as_posix(),
            },
            "selectionOutline": {
                "vertex": picking_alpha_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": selection_outline_fragment.relative_to(root / "shaders").as_posix(),
            },
            "probeDownsample": {
                "vertex": depth_pyramid_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": probe_downsample_fragment.relative_to(root / "shaders").as_posix(),
            },
            "probeConvolve": {
                "compute": probe_convolve_compute.relative_to(root / "shaders").as_posix(),
            },
            "ui": {
                "vertex": ui_vertex.relative_to(root / "shaders").as_posix(),
                "fragment": ui_fragment.relative_to(root / "shaders").as_posix(),
            },
        }
        passes[backend] = backend_entry

    with _PROGRESS_LOCK:
        _PROGRESS["total"] = _PROGRESS["scheduled"]
    for future in _FUTURES:
        future.result()
    _EXECUTOR.shutdown()
    _EXECUTOR = None
    _FUTURES.clear()

    elapsed = time.monotonic() - started_at
    with _PROGRESS_LOCK:
        compiled = _PROGRESS["compiled"]
        cached = _PROGRESS["cached"]
        failed = _PROGRESS["failed"]
        scheduled = _PROGRESS["scheduled"]
    print(f"shader build summary: {scheduled} variants, {compiled} compiled, {cached} cached, "
          f"{failed} failed, {elapsed:.1f}s")

    if _FAILURES:
        for failure in _FAILURES:
            print(f"shader build failed: {failure.source} ({failure.backend}, {failure.shader_type}) "
                  f"after {failure.elapsed:.1f}s: {failure.reason}", file=sys.stderr)
            print(f"  output: {failure.output}", file=sys.stderr)
            print(f"  command: {failure.command}", file=sys.stderr)
            if failure.stdout:
                print(failure.stdout, file=sys.stderr)
            if failure.stderr:
                print(failure.stderr, file=sys.stderr)
        return 1

    if not _WRITE_MANIFEST:
        return 0

    missing = validate_manifest_outputs(root, manifest)
    if missing:
        for relative in missing:
            print(f"shader build missing or empty output: {relative}", file=sys.stderr)
        return 1
    stale = clean_stale_outputs(root, manifest)
    if stale:
        print(f"shader build pruned {len(stale)} stale output(s)")

    manifest_path = root / "shaders" / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"shader build: {manifest_path}")
    return 0



if __name__ == "__main__":
    raise SystemExit(main())
