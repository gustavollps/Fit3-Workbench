import hashlib
import importlib.util
import json
import os
import subprocess
from pathlib import Path
import runpy
import sys
import tempfile
import unittest
from unittest import mock
import warnings
import zipfile

SCRIPTS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SCRIPTS))
spec = importlib.util.spec_from_file_location("verify_f3x_bundle", SCRIPTS / "verify-f3x-bundle.py")
verifier = importlib.util.module_from_spec(spec)
spec.loader.exec_module(verifier)


class VersionRegistryTests(unittest.TestCase):
    def test_new_bytes_get_the_next_version_and_known_bytes_keep_theirs(self):
        from bundle_f3x import register
        reg = {}
        self.assertEqual("1.0", register(reg, "Map", "a" * 64))
        self.assertEqual("1.0", register(reg, "Map", "a" * 64))            # same bytes: same version, nothing appended
        self.assertEqual("1.1", register(reg, "Map", "b" * 64))
        self.assertEqual("1.0", register(reg, "Map", "a" * 64))            # going back to older bytes keeps the old version
        self.assertEqual("1.0", register(reg, "Dice", "a" * 64))           # versions are per app
        self.assertEqual([{"version": "1.0", "sha256": "a" * 64}, {"version": "1.1", "sha256": "b" * 64}], reg["Map"])

    def test_the_committed_registry_covers_every_app_in_the_bundle_index(self):
        registry = json.loads((SCRIPTS.parent / "watch/app-versions.json").read_text())
        for builds in registry.values():
            self.assertEqual([f"1.{i}" for i in range(len(builds))], [b["version"] for b in builds])
            self.assertEqual(len({b["sha256"] for b in builds}), len(builds))


class BundleTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.bundle = self.root / "bundle"
        self.stage = self.root / "stage"
        self.bundle.mkdir(); self.stage.mkdir()
        self.files = {"map.f3x": b"F3X1new map", "todo.f3x": b"F3X1new todo"}
        self.index = {"apps": [{"file": name, "name": name, "kind": "app", "size": len(data),
                                "sha256": hashlib.sha256(data).hexdigest()} for name, data in self.files.items()]}
        self.index_data = json.dumps(self.index).encode()
        (self.bundle / "index.json").write_bytes(self.index_data)
        for name, data in self.files.items():
            (self.bundle / name).write_bytes(data)
            (self.stage / name).write_bytes(data)
        self.apk = self.root / "companion.apk"
        self.write_apk()

    def add_unbundled(self, data=b"F3X1probe"):
        """A catalogued test app: in the index and the stage, not in the bundle directory or the APK."""
        entry = {"file": "probe.f3x", "name": "probe", "kind": "test", "bundled": False, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        self.index["apps"].append(entry)
        self.index_data = json.dumps(self.index).encode()
        (self.bundle / "index.json").write_bytes(self.index_data)
        (self.stage / "probe.f3x").write_bytes(data)
        self.icon = data[64:64 + 2112]
        (self.bundle / "icons").mkdir(exist_ok=True)
        (self.bundle / "icons" / "probe.icon").write_bytes(self.icon)
        self.write_apk()

    def write_apk(self, files=None, index=None, duplicate=False):
        with zipfile.ZipFile(self.apk, "w") as archive:
            archive.writestr("assets/f3x/index.json", self.index_data if index is None else index)
            for name, data in (self.files if files is None else files).items():
                archive.writestr("assets/f3x/" + name, data)
            if hasattr(self, "icon"):
                archive.writestr("assets/f3x/icons/probe.icon", self.icon)
            if duplicate:
                with warnings.catch_warnings():
                    warnings.simplefilter("ignore", UserWarning)
                    archive.writestr("assets/f3x/map.f3x", self.files["map.f3x"])

    def verify(self, **kwargs):
        return verifier.verify(self.apk, self.bundle, expected_files=set(self.files), stage_dir=self.stage, **kwargs)

    def test_complete_fresh_bundle_and_requested_app_pass(self):
        self.assertEqual(2, self.verify(app=self.stage / "map.f3x"))

    def verify_all(self, **kwargs):
        return verifier.verify(self.apk, self.bundle, expected_files=set(self.files) | {"probe.f3x"}, stage_dir=self.stage, **kwargs)

    def test_unbundled_test_app_is_verified_against_the_stage_only(self):
        self.add_unbundled()
        self.assertEqual(2, self.verify_all())
        (self.stage / "probe.f3x").write_bytes(b"F3X1newer probe")
        with self.assertRaisesRegex(ValueError, "index entry differs from freshly built"):
            self.verify_all()

    def test_unbundled_app_must_not_be_in_the_apk_or_bundle_directory(self):
        self.add_unbundled()
        self.write_apk(files={**self.files, "probe.f3x": b"F3X1probe"})
        with self.assertRaisesRegex(ValueError, "missing, duplicate or unexpected"):
            self.verify_all()
        self.write_apk()
        (self.bundle / "probe.f3x").write_bytes(b"F3X1probe")
        with self.assertRaisesRegex(ValueError, "missing or unexpected files"):
            self.verify_all()

    def test_icon_asset_must_equal_the_stage_slice(self):
        self.add_unbundled(b"F3X1probe" + bytes(range(256)) * 9)
        self.assertEqual(2, self.verify_all())
        (self.bundle / "icons" / "probe.icon").write_bytes(b"x" * 2112)
        with self.assertRaisesRegex(ValueError, "icon asset differs"):
            self.verify_all()
        (self.bundle / "icons" / "probe.icon").write_bytes(self.icon)
        self.write_apk(files=self.files)
        self.icon = b"stale"
        self.write_apk()
        with self.assertRaisesRegex(ValueError, "stale or changed icon"):
            self.verify_all()

    def test_a_test_app_cannot_be_the_requested_bundled_app(self):
        self.add_unbundled()
        with self.assertRaisesRegex(ValueError, "not identical"):
            self.verify_all(app=self.stage / "probe.f3x")

    def test_only_test_apps_may_be_unbundled(self):
        self.index["apps"][0]["bundled"] = False
        (self.bundle / "index.json").write_text(json.dumps(self.index))
        with self.assertRaisesRegex(ValueError, "exactly the test apps"):
            self.verify()

    def test_bundle_policy_leaves_only_test_apps_out(self):
        from bundle_f3x import REPO_APPS, is_bundled
        self.assertFalse(is_bundled("test")); self.assertTrue(is_bundled("app"))
        self.assertTrue(any(k == "test" for _, k in REPO_APPS))

    def test_stale_apk_app_is_rejected(self):
        self.write_apk(files={**self.files, "map.f3x": b"F3X1old map"})
        with self.assertRaisesRegex(ValueError, "stale or changed"):
            self.verify()

    def test_missing_extra_and_duplicate_assets_are_rejected(self):
        for files, duplicate in [({"map.f3x": self.files["map.f3x"]}, False),
                                 ({**self.files, "old.f3x": b"old"}, False), (self.files, True)]:
            with self.subTest(files=list(files), duplicate=duplicate):
                self.write_apk(files=files, duplicate=duplicate)
                with self.assertRaisesRegex(ValueError, "missing, duplicate or unexpected"):
                    self.verify()

    def test_old_index_is_rejected(self):
        self.write_apk(index=b'{"apps": []}')
        with self.assertRaisesRegex(ValueError, "index differs"):
            self.verify()

    def test_partial_bundle_cannot_hide_missing_app(self):
        self.index["apps"].pop()
        (self.bundle / "index.json").write_text(json.dumps(self.index))
        with self.assertRaisesRegex(ValueError, "exactly all expected"):
            self.verify()

    def test_corrupted_disk_bundle_and_outdated_stage_are_rejected(self):
        (self.bundle / "map.f3x").write_bytes(b"corrupted")
        with self.assertRaisesRegex(ValueError, "size/hash mismatch"):
            self.verify()
        (self.bundle / "map.f3x").write_bytes(self.files["map.f3x"])
        (self.stage / "map.f3x").write_bytes(b"newer build")
        with self.assertRaisesRegex(ValueError, "freshly built app"):
            self.verify()

    def test_requested_old_band_binary_is_rejected(self):
        old = self.root / "old.f3x"
        old.write_bytes(b"F3X1old map")
        with self.assertRaisesRegex(ValueError, "not identical"):
            self.verify(app=old)

    def test_non_list_index_is_rejected(self):
        (self.bundle / "index.json").write_text('{"apps": {}}')
        with self.assertRaisesRegex(ValueError, "no apps"):
            self.verify()

    def test_companion_validation_failure_never_reaches_adb(self):
        scripts = self.root / "scripts"
        scripts.mkdir()
        (scripts / "install-companion").write_bytes((SCRIPTS / "install-companion").read_bytes())
        build = scripts / "build-personal-apk"
        build.write_text("#!/bin/sh\nexit 0\n")
        build.chmod(0o755)
        (scripts / "verify-f3x-bundle.py").write_text("raise SystemExit(1)\n")
        fake_bin = self.root / "bin"
        fake_bin.mkdir()
        marker = self.root / "adb-called"
        adb = fake_bin / "adb"
        adb.write_text("#!/bin/sh\ntouch '" + str(marker) + "'\nexit 99\n")
        adb.chmod(0o755)
        result = subprocess.run(["bash", str(scripts / "install-companion"), "-s", "test-device"],
            env={**os.environ, "PATH": str(fake_bin) + os.pathsep + os.environ["PATH"]}, capture_output=True, text=True)
        self.assertEqual(1, result.returncode)
        self.assertFalse(marker.exists(), "installer contacted adb despite failed bundle verification")

    def test_band_install_failure_stops_before_phone_access(self):
        module = runpy.run_path(str(SCRIPTS / "band-install"))
        main = module["main"]
        with mock.patch.object(module["Adb"], "run", side_effect=AssertionError("phone accessed")), \
             mock.patch.object(module["subprocess"], "run", return_value=mock.Mock(returncode=1)) as run:
            result = main(["--background", "--companion-apk", str(self.apk), "install", str(self.stage / "map.f3x")])
        self.assertEqual(1, result)
        self.assertIn("--app", run.call_args.args[0])

    def test_band_install_storage_sends_a_read_only_task(self):
        module = runpy.run_path(str(SCRIPTS / "band-install"))
        main = module["main"]
        sent = []
        def fake_send(adb, action, extras, data, foreground):
            sent.append((action, extras, data)); return "task1"
        with mock.patch.dict(main.__globals__, {"send": fake_send, "wait": lambda *a: 0, "end_session": lambda *a: None}), \
             mock.patch.object(module["Adb"], "run", side_effect=AssertionError("raw adb call")):
            result = main(["--background", "storage"])
        self.assertEqual(0, result)
        self.assertEqual([("STORAGE", [], None)], sent)
        self.assertIn("storage", module["__doc__"])


if __name__ == "__main__":
    unittest.main()
