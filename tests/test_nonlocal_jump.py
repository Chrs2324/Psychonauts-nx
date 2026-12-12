"""runtime/guest/nonlocal_jump.h: the game's longjmp unwinds native frames and restores the
registers _setjmp3 saved, and refuses every case it cannot do exactly."""
import re
import subprocess
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

from tools.pipeline.arm64_audit import ToolchainUnavailable, target_settings
from tools.pipeline.regenerate_game import script_stack_retirement, setjmp_frames

ROOT = Path(__file__).resolve().parents[1]


class NonlocalJump(unittest.TestCase):
    def test_generated_returns_keep_the_function_symbol(self):
        body = ("void sub_00401000(void) {\n"
                "    if (setjmp(*recomp_setjmp_slot(MEM32(esp)))) return;\n"
                "    return;\n}\n")
        translated = setjmp_frames(body)
        self.assertEqual(re.search(r"void\s+(\w+)\(void\)", translated)[1], "sub_00401000")
        self.assertEqual(translated.count("recomp_setjmp_leave(); return;"), 2)
        self.assertEqual(setjmp_frames(translated), translated)

    def test_script_stack_retirement_follows_verified_store(self):
        lines = ["MEM32(eax + 0x4C) = 0;"]
        reset = SimpleNamespace(address=0x005CA895, bytes_hex="c7404c00000000")
        result = script_stack_retirement(reset, lines)
        self.assertEqual(result[0], lines[0])
        self.assertIn("recomp_script_stack_retired(MEM32(eax + 0x50u), MEM32(eax + 0x54u))", result[-1])
        reset.bytes_hex = "c7404c01000000"
        with self.assertRaises(ValueError):
            script_stack_retirement(reset, lines)

    def run_probe(self, target, optimization):
        try:
            compiler, cflags, ldflags, runner = target_settings(target)
        except ToolchainUnavailable as missing:
            self.skipTest(str(missing))
        with tempfile.TemporaryDirectory() as folder:
            binary = Path(folder) / "probe"
            subprocess.run([compiler, *cflags, "-std=gnu11", "-" + optimization, "-Wall", "-Wextra", "-Werror",
                            "-Wno-unused-function", str(ROOT / "tests/recomp/nonlocal_jump_probe.c"), *ldflags,
                            "-o", str(binary)], check=True)
            done = subprocess.run([*runner, str(binary)], capture_output=True, text=True, timeout=60)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertIn("nonlocal jump passed", done.stdout)

    def test_native_O0(self):
        self.run_probe("native", "O0")

    def test_native_O2(self):
        self.run_probe("native", "O2")

    def test_arm64_O0(self):
        self.run_probe("aarch64", "O0")

    def test_arm64_O2(self):
        self.run_probe("aarch64", "O2")


if __name__ == "__main__":
    unittest.main()
