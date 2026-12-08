#!/usr/bin/env python3
"""Single-app builds should not build or overwrite any other app."""
import runpy
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
PIN = "c9ecea8a3278553c3e768d648dc090fc4725de4f"


class SingleBuildTest(unittest.TestCase):
    def test_each_repo_app_builds_once_to_requested_path(self):
        # The bundle owns the set of repository apps; toolkit demos have a separate builder.
        sys.path.insert(0, str(ROOT / "scripts"))
        try:
            from bundle_f3x import REPO_APPS
        finally:
            sys.path.pop(0)
        with tempfile.TemporaryDirectory() as tmp:
            for stem, _kind in REPO_APPS:
                with self.subTest(stem=stem):
                    out = Path(tmp) / stem / (stem + ".f3x")
                    calls = []
                    argv = [str(ROOT / "watch/build.py"), "--toolkit", str(ROOT / ".research/fit3-toolkit"),
                            "--only", stem, "--single-out", str(out)]
                    with patch.object(sys, "argv", argv), patch.object(subprocess, "check_output", return_value=PIN), \
                         patch.object(subprocess, "run", side_effect=lambda cmd, **kw: calls.append(cmd)):
                        runpy.run_path(str(ROOT / "watch/build.py"), run_name="__main__")
                    self.assertEqual(len(calls), 2)
                    self.assertIn(str(out), calls[0])
                    self.assertIn(str(out), calls[1])
                    self.assertIn("--check", calls[1])
                    self.assertTrue(all(p.suffix == ".png" for p in out.parent.iterdir()))


if __name__ == "__main__":
    unittest.main()
