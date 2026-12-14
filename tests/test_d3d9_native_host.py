"""The in-process graphics host (runtime/d3d9/d3d9_host.c), with and without a GPU."""
import json
import os
import shutil
import subprocess
import unittest
from pathlib import Path

from tools.graphics.native_host import SHADER_SOURCES, host_sources, sdl_flags

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/test-work/native-host"
PROBE = ROOT / "tests/recomp/d3d9_native_host_probe.c"


def run(command, **options):
    done = subprocess.run([str(c) for c in command], capture_output=True, text=True, **options)
    if done.returncode:
        raise AssertionError("%s\n%s%s" % (" ".join(map(str, command)), done.stdout, done.stderr))
    return done.stdout


def build(gpu, optimization="O2", defines=()):
    """Compile the probe against the host. Returns the binary."""
    folder = OUT / (("gpu" if gpu else "none") + "".join("-" + d.lower() for d in defines))
    folder.mkdir(parents=True, exist_ok=True)
    c_flags = ["-std=c11", "-" + optimization, "-Wall", "-Wextra", "-Werror", "-I", ROOT / "runtime/d3d9"]
    objects = []
    for source in [PROBE, *host_sources(gpu)]:
        target = folder / (source.stem + ".o")
        if source.suffix == ".cpp":
            run(["g++", "-std=c++17", "-" + optimization, "-fno-fast-math", "-ffp-contract=off", "-c", source, "-o", target])
        else:
            extra = (sdl_flags()[0] if gpu else ["-DPSYCH_D3D9_NO_GPU"]) + ["-D" + d for d in defines]
            run(["gcc", *c_flags, *extra, "-c", source, "-o", target])
        objects.append(target)
    binary = folder / "probe"
    linker = "g++" if gpu else "gcc"
    run([linker, *objects, *(sdl_flags()[1] if gpu else []), "-lpthread", "-lm", "-o", binary])
    return binary


