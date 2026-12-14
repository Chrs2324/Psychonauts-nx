"""The persistent shader cache file (runtime/d3d9/shader_store.c), started over and over as the
game is: what is kept is read back at the next start, a later item replaces an earlier one, and
the file only ever grows: bytes once written are never changed or cut, damage loses one item
only, and a file of another format is left exactly as it was (tests/recomp/shader_store_probe.c)."""
import os
import subprocess
import unittest
from pathlib import Path

from tools.pipeline.arm64_audit import target_settings

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/fixtures/shader-store"


def key_of(n):
    """shader_store_probe.c's key_of."""
    mask = (1 << 64) - 1
    x = (n * 0x9E3779B97F4A7C15 + 1) & mask
    key = bytearray()
    for _ in range(16):
        x ^= x >> 29
        x = (x * 0xBF58476D1CE4E5B9) & mask
        key.append(x >> 56)
    return bytes(key) + n.to_bytes(4, "little")


class ShaderStore(unittest.TestCase):
    def build(self, target, opt):
        cc, flags, ld, runner = target_settings(target)
        binary = OUT / (target + "-" + opt)
        cmd = [cc, *flags, "-" + opt, "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Werror",
               str(ROOT / "tests/recomp/shader_store_probe.c"), str(ROOT / "runtime/d3d9/shader_store.c"),
               *ld, "-pthread", "-o", str(binary)]
        p = subprocess.run(cmd, capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        return [*runner, str(binary)]

    def start(self, probe, path, step):
        before = path.read_bytes() if path.exists() else b""
        p = subprocess.run([*probe, str(path), step], capture_output=True, text=True, timeout=60)
        self.assertEqual(p.returncode, 0, "%s: exit %d\n%s" % (step, p.returncode, p.stdout + p.stderr))
        after = path.read_bytes() if path.exists() else b""
        # Nothing written earlier is changed or removed.
        self.assertGreaterEqual(len(after), len(before), step)
        self.assertEqual(after[:len(before)], before, step)
        return p.stderr

    def test_kept_between_starts(self):
        OUT.mkdir(parents=True, exist_ok=True)
        targets = ("native", "aarch64") if os.environ.get("PSYCHONAUTS_RUN_ARM64_TESTS") == "1" else ("native",)
        for target in targets:
            for opt in ("O0", "O2"):
                with self.subTest(target=target, opt=opt):
                    probe = self.build(target, opt)
                    path = OUT / ("store-%s-%s.bin" % (target, opt))
                    if path.exists():
                        path.unlink()  # the test's own file from an earlier run
                    self.start(probe, path, "first")
                    self.assertEqual(path.read_bytes()[:8], b"PSNXSHD1")
                    self.start(probe, path, "second")
                    log = self.start(probe, path, "third")
                    self.assertIn("319 items", log)

                    # Switched off while writing: the file ends inside its last record (item 319).
                    data = path.read_bytes()
                    last = data.rfind(key_of(319))
                    self.assertGreater(last, 0)
                    path.write_bytes(data[:last + 20 + 101])  # off the 8-byte grid too
                    log = self.start(probe, path, "after-cut")
                    self.assertIn("damaged bytes passed over", log)
                    self.assertEqual(len(path.read_bytes()) % 8, 0)
                    self.start(probe, path, "after-more")

                    # One byte changed in the middle of item 200's data: that item only is lost.
                    data = bytearray(path.read_bytes())
                    at = data.find(key_of(200))
                    self.assertEqual(data.find(key_of(200), at + 1), -1)
                    data[at + 20 + 4 + 8 + 50] ^= 0x40  # past the key, zero and check: in the data
                    path.write_bytes(bytes(data))
                    self.start(probe, path, "after-flip")

                    # Not a shader cache of this format: left exactly as it is.
                    other = OUT / ("other-%s-%s.bin" % (target, opt))
                    other.write_bytes(b"PSNXSHD0" + bytes(range(256)) * 4)
                    before = other.read_bytes()
                    log = self.start(probe, other, "foreign")
                    self.assertIn("left untouched", log)
                    self.assertEqual(other.read_bytes(), before)


if __name__ == "__main__":
    unittest.main()
