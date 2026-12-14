#!/usr/bin/env python3
"""Build the game program for Horizon (roadmap M4 step 1): an NRO for the homebrew menu.

Usage (repository root):
    PYTHONPATH=.:build/recomp-deps python3 tools/switch/build_game.py build/switch/NEW \\
        [--whole-game build/game-code/whole-game-program] [--profile manifests/profiles/engine_frame_profile.json]

The program is the one the desktop replay checks (tools/replay/recorder.py, `--program`): the
same start-up group, the same game_state.h, the same whole-game build, compiled for target
"switch" (tools/pipeline/arm64_audit.py) at -O2 and linked with libnx, SDL2/Mesa and FFmpeg.
Preconditions:
  - the toolchain in build/devkitpro (tools/switch/extract_toolchain.sh);
  - the whole-game build's Switch objects:
    tools/pipeline/regenerate_game.py --live-calls --output WHOLE_GAME --targets switch --optimizations O2

Writes into the new folder: psychonauts-nx.nro, psychonauts-nx.elf, psychonauts-nx.elf.map,
psychonauts-nx.nacp, SHA256SUMS and build.json (sources, flags and hashes). Nothing is run:
only a Switch can run it.

On the SD card: copy the game folder's contents and the NRO to sdmc:/switch/psychonauts-nx/
(runtime/switch/switch_main.c). The log is sdmc:/switch/psychonauts-nx/psychonauts.log.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from inspect import signature
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

TITLE = "Psychonauts-NX"
AUTHOR = "Ligux01"
VERSION = re.search(r'PSYNX_VERSION "([^"]+)"', (ROOT / "runtime/switch/version.h").read_text()).group(1)


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def mesa_report(toolchain):
    """Which Mesa the program links: the one rebuilt with the shader cache (tools/switch/build_mesa.sh),
    searched first, or the toolchain's stock Mesa (every start compiles its shaders then)."""
    rebuilt = toolchain.parent / "mesa-switch/lib/libEGL.a"
    if rebuilt.exists():
        return dict(kind="shader cache (tools/switch/build_mesa.sh)", libEGL_sha256=sha256(rebuilt))
    return dict(kind="stock devkitPro (no shader cache)",
                libEGL_sha256=sha256(toolchain / "portlibs/switch/lib/libEGL.a"))


