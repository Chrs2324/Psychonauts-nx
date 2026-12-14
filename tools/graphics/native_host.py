"""Source files and flags for linking the in-process graphics host (runtime/d3d9/) into a program.

Two variants: with a GPU (SDL2 window, OpenGL context, shader translation; needs g++ and
SDL2) and without (same request checks and handles, no window or OpenGL; plain C, so it also
builds for ARM64 Linux under QEMU).
"""
import os
import subprocess
from functools import lru_cache
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
D3D9 = ROOT / "runtime/d3d9"
SHADERS = ROOT / "tools/graphics/shaders"
SHADER_SOURCES = (D3D9 / "d3d9_shader_glsl.cpp", SHADERS / "frontend.cpp",
                  SHADERS / "vendor/d3d9_shader.cpp", SHADERS / "vendor/d3d9_shadergen.cpp")
CXX_FLAGS = ("-std=c++17", "-fno-fast-math", "-ffp-contract=off")


def host_sources(gpu):
    """Every source file of the host, C and C++."""
    common = [D3D9 / "d3d9_host.c", D3D9 / "d3d9_resources.c", D3D9 / "d3d9_ffp.c", D3D9 / "cpu_sampler.c",
              D3D9 / "shader_store.c"]
    if gpu:
        return [*common, D3D9 / "d3d9_platform_sdl.c", *SHADER_SOURCES]
    return [*common, D3D9 / "d3d9_platform_none.c"]


VIDEO = ROOT / "runtime/video"


# Where Debian/Ubuntu multiarch puts the aarch64 packages' pkg-config files
# (libavcodec-dev:arm64, libavformat-dev:arm64).
AARCH64_PKG_CONFIG = "/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig"


@lru_cache(maxsize=2)
def ffmpeg_flags(target="native"):
    """(compile flags, link flags) for FFmpeg's reading and decoding libraries, or None when
    they are not installed for `target` ("native", "aarch64" or "switch"). The aarch64 libraries are
    shared only (their dependencies have no static archives), so a program using them is
    linked dynamically and run by qemu-aarch64 with the multiarch loader."""
    packages = ["libavformat", "libavcodec", "libavutil"]
    environment = None
    if target == "switch":
        # The Switch portlibs' .pc files name /opt/devkitpro; their link set is fixed instead.
        from tools.pipeline.arm64_audit import SWITCH_TOOLCHAIN
        if not (SWITCH_TOOLCHAIN / "portlibs/switch/lib/libavcodec.a").exists():
            return None
        return [], ["-lavformat", "-lavcodec", "-lswresample", "-lavutil", "-lbz2", "-ldav1d", "-lz"]
    if target == "aarch64":
        environment = dict(os.environ, PKG_CONFIG_LIBDIR=AARCH64_PKG_CONFIG, PKG_CONFIG_PATH="")
    elif target != "native":
        raise ValueError("unknown target %r" % target)
    try:
        compile_flags = subprocess.run(["pkg-config", "--cflags", *packages], capture_output=True, text=True, check=True,
                                       env=environment)
        link_flags = subprocess.run(["pkg-config", "--libs", *packages], capture_output=True, text=True, check=True,
                                    env=environment)
    except (OSError, subprocess.CalledProcessError):
        return None
    return compile_flags.stdout.split(), link_flags.stdout.split()


# Static link set of SDL2 on the Switch: its OpenGL is Mesa over EGL and nouveau.
SWITCH_SDL_LIBRARIES = ("-lSDL2", "-lEGL", "-lglapi", "-ldrm_nouveau", "-lstdc++")


def video_sources(decoder):
    """Source files of the Bink movie code (runtime/video/), with or without a picture decoder."""
    return [VIDEO / "bink_header.c", VIDEO / ("bink_video_ffmpeg.c" if decoder else "bink_video_none.c")]


@lru_cache(maxsize=1)
def sdl_flags():
    """(compile flags, link flags) for SDL2."""
    compile_flags = subprocess.check_output(["sdl2-config", "--cflags"], text=True).split()
    link_flags = subprocess.check_output(["sdl2-config", "--libs"], text=True).split()
    return compile_flags, link_flags