class NativeGraphicsHost(unittest.TestCase):
    def test_requests_without_a_gpu(self):
        self.assertEqual(run([build(False)], timeout=30).strip(), "passed gpu=0")

    @unittest.skipUnless(shutil.which("sdl2-config") and os.environ.get("DISPLAY"), "needs SDL2 and a display")
    def test_requests_on_real_opengl(self):
        frames = OUT / "frames"
        if frames.exists():
            shutil.rmtree(frames)
        frames.mkdir(parents=True)
        environment = dict(os.environ, PSYCHONAUTS_WINDOW_HIDDEN="1", PSYNX_FRAME_DIR=str(frames))
        self.assertEqual(run([build(True)], timeout=60, env=environment).strip(), "passed gpu=1")
        # The presented frame: black, with the white block the probe cleared at (10, 20), 30x40.
        header, pixels = (frames / "frame-000000.ppm").read_bytes().split(b"\n255\n", 1)
        self.assertEqual(header, b"P6\n640 480")
        self.assertEqual(len(pixels), 640 * 480 * 3)

        def pixel(x, y):
            return tuple(pixels[(y * 640 + x) * 3:(y * 640 + x) * 3 + 3])

        self.assertEqual([pixel(10, 20), pixel(39, 59), pixel(25, 40)], [(255, 255, 255)] * 3)
        self.assertEqual([pixel(9, 20), pixel(10, 19), pixel(40, 59), pixel(39, 60), pixel(0, 0), pixel(639, 479)],
                         [(0, 0, 0)] * 6)

        # Frame 1, drawn: texture quadrants red, green / blue, white times yellow; texture row 0 at
        # the top. Of the two black triangles only the clockwise one (right) is drawn.
        header, pixels = (frames / "frame-000001.ppm").read_bytes().split(b"\n255\n", 1)
        self.assertEqual(header, b"P6\n640 480")
        self.assertEqual({"top left": pixel(40, 30), "top right": pixel(600, 30), "bottom left": pixel(100, 400),
                          "bottom right": pixel(540, 400), "culled": pixel(128, 96), "drawn": pixel(448, 96),
                          "corner": pixel(0, 0), "far corner": pixel(639, 479)},
                         {"top left": (255, 0, 0), "top right": (0, 255, 0), "bottom left": (0, 0, 0),
                          "bottom right": (255, 255, 0), "culled": (255, 0, 0), "drawn": (0, 0, 0),
                          "corner": (255, 0, 0), "far corner": (255, 255, 0)})

        # Frame 2, a cube texture through the ps_1_1 shader: left the top of +X; right the bottom
        # of +Y (Direct3D's face layout, rows top first), drawn over in black by a coplanar draw
        # that passes the "less" depth test only through its depth bias.
        header, pixels = (frames / "frame-000002.ppm").read_bytes().split(b"\n255\n", 1)
        self.assertEqual({"left": pixel(160, 240), "right": pixel(480, 240)},
                         {"left": (255, 0, 0), "right": (0, 0, 0)})

        # Frame 3, the frame-1 quad through the fixed-function stages: the same colours.
        header, pixels = (frames / "frame-000003.ppm").read_bytes().split(b"\n255\n", 1)
        self.assertEqual({"top left": pixel(40, 30), "top right": pixel(600, 30), "bottom left": pixel(100, 400),
                          "bottom right": pixel(540, 400)},
                         {"top left": (255, 0, 0), "top right": (0, 255, 0), "bottom left": (0, 0, 0),
                          "bottom right": (255, 255, 0)})

    @unittest.skipUnless(shutil.which("sdl2-config") and os.environ.get("DISPLAY"), "needs SDL2 and a display")
    def test_threaded_queue_orders_presents_and_reports_async_errors(self):
        frames = OUT / "queue-frames"
        frames.mkdir(parents=True, exist_ok=True)
        environment = dict(os.environ, PSYCHONAUTS_WINDOW_HIDDEN="1", PSYNX_FRAME_DIR=str(frames),
                           PSYNX_RENDER_THREAD="1")
        self.assertEqual(run([build(True), "--render-queue"], timeout=60, env=environment).strip(),
                         "passed threaded queue")
        expected = b"P6\n64 48\n255\n" + bytes((0x20, 0x60, 0xa0)) * (64 * 48)
        for number in (0, 1):
            self.assertEqual((frames / f"frame-{number:06d}.ppm").read_bytes(), expected)

    @unittest.skipUnless(shutil.which("sdl2-config") and os.environ.get("DISPLAY"), "needs SDL2 and a display")
    def test_full_program_and_fixed_function_tables_reuse_rows(self):
        # A long session keeps adding linked programs (shaders are never freed); a full
        # table must reuse a row, not stop the game. Two-row tables reach that quickly.
        frames = OUT / "budget-frames"
        if frames.exists():
            shutil.rmtree(frames)
        frames.mkdir(parents=True)
        environment = dict(os.environ, PSYCHONAUTS_WINDOW_HIDDEN="1", PSYNX_FRAME_DIR=str(frames))
        binary = build(True, defines=("PROGRAM_LIMIT=2u", "FFP_LIMIT=2u"))
        self.assertEqual(run([binary, "--budgets"], timeout=60, env=environment).strip(), "passed budgets")
        frame = [(frames / f"frame-{n:06d}.ppm").read_bytes() for n in range(8)]
        self.assertEqual(frame[3], frame[0])  # the first shader pair, relinked after eviction
        self.assertEqual(frame[7], frame[4])  # the first fixed-function setup, made again
        self.assertNotEqual(frame[5], frame[4])  # SELECTARG1 differs from MODULATE
        self.assertNotEqual(len(set(frame[0][15:])), 1)

    @unittest.skipUnless(shutil.which("sdl2-config") and os.environ.get("DISPLAY"), "needs SDL2 and a display")
    def test_uniform_ring_wraps_without_new_storage(self):
        # Up to 0.5.9-test3 the uniform ring was orphaned at every wrap, a fresh driver allocation
        # each time, until one failed after minutes of play on the Switch (issue #4). The
        # ring is now reused behind fences. With 64 KiB segments (512 KiB in all) the probe's
        # 48,000 draws, 4 KiB of vertex constants for each of the 24,000 that change, lap it
        # about 190 times; the last frame must still have each cell's colour of the last pass.
        binary = build(True, defines=("UNIFORM_SEGMENT_BYTES=65536u",))

        def colour(cell, rendering_pass):
            k = cell // 2
            return ((k * 37 + rendering_pass * 11) & 255, (k * 91 + rendering_pass * 3) & 255,
                    (k * 53 + rendering_pass * 7 + 128) & 255)

        for threaded in ("0", "1"):
            with self.subTest(render_thread=threaded):
                frames = OUT / f"uniform-ring-frames-{threaded}"
                if frames.exists():
                    shutil.rmtree(frames)
                frames.mkdir(parents=True)
                environment = dict(os.environ, PSYCHONAUTS_WINDOW_HIDDEN="1", PSYNX_FRAME_DIR=str(frames),
                                   PSYNX_RENDER_THREAD=threaded)
                self.assertEqual(run([binary, "--uniform-ring"], timeout=120, env=environment).strip(),
                                 "passed uniform ring")
                header, pixels = (frames / "frame-000009.ppm").read_bytes().split(b"\n255\n", 1)
                self.assertEqual(header, b"P6\n64 48")
                # Every pixel: a block left bound to a rewritten range shows as a shifted or
                # recoloured cell (the half-pixel offset shares the vertex block).
                got = {(x, y): tuple(pixels[(y * 64 + x) * 3:][:3]) for y in range(48) for x in range(64)}
                wrong = {p: c for p, c in got.items() if c != colour(p[1] // 8 * 8 + p[0] // 8, 999)}
                self.assertEqual(len(wrong), 0, sorted(wrong.items())[:8])

    @unittest.skipUnless(shutil.which("g++"), "needs g++")
    def test_glsl_matches_the_python_translation(self):
        """The C++ OpenGL adjustments give the same text as tools/graphics/d3d9_shader.py."""
        from tools.graphics.d3d9_shader import translate
        from tools.graphics.shader_contract import bytecode
        self.assertTrue(all(source.exists() for source in SHADER_SOURCES))
        binary = build(True)
        reference = json.loads((ROOT / "manifests/windows/sm2_windows_reference.json").read_text())
        shaders = [bytecode(case[stage]) for case in reference["cases"] for stage in ("vs", "ps")]
        self.assertGreater(len(shaders), 20)
        sample = OUT / "sample.bin"
        compared = 0
        for code in dict.fromkeys(shaders):
            try:
                expected = translate(code).source.decode()
            except ValueError:
                continue
            sample.write_bytes(code)
            self.assertEqual(run([binary, "--glsl", sample], timeout=30), expected)
            compared += 1
        self.assertGreater(compared, 20)


if __name__ == "__main__":
    unittest.main()