def build(out, whole_game, profile_path, sound=None, full_abi_check=False, profile_markers=False, pgo=None, lto=False):
    # The checked build keeps the translator's full per-call ABI check; the default (fast) build
    # checks only the stack pointer (runtime/switch/stack_check/recomp_types.h).
    if full_abi_check:
        os.environ["PSYNX_SWITCH_ABI_CHECK"] = "full"
    else:
        os.environ.pop("PSYNX_SWITCH_ABI_CHECK", None)
    # The profile build stores each translated function's name for profile.txt (runtime/switch/
    # profile_sampler.c); the release build leaves the markers out (about five instructions a call).
    if profile_markers:
        os.environ["PSYNX_SWITCH_PROFILE_MARKERS"] = "1"
    else:
        os.environ.pop("PSYNX_SWITCH_PROFILE_MARKERS", None)
    # Profile-guided compilation (tools/pipeline/arm64_audit.py pgo_flags): the training build
    # writes its counts on the SD card; the final build reads them from a folder here.
    if pgo == "train":
        os.environ["PSYNX_PGO"] = "generate:sdmc:/switch/psychonauts-nx/pgo"
    elif pgo:
        os.environ["PSYNX_PGO"] = "use:" + str(Path(pgo).resolve())
    else:
        os.environ.pop("PSYNX_PGO", None)
    # Link-time optimization (tools/pipeline/arm64_audit.py lto_flags): fat -O2 objects, one
    # optimizing link across the translated units and the runtime.
    if lto:
        os.environ["PSYNX_LTO"] = "1"
    else:
        os.environ.pop("PSYNX_LTO", None)
    # The whole game's Switch objects follow the same choice (cached when already current).
    subprocess.run([sys.executable, str(ROOT / "tools/pipeline/regenerate_game.py"), "--live-calls", "--output",
                    str(whole_game), "--targets", "switch", "--optimizations", "O2"], check=True,
                   capture_output=True, cwd=ROOT)
    os.environ["PSYCHONAUTS_WHOLE_GAME"] = str(whole_game.resolve())
    os.environ["PSYCHONAUTS_GAME_PROGRAM"] = "1"
    # --sound: the game's own sound engine (roadmap M6), the translated sound DLLs of a
    # tools/sound/build_dlls.py folder with Switch objects; without it, none (as before).
    if sound is not None:
        os.environ["PSYCHONAUTS_SOUND_DLLS"] = str(sound.resolve())
    else:
        os.environ.pop("PSYCHONAUTS_SOUND_DLLS", None)
    from tools.contracts.startup_fixture import get
    from tools.pipeline import function_manifest as M
    from tools.pipeline import game_state
    from tools.pipeline.arm64_audit import SWITCH_TOOLCHAIN, binary_name, switch_paths
    from tools.pipeline.automatic_startup import prepare
    from tools.validation import validate_manifest as W

    switch_paths()  # fails early without the toolchain
    if not list((whole_game / "objects").glob("unit-*-switch-O2.o")):
        raise SystemExit("no Switch objects in %s: run regenerate_game.py --live-calls --output %s "
                         "--targets switch --optimizations O2" % (whole_game, whole_game))
    # The same preparation as tools/replay/recorder.py record_many, so the program is the one
    # the replay checks on the desktop.
    profile = json.loads(profile_path.read_text())
    budgets = dict(profile["budgets"], timing_profile=profile["timing_profile"], continue_crt=True,
                   steam_profile="client-unavailable", window_profile="creation-v1", advance_mul=True,
                   engine_services=True, directory_services=True,
                   extra_roots=tuple(int(a, 0) for a in profile["extra_roots"]),
                   indirect_edges=profile["indirect_edges"])
    for key in signature(prepare).parameters:
        if key in profile and key not in budgets:
            budgets[key] = profile[key]
    contract, plan, path, code, instructions = get(1648, budgets)
    contract.config()
    case = contract.make_case(0)
    case["volume_geometry"] = contract.volume_geometry
    vector = contract.make_vector(case, 0)
    process = contract.process()
    state = game_state.write(path.parent, process, vector, contract.services(case, 0), W.K.CRT_HANDOFF)
    W.build(M.load(path), plan["group"], target="switch")
    elf = path.parent / binary_name("O2", "switch")

    out.mkdir(parents=True)
    shutil.copyfile(elf, out / "psychonauts-nx.elf")
    shutil.copyfile(str(elf) + ".map", out / "psychonauts-nx.elf.map")
    tools = SWITCH_TOOLCHAIN / "tools/bin"
    nacp = out / "psychonauts-nx.nacp"
    subprocess.run([str(tools / "nacptool"), "--create", TITLE, AUTHOR, VERSION, str(nacp)], check=True,
                   capture_output=True)
    nro = out / "psychonauts-nx.nro"
    subprocess.run([str(tools / "elf2nro"), str(out / "psychonauts-nx.elf"), str(nro), "--nacp=" + str(nacp)],
                   check=True, capture_output=True)
    names = ["psychonauts-nx.nro", "psychonauts-nx.elf", "psychonauts-nx.elf.map"]
    # No sound images go with the program: on the Switch it relocates the game folder's own
    # isactwin.dll and AudioDrv.dll at start (runtime/guest/sound_dll_fixture.h).
    (out / "SHA256SUMS").write_text("".join("%s  %s\n" % (sha256(out / n), n) for n in names))
    build_id = subprocess.run([str(SWITCH_TOOLCHAIN / "devkitA64/bin/aarch64-none-elf-readelf"), "-n",
                               str(out / "psychonauts-nx.elf")], capture_output=True, text=True).stdout
    report = dict(version=VERSION, profile=str(profile_path), profile_sha256=sha256(profile_path),
                  sound=str(sound) if sound is not None else None,
                  abi_check="full" if full_abi_check else "stack pointer only",
                  profile_markers=bool(profile_markers), pgo=str(pgo) if pgo else None, lto=bool(lto),
                  whole_game=str(whole_game), program_build=str(path.parent), game_state=state,
                  files={n: dict(sha256=sha256(out / n), bytes=(out / n).stat().st_size) for n in names},
                  build_id=[line.split(":", 1)[1].strip() for line in build_id.splitlines() if "Build ID" in line],
                  sd_layout="sdmc:/switch/psychonauts-nx/: the NRO and the game folder's contents (the "
                            "program reads the game's own sound DLLs there); log psychonauts.log there",
                  mesa=mesa_report(SWITCH_TOOLCHAIN),
                  hardware="not run")
    (out / "build.json").write_text(json.dumps(report, indent=2) + "\n")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out", type=Path)
    parser.add_argument("--whole-game", type=Path, default=Path("build/game-code/whole-game-program"))
    parser.add_argument("--profile", type=Path, default=Path("manifests/profiles/engine_frame_profile.json"))
    parser.add_argument("--full-abi-check", action="store_true",
                        help="the checked build: the translator's full per-call ABI check (slower)")
    parser.add_argument("--sound", type=Path, default=None,
                        help="a tools/sound/build_dlls.py folder with Switch objects: build with the game's sound")
    parser.add_argument("--profile-markers", action="store_true",
                        help="the profile build: function markers for profile.txt (slower)")
    parser.add_argument("--pgo-train", action="store_true",
                        help="the profile-guided training build: counts branches and calls (slower)")
    parser.add_argument("--pgo-use", type=Path, default=None,
                        help="a folder with the training build's counts (the SD card's pgo folder)")
    parser.add_argument("--lto", action="store_true",
                        help="link-time optimization across the translated units and the runtime (slower link)")
    arguments = parser.parse_args()
    if arguments.out.exists():
        parser.error("%s exists; give a new folder" % arguments.out)
    report = build(arguments.out, arguments.whole_game, arguments.profile, arguments.sound, arguments.full_abi_check,
                   arguments.profile_markers, "train" if arguments.pgo_train else arguments.pgo_use, arguments.lto)
    print(json.dumps({k: v for k, v in report.items() if k != "game_state"}, indent=1))


if __name__ == "__main__":
    main()
