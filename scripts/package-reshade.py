#!/usr/bin/env python3
"""Check LumaTape.fx with ReShadeFXC 6.9.1 and package only the effect + docs.

Use a separate compiler build. An example on macOS, from the repository root:

    git clone --depth 1 --branch v6.9.1 https://github.com/crosire/reshade.git artifacts/reshade/source
    git -C artifacts/reshade/source submodule update --init --depth 1 deps/spirv
    sh scripts/build-reshade-compiler-macos.sh artifacts/reshade/source
    python3 scripts/package-reshade.py --compiler artifacts/reshade/ReShadeFXC

Requires spirv-val (SPIRV-Tools). On macOS also runs offscreen pixel tests.
On Windows use the official ReShadeFXC.exe, including its DXBC backend.
To export only the HLSL fixtures for the offscreen hardware test, pass
--windows-fixtures artifacts/reshade to this script. See validate-reshade-windows.cpp.
"""
import argparse
from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import platform
import re
import subprocess
import tempfile
import zipfile


ROOT = Path(__file__).resolve().parents[1]
FOLDER = ROOT / "extras" / "reshade"
FX = FOLDER / "LumaTape.fx"
# SDR, scRGB, HDR10 PQ, HLG bypass, unknown wide bypass.
SPACES = [(1, 8), (2, 16), (3, 10), (4, 10), (0, 16)]
DIRECTX = [(30, 0x9000, 1, 8), (40, 0xA000, 1, 8),
           (50, 0xB000, 1, 8), (50, 0xB000, 2, 16), (50, 0xB000, 3, 10),
           (50, 0xB000, 4, 10), (51, 0xC000, 1, 8), (51, 0xC000, 3, 10)]


def compile_fx(compiler, renderer, space, bits, *args, size=(1920, 1080), source=FX):
    # ReShade's compiler defaults to an 8-bit SDR buffer and does not
    # supply __RENDERER__ when run outside the game.
    return subprocess.check_output([
        compiler, "--width", str(size[0]), "--height", str(size[1]),
        "-D", f"__RENDERER__={renderer}", "-D", f"BUFFER_COLOR_SPACE={space}",
        "-D", f"BUFFER_COLOR_BIT_DEPTH={bits}", *args, source,
    ], cwd=ROOT, text=True)


def check_directx(compiler, tmp, source):
    for model, renderer, space, bits in DIRECTX:
        for stage in ("Vertex", "Pixel"):
            # SM3 has wrapper entry points for the raster half-pixel offset.
            entry = ("E__LT" if model == 30 else "F__LT") + stage
            args = ["--shader-model", str(model), "-E", entry]
            data = compile_fx(compiler, renderer, space, bits, "--hlsl", *args, source=source)
            if entry not in data:
                raise RuntimeError(f"No {entry} generated for SM{model}")
            if platform.system() == "Windows":
                output = tmp / f"{model}-{space}-{stage}.cso"
                compile_fx(compiler, renderer, space, bits, "--dxbc", *args, "-Fo", output, source=source)
                if output.read_bytes()[:4] != b"DXBC":
                    raise RuntimeError(f"Bad DXBC output for {output}")
    print(f"PASS {2*len(DIRECTX)} Direct3D shader stages (HLSL, also DXBC on Windows)")


def check_vulkan(compiler, tmp, source):
    for space, bits in SPACES:
        for stage in ("Vertex", "Pixel"):
            path = tmp / f"{space}-{stage}.spv"
            compile_fx(compiler, 0x20000, space, bits, "--spirv", "--vulkan-semantics",
                       "-E", "E__LT" + stage, "-Fo", path, source=source)
            subprocess.run(["spirv-val", "--target-env", "vulkan1.1", path], check=True)
    print(f"PASS {2*len(SPACES)} Vulkan shader stages (SPIR-V validation)")


def gl41(source, stage):
    # ReShade emits 4.30, CGL exposes 4.10. Only adapt declarations and
    # scalar splat syntax. Sampler and uniform block both default to slot 0.
    if not source.startswith("#version 430"):
        raise RuntimeError("Unexpected ReShade GLSL version")
    source = source.replace("#version 430", "#version 410 core\n#define E_xLT" + stage)
    source = source.replace("_in_TEXCOORD0", "_out_TEXCOORD0")
    source = source.replace(", binding = 0", "").replace("layout(binding = 0) ", "")
    return re.sub(r"(\w+(?:\.[xyzw])?)\.(x{2,4})\b",
                  lambda m: f"vec{len(m[2])}({m[1]})", source)


