#!/usr/bin/env python3
"""Offline toolchain inventory and explicit compiler/runner selection."""
import argparse
import json
import os
from pathlib import Path
import platform
import shutil
import sys

if __package__ in (None,""):
    sys.path.insert(0,str(Path(__file__).resolve().parents[2]))
from tools.validation import validate_recomp as V

NAMES=("gcc","aarch64-linux-gnu-gcc","aarch64-none-elf-gcc","clang","clang-18",
       "clang-17","ld.lld","qemu-aarch64","qemu-aarch64-static","qemu-system-aarch64","zig")
PATHS=("/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc","/opt/devkitpro/libnx",
       "/usr/lib/llvm-18/bin/clang","/usr/lib/llvm-17/bin/clang","/usr/lib/llvm-19/bin/clang",
       "/usr/aarch64-linux-gnu/lib/libc.a")


class ToolchainUnavailable(RuntimeError):
    pass


def inventory():
    return {"host":platform.machine(),"tools":{name:shutil.which(name) for name in NAMES},
            "known_paths":{name:Path(name).exists() for name in PATHS},
            "environment":{name:os.environ.get(name) for name in ("DEVKITPRO","DEVKITA64")},
            "compilation_attempted":False,"execution_attempted":False}


# The Switch toolchain: devkitA64, libnx and the Switch portlibs, extracted from the pinned
# devkitpro/devkita64 image by tools/switch/extract_toolchain.sh (ignored, under build/).
SWITCH_TOOLCHAIN=V.ROOT/"build/devkitpro"
# Mesa with the shader cache, made by tools/switch/build_mesa.sh (optional).
SWITCH_MESA=SWITCH_TOOLCHAIN.parent/"mesa-switch/lib"
# The Switch's fast build checks only the stack pointer after each call
# (runtime/switch/stack_check/recomp_types.h); PSYNX_SWITCH_ABI_CHECK=full keeps the translator's
# full check (the checked build, tools/switch/build_game.py --full-abi-check).
STACK_CHECK=V.ROOT/"runtime/switch/stack_check"
# The forms the fast functions use (tools/pipeline/fast_functions.py), on every target: generated
# code finds this recomp_types.h ahead of the translator's.
FAST_FUNCTIONS=["-I",str(V.ROOT/"runtime/guest/fast_functions")]
def switch_abi_flags():
    # PSYNX_SWITCH_PROFILE_MARKERS=1 (tools/switch/build_game.py --profile-markers): the profile build,
    # whose translated functions store their name for the hardware profile (profile_sampler.c).
    markers=["-DPSYNX_PROFILE_MARKERS"] if os.environ.get("PSYNX_SWITCH_PROFILE_MARKERS")=="1" else []
    return markers+([] if os.environ.get("PSYNX_SWITCH_ABI_CHECK")=="full" else ["-DPSYNX_ABI_CHECK_STACK_ONLY","-I",str(STACK_CHECK)])
# Profile-guided compilation (PSYNX_PGO, tools/switch/build_game.py --pgo-train / --pgo-use, and
# the desktop for checking the mechanism):
#   generate:DIR  every object counts its branches and calls; the program writes the counts (.gcda,
#                 named after each object's path) under DIR at exit and every few minutes
#                 (runtime/switch/switch_main.c), sdmc:/switch/psychonauts-nx/pgo on the console;
#   use:DIR       the compiler lays code out by those counts. Objects with no counts (code the
#                 training did not run) stay optimized as usual (-fprofile-partial-training); a
#                 function whose source changed since the training loses its counts instead of
#                 failing the build. The counts' digest is in the flags, so cached objects follow them.
def pgo_flags():
    setting=os.environ.get("PSYNX_PGO","")
    if not setting:return [],[]
    kind,_,folder=setting.partition(":")
    if kind=="generate":
        flags=["-fprofile-generate","-fprofile-update=single","-fprofile-dir="+folder,"-DPSYNX_PGO_TRAINING"]
        return flags,["-fprofile-generate"]
    if kind=="use":
        import hashlib
        root=Path(folder)
        files=sorted(root.rglob("*.gcda"))
        if not files:raise ValueError("PSYNX_PGO=use: no .gcda files under %s"%root)
        digest=hashlib.sha256()
        for f in files:digest.update(f.name.encode());digest.update(f.read_bytes())
        return ["-fprofile-use","-fprofile-dir="+str(root.resolve()),"-fprofile-partial-training","-Wno-missing-profile",
                "-Wno-error=coverage-mismatch","-Wno-coverage-mismatch","-DPSYNX_PGO_PROFILE=0x"+digest.hexdigest()[:16]],[]
    raise ValueError("PSYNX_PGO must be generate:DIR or use:DIR")
# Link-time optimization (PSYNX_LTO=1, tools/switch/build_game.py --lto): the release-style -O2
# objects of the program (the translated units and the runtime compiled with them) carry GCC's
# intermediate code as well as machine code (-ffat-lto-objects), and the program link optimizes
# across them: a translated function can inline a small callee from another unit. Library links
# (archives, relocatable objects) use the machine code (-fno-lto); an unset PSYNX_LTO leaves every
# command as before. PSYNX_LTO_JOBS: parallel link-time compilations (default 8; the machine has
# 15 GB).
def lto_enabled(opt):
    return os.environ.get("PSYNX_LTO")=="1" and opt=="O2"
def lto_compile_flags(opt):
    return ["-flto","-ffat-lto-objects"] if lto_enabled(opt) else []
def lto_link_flags(opt):
    if not lto_enabled(opt):return []
    return ["-flto=%d"%int(os.environ.get("PSYNX_LTO_JOBS","8")),"-O2","-fwrapv","-fno-strict-aliasing"]
