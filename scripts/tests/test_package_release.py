import hashlib
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock
import zipfile


SCRIPTS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SCRIPTS))
spec = importlib.util.spec_from_file_location("package_release", SCRIPTS / "package-release.py")
release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(release)


class ReleasePackagingTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.bundle = self.root / "android/app/build-f3x/assets/f3x"
        self.bundle.mkdir(parents=True)
        entries = []
        for i in range(13):
            name, data = f"app{i}.f3x", f"app {i}".encode()
            (self.bundle / name).write_bytes(data)
            entries.append({"file": name, "name": f"App {i}", "kind": "app", "size": len(data), "sha256": hashlib.sha256(data).hexdigest()})
        entries.append({"file": "probe.f3x", "name": "Probe", "kind": "test", "bundled": False})
        (self.bundle / "index.json").write_text(json.dumps({"apps": entries}))
        self.apk = self.root / "input.apk"
        with zipfile.ZipFile(self.apk, "w") as archive:
            archive.writestr("classes.dex", b"fixture")
        self.stock, self.custom = self.root / "stock.bin", self.root / "custom.bin"
        self.stock.write_bytes(b"stock fixture")
        self.custom.write_bytes(b"custom fixture")
        with zipfile.ZipFile(self.apk, "a") as archive:
            archive.writestr("assets/firmware/stock-aza3.bin", self.stock.read_bytes())
            archive.writestr("assets/firmware/fit3-firmware-v1.3.bin", self.custom.read_bytes())
        pins = {"stock-aza3.bin": hashlib.sha256(self.stock.read_bytes()).hexdigest(),
                "fit3-firmware-v1.3.bin": hashlib.sha256(self.custom.read_bytes()).hexdigest()}
        patcher = mock.patch.object(release, "FIRMWARE", pins)
        patcher.start(); self.addCleanup(patcher.stop)
        catalog = self.root / "android/app/src/main/java/dev/fit3/home/FirmwarePackage.kt"
        catalog.parent.mkdir(parents=True)
        catalog.write_text("\n".join(f'Entry("{name}", "{digest}", 0)' for name, digest in pins.items()))
        for name in ("guide.md", "notes.md", "LICENSE", "NOTICE"):
            (self.root / name).write_text(name)
        for name, text in (
            ("android/app/src/main/cpp/libsbc/LICENSE", "Complete libsbc license fixture"),
            ("watch/codec-study/third_party/opus-1.6.1/COPYING", "Complete Opus license fixture"),
            ("watch/third_party/tjpgd/tjpgd.c", "/* TJpgDec license fixture */\nint excluded_source;"),
        ):
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        self.output = self.root / "release"
        verifier = mock.patch.object(release, "verify_bundle", return_value=13)
        self.verifier = verifier.start(); self.addCleanup(verifier.stop)
        commands = mock.patch.object(release.subprocess, "check_output", side_effect=["a" * 40 + "\n", ""])
        commands.start(); self.addCleanup(commands.stop)

    def package(self):
        return release.package(self.apk, self.stock, self.custom, self.output,
                               self.root / "guide.md", self.root / "notes.md", root=self.root)

    def test_package_contains_only_public_apps_and_exact_verified_files(self):
        manifest = self.package()
        self.assertFalse(manifest["source_dirty"])
        self.assertEqual(13, manifest["band_app_count"])
        self.verifier.assert_called_once_with(self.apk, self.bundle, self.root / "build/f3x-stage")
        with zipfile.ZipFile(self.output / (release.STEM + ".zip")) as archive:
            expected = {release.STEM + ".apk", "START-HERE.md", "RELEASE-NOTES.md", "LICENSE", "NOTICE", "THIRD-PARTY-LICENSES.txt", "manifest.json", "SHA256SUMS",
                        "firmware/stock-aza3.bin", "firmware/fit3-firmware-v1.3.bin", "band-apps/index.json", "band-apps/apk-index.json"}
            expected.update(f"band-apps/app{i}.f3x" for i in range(13))
            self.assertEqual(expected, set(archive.namelist()))
            self.assertIsNone(archive.testzip())
            self.assertEqual(13, len(json.loads(archive.read("band-apps/index.json"))["apps"]))
            self.assertEqual(14, len(json.loads(archive.read("band-apps/apk-index.json"))["apps"]))
            licenses = archive.read("THIRD-PARTY-LICENSES.txt").decode()
            for expected_license in ("Complete libsbc license fixture", "Complete Opus license fixture", "/* TJpgDec license fixture */", "fit3-toolkit"):
                self.assertIn(expected_license, licenses)
            self.assertNotIn("excluded_source", licenses)
            for line in archive.read("SHA256SUMS").decode().splitlines():
                digest, name = line.split("  ", 1)
                self.assertEqual(digest, hashlib.sha256(archive.read(name)).hexdigest())
        for line in (self.output / "SHA256SUMS").read_text().splitlines():
            digest, name = line.split("  ", 1)
            self.assertEqual(digest, hashlib.sha256((self.output / name).read_bytes()).hexdigest())

    def test_modified_firmware_rejected_without_output(self):
        self.custom.write_bytes(b"tampered")
        with self.assertRaisesRegex(ValueError, "firmware SHA-256 mismatch"):
            self.package()
        self.assertFalse(self.output.exists())

    def test_wrong_apk_rejected_without_output(self):
        self.verifier.side_effect = ValueError("APK contains a stale or changed band app")
        with self.assertRaisesRegex(ValueError, "stale or changed"):
            self.package()
        self.assertFalse(self.output.exists())

    def test_catalogue_pin_change_requires_review(self):
        catalog = self.root / "android/app/src/main/java/dev/fit3/home/FirmwarePackage.kt"
        catalog.write_text(catalog.read_text().replace(release.FIRMWARE["stock-aza3.bin"], "0" * 64))
        with self.assertRaisesRegex(ValueError, "catalogue changed"):
            self.package()
        self.assertFalse(self.output.exists())

    def test_changed_public_app_bytes_rejected(self):
        (self.bundle / "app0.f3x").write_bytes(b"changed after verification")
        with self.assertRaisesRegex(ValueError, "band app changed"):
            self.package()
        self.assertFalse(self.output.exists())

    def test_existing_output_is_never_overwritten(self):
        self.output.mkdir()
        (self.output / "keep").write_text("existing")
        with self.assertRaisesRegex(ValueError, "already exists"):
            self.package()
        self.assertEqual("existing", (self.output / "keep").read_text())

    def test_private_provisioning_and_unlisted_firmware_assets_rejected(self):
        for filename, message in (("assets/fit3_tuya_cloud.json", "private Tuya"), ("assets/firmware/stock.bin", "unexpected embedded firmware")):
            with self.subTest(filename=filename):
                with zipfile.ZipFile(self.apk, "w") as archive:
                    archive.writestr(filename, b"private")
                with self.assertRaisesRegex(ValueError, message):
                    self.package()
                self.assertFalse(self.output.exists())

    def test_missing_embedded_firmware_rejected(self):
        with zipfile.ZipFile(self.apk, "w") as archive:
            archive.writestr("assets/firmware/stock-aza3.bin", self.stock.read_bytes())
        with self.assertRaisesRegex(ValueError, "missing, duplicate or unexpected embedded firmware"):
            self.package()
        self.assertFalse(self.output.exists())

    def test_tampered_embedded_firmware_rejected(self):
        with zipfile.ZipFile(self.apk, "w") as archive:
            archive.writestr("assets/firmware/stock-aza3.bin", self.stock.read_bytes())
            archive.writestr("assets/firmware/fit3-firmware-v1.3.bin", b"tampered")
        with self.assertRaisesRegex(ValueError, "embedded firmware differs"):
            self.package()
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