def check_gl(compiler, tmp, source):
    # 320x200 hits integral VHS noise boundaries where float UVs rounded down.
    for width, height in ((256, 128), (320, 200), (1920, 1080)):
        units = []
        for space, bits in SPACES:
            data = compile_fx(compiler, 0x14300, space, bits, "--glsl", "--invert-y",
                              size=(width, height), source=source)
            for stage in ("Vertex", "Pixel"):
                path = tmp / f"{space}.{stage}"
                path.write_text(gl41(data, stage), encoding="utf-8")
                units.append(path)
        if platform.system() == "Darwin":
            subprocess.run(["cc", "-Werror", "-Wall", "-Wextra", "-O2", "-std=c11",
                            "-framework", "OpenGL", f"-DFX_WIDTH={width}", f"-DFX_HEIGHT={height}",
                            "scripts/validate-reshade-macos.c", "-o", tmp / "validate"], cwd=ROOT, check=True)
            subprocess.run([tmp / "validate", *units], cwd=ROOT, check=True)
        print(f"PASS GLSL output for {width}x{height} (pixel checks on macOS)")


@contextmanager
def publish_lock():
    # A stable inode avoids a third writer locking a newly created file while
    # a previous writer still holds the old one. Closing releases the OS lock.
    path = ROOT / "build" / "reshade-package.lock"
    path.parent.mkdir(exist_ok=True)
    with path.open("a+b") as lock:
        lock.seek(0)
        if os.name == "nt":
            import msvcrt
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield


def package(shader):
    # Keep ReShade binaries, game files, local paths and profiles out of the ZIP.
    files = {path.name: path.read_bytes() for path in
             (ROOT / "LICENSE", FOLDER / "README.md", FOLDER / "README.en.md")}
    files[FX.name] = shader
    target = ROOT / "dist" / "LumaTape-ReShade-FX.zip"
    target.parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as tmp:
        path = Path(tmp) / target.name
        with zipfile.ZipFile(path, "w") as archive:
            for name, data in files.items():
                entry = zipfile.ZipInfo(name)
                entry.create_system = 3
                entry.external_attr = 0o100644 << 16
                archive.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
        with zipfile.ZipFile(path) as archive:
            if archive.namelist() != list(files) or any(archive.read(k) != v for k, v in files.items()):
                raise RuntimeError("ZIP verification failed")
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        checksum = path.with_suffix(".zip.sha256")
        checksum.write_text(f"{digest}  {target.name}\n", encoding="ascii", newline="\n")
        with publish_lock():
            if FX.read_bytes() != shader:
                raise RuntimeError("LumaTape.fx changed during validation. Run the package check again.")
            # Stage both files before replacing either. If the ZIP is in use
            # on Windows, restore the previous checksum before releasing the lock.
            sidecar = target.with_suffix(".zip.sha256")
            previous = sidecar.read_bytes() if sidecar.exists() else None
            checksum.replace(sidecar)
            try:
                path.replace(target)
            except OSError:
                if previous is None:
                    sidecar.unlink()
                else:
                    checksum.write_bytes(previous)
                    checksum.replace(sidecar)
                raise
    print(f"{target.name} {digest}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", required=True, help="Path to ReShadeFXC 6.9.1")
    parser.add_argument("--windows-fixtures", type=Path, help="Only generate D3D11 input header in this folder")
    args = parser.parse_args()
    tool = Path(args.compiler).resolve(strict=True)
    if "6.9.1" not in subprocess.check_output([tool, "--version"], text=True):
        parser.error("Use ReShadeFXC 6.9.1 for reproducible results")
    if args.windows_fixtures:
        args.windows_fixtures.mkdir(exist_ok=True, parents=True)
    shader = FX.read_bytes()
    with tempfile.TemporaryDirectory(dir=args.windows_fixtures) as work:
        tmp = Path(work).resolve()
        source = tmp / FX.name
        source.write_bytes(shader)
        if args.windows_fixtures:
            output = args.windows_fixtures / "reshade-fixtures.h"
            staged = tmp / output.name
            with staged.open("w", encoding="utf-8", newline="\n") as f:
                f.write("constexpr const char* shaders[] = {\n")
                for mode, bits in SPACES[:3]:
                    hlsl = compile_fx(tool, 0xB000, mode, bits, "--hlsl", "--shader-model", "50", source=source)
                    # MSVC caps individual string literals at 16,380 bytes.
                    for start in range(0, len(hlsl), 8192):
                        f.write('R"HLSL(' + hlsl[start:start+8192] + ')HLSL"\n')
                    f.write(",\n")
                f.write("};\n")
            staged.replace(output)
            print(output)
            raise SystemExit(0)
        check_directx(tool, tmp, source)
        check_vulkan(tool, tmp, source)
        check_gl(tool, tmp, source)
    package(shader)