# -mtp=el0: thread-local variables through TPIDR_EL0, which every thread running the program's
# code sets to libnx's thread pointer first (runtime/guest/host_thread.h); -mtp=soft made each
# access a call to __aarch64_read_tp. -ftls-model=local-exec -mtls-size=12: the program is one static
# executable whose thread-local block is 1,664 bytes (v29), so each access is the thread pointer plus
# a 12-bit offset (one add) instead of a 32-bit one (movz, movk); estimated -3.6% of the hottest
# generated code's instructions. A block over 4 KB would fail to link, not run wrong.
SWITCH_FLAGS=("-march=armv8-a+crc+crypto","-mtune=cortex-a57","-mtp=el0","-fPIE","-D__SWITCH__",
              "-ftls-model=local-exec","-mtls-size=12")


def switch_paths():
    """(compiler, C++ compiler, libnx folder, portlibs folder) of the Switch toolchain."""
    root=SWITCH_TOOLCHAIN
    compiler=root/"devkitA64/bin/aarch64-none-elf-gcc"
    if not compiler.exists() or not (root/"libnx/switch.specs").exists():
        raise ToolchainUnavailable("Missing the Switch toolchain in build/devkitpro: run tools/switch/extract_toolchain.sh")
    return compiler,root/"devkitA64/bin/aarch64-none-elf-g++",root/"libnx",root/"portlibs/switch"


def gcc14_flags(compiler):
    """-Wno-error=int-conversion for GCC 14 and later; nothing for older GCC (unchanged commands)."""
    import subprocess
    try:major=int(subprocess.run([compiler,"-dumpversion"],capture_output=True,text=True,check=True).stdout.split(".")[0])
    except (OSError,ValueError,subprocess.CalledProcessError):return []
    return ["-Wno-error=int-conversion"] if major>=14 else []
def target_settings(target):
    if target=="switch":
        # Horizon (libnx). Programs are built, never run here: there is no runner.
        compiler,_,libnx,portlibs=switch_paths()
        # libnx's switch.specs finds its linker script through DEVKITPRO.
        os.environ["DEVKITPRO"]=str(SWITCH_TOOLCHAIN)
        # GCC 15 makes int-to-pointer conversions errors; the host GCC 13 that builds the
        # verified desktop configurations warns about them. Keep the same diagnostic level.
        pgo_c,pgo_l=pgo_flags()
        cflags=[*SWITCH_FLAGS,*FAST_FUNCTIONS,*switch_abi_flags(),*pgo_c,"-isystem",str(libnx/"include"),"-isystem",str(portlibs/"include"),
                "-Wno-error=int-conversion"]
        # Mesa rebuilt with its shader cache (tools/switch/build_mesa.sh) is searched before the
        # toolchain's stock Mesa; without it the stock one is linked and every start compiles.
        mesa=["-L",str(SWITCH_MESA)] if (SWITCH_MESA/"libEGL.a").exists() else []
        ldflags=["-specs="+str(libnx/"switch.specs"),*SWITCH_FLAGS[:4],*pgo_l,*mesa,"-L",str(libnx/"lib"),"-L",str(portlibs/"lib")]
        return str(compiler),cflags,ldflags,[]
    if target=="native":
        compiler=shutil.which("gcc")
        if not compiler:raise ToolchainUnavailable("Missing native GCC.")
        # PSYNX_COVERAGE=1: measurement only (gcov line counts of the generated code).
        if os.environ.get("PSYNX_COVERAGE")=="1":return compiler,["-m64",*FAST_FUNCTIONS,"--coverage"],["--coverage"],[]
        pgo_c,pgo_l=pgo_flags()
        # PSYNX_SWITCH_SHAPE=1 (desktop profile training for the Switch build): the Switch's per-call
        # check (stack pointer only), so translated functions have the Switch build's control flow
        # and the counts a desktop run writes match its functions.
        shape=switch_abi_flags() if os.environ.get("PSYNX_SWITCH_SHAPE")=="1" else []
        # GCC 14 and later make int-to-pointer conversions errors (as the Switch compiler above);
        # GCC 13, which built the earlier verified desktop configurations, warned.
        return compiler,["-m64",*FAST_FUNCTIONS,*shape,*pgo_c,*gcc14_flags(compiler)],pgo_l,[]
    if target!="aarch64":raise ValueError("Unknown compilation target.")
    compiler=shutil.which("aarch64-linux-gnu-gcc")
    runner=shutil.which("qemu-aarch64") or shutil.which("qemu-aarch64-static")
    missing=[name for name,value in (("aarch64-linux-gnu-gcc",compiler),("qemu-aarch64",runner)) if not value]
    if missing:raise ToolchainUnavailable("Missing: "+", ".join(missing))
    # Static Linux ELF avoids host/target dynamic-loader ambiguity.
    # The same diagnostic level as the native GCC 14+ above (the cross GCC 15 makes int-to-pointer
    # conversions errors too).
    return compiler,[*FAST_FUNCTIONS,*gcc14_flags(compiler)],["-static"],[runner]


def binary_name(opt,target="native"):
    return "native-"+("" if target=="native" else target+"-")+opt


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.parse_args()
    report=inventory()
    try:
        target_settings("aarch64")
        report["linux_aarch64_candidate_available"]=True
    except ToolchainUnavailable as exc:
        report["linux_aarch64_candidate_available"]=False
        report["missing"]=str(exc)
    work=V.ROOT/"build/test-work/arm64-validation";work.mkdir(parents=True,exist_ok=True)
    (work/"audit.json").write_text(json.dumps(report,indent=2)+"\n")
    print(json.dumps(report,indent=2))
    return 0


if __name__=="__main__":sys.exit(main())
