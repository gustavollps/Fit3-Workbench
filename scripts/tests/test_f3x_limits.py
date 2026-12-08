"""Cross-check expanded F3X boundary against the project builder and bundler."""
import importlib.util
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TOOLKIT = Path(os.environ.get("F3X_TOOLKIT", "/opt/fit3-toolkit"))
sys.path.insert(0, str(TOOLKIT / "src/f3x"))
sys.path.insert(0, str(ROOT / "scripts"))
import f3x
from bundle_f3x import companion_check


class F3xLimitTests(unittest.TestCase):
    def setUp(self):
        self.old = f3x.MAX_IMAGE
        self.assertEqual(self.old, 0x8000)
        f3x.MAX_IMAGE = 0x20000
        self.addCleanup(setattr, f3x, "MAX_IMAGE", self.old)

    def test_largest_file_and_relocation_above_previous_limit(self):
        image = bytes(0x20000)
        # 8192 bytes of varints, including one relocation beyond the old image limit.
        relocs = [0] * 8189 + [0x10000]
        data = f3x.pack("Large", image, 0, relocs, bytes(f3x.ICON_SIZE))
        self.assertEqual(141440, len(data))
        self.assertLess(len(data), 144 * 1024)
        self.assertEqual(0x10000, f3x.parse(data)["relocs"][-1])
        self.assertEqual("Large", companion_check(data))
        with tempfile.NamedTemporaryFile(suffix=".f3x") as out:
            out.write(data); out.flush()
            env = dict(os.environ, F3X_TOOLKIT=str(TOOLKIT))
            subprocess.run([sys.executable, "-I", str(ROOT / "watch/f3x_builder.py"), "--check", out.name], env=env, check=True, capture_output=True)

    def test_packer_and_bundle_reject_image_above_limit(self):
        with self.assertRaises(f3x.Error):
            f3x.pack("Too large", bytes(0x20004), 0, [], bytes(f3x.ICON_SIZE))
        data = bytearray(f3x.pack("Large", bytes(0x20000), 0, [], bytes(f3x.ICON_SIZE)))
        data[12:16] = (0x20004).to_bytes(4, "little")
        with self.assertRaises(AssertionError): companion_check(data)


if __name__ == "__main__": unittest.main()
