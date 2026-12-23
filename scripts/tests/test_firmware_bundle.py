import hashlib
import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest import mock
import warnings
import zipfile

SCRIPTS = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("bundle_firmware", SCRIPTS / "bundle-firmware.py")
firmware = importlib.util.module_from_spec(spec)
spec.loader.exec_module(firmware)


class FirmwareBundleTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.data = {"stock-aza3.bin": b"stock", "fit3-firmware-v1.3.bin": b"custom"}
        self.sources = {}
        for name, data in self.data.items():
            source = self.root / name
            source.write_bytes(data)
            self.sources[name] = source
        pins = {name: (hashlib.sha256(data).hexdigest(), len(data)) for name, data in self.data.items()}
        patcher = mock.patch.object(firmware, "PINS", pins)
        patcher.start(); self.addCleanup(patcher.stop)
        patcher = mock.patch.object(firmware, "DEFAULT_VALIDATOR", self.root / "unavailable-validator.py")
        patcher.start(); self.addCleanup(patcher.stop)
        catalog = self.root / "android/app/src/main/java/dev/fit3/home/FirmwarePackage.kt"
        catalog.parent.mkdir(parents=True)
        catalog.write_text("\n".join(f'Entry("{name}", "{digest}", {size})' for name, (digest, size) in pins.items()))
        self.destination = self.root / "android/app/build-firmware/assets/firmware"
        self.apk = self.root / "companion.apk"

    def stage(self, **kwargs):
        return firmware.stage(self.sources["stock-aza3.bin"], self.sources["fit3-firmware-v1.3.bin"], root=self.root, **kwargs)

    def write_apk(self, data=None):
        with zipfile.ZipFile(self.apk, "w") as archive:
            archive.writestr("classes.dex", b"unrelated")
            for name, data in (self.data if data is None else data).items():
                archive.writestr("assets/firmware/" + name, data)

    def test_staging_copies_both_original_packages_verbatim_and_removes_stale_files(self):
        self.destination.mkdir(parents=True)
        (self.destination / "stale.bin").write_bytes(b"stale")
        self.assertEqual(self.destination, self.stage())
        self.assertEqual(set(self.data), {p.name for p in self.destination.iterdir()})
        for name, data in self.data.items():
            self.assertEqual(data, (self.destination / name).read_bytes())

    def test_bad_source_does_not_replace_previous_valid_stage(self):
        self.stage()
        self.sources["fit3-firmware-v1.3.bin"].write_bytes(b"CUSTOM")
        with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
            self.stage()
        self.assertEqual(self.data["fit3-firmware-v1.3.bin"], (self.destination / "fit3-firmware-v1.3.bin").read_bytes())

    def test_wrong_size_rejected_before_staging(self):
        self.sources["stock-aza3.bin"].write_bytes(b"shorter than expected")
        with self.assertRaisesRegex(ValueError, "size mismatch"):
            self.stage()
        self.assertFalse(self.destination.exists())

    def test_full_validator_checks_copied_files_and_failure_preserves_previous_stage(self):
        self.stage()
        validator = self.root / "validator.py"
        validator.write_text("# test validator")
        with mock.patch.object(firmware.subprocess, "run", side_effect=subprocess.CalledProcessError(1, "validator")) as run:
            with self.assertRaises(subprocess.CalledProcessError):
                self.stage(validator=validator)
            args = run.call_args.args[0]
            self.assertEqual(str(validator), args[1])
            self.assertTrue(all(".firmware-stage-" in path for path in args[2:]))
        for name, data in self.data.items():
            self.assertEqual(data, (self.destination / name).read_bytes())

    def test_missing_explicit_validator_is_an_error(self):
        with self.assertRaisesRegex(ValueError, "validator does not exist"):
            self.stage(validator=self.root / "explicit-missing.py")
        self.assertFalse(self.destination.exists())

    def test_exact_embedded_firmware_passes_and_tampered_bytes_fail(self):
        self.write_apk()
        self.assertEqual(2, firmware.verify_apk(self.apk, self.data))
        self.write_apk({**self.data, "stock-aza3.bin": b"STOCK"})
        with self.assertRaisesRegex(ValueError, "embedded firmware differs"):
            firmware.verify_apk(self.apk, self.data)

    def test_missing_or_extra_embedded_firmware_rejected(self):
        for data in ({"stock-aza3.bin": b"stock"}, {**self.data, "unlisted.bin": b"unlisted"}):
            with self.subTest(files=list(data)):
                self.write_apk(data)
                with self.assertRaisesRegex(ValueError, "missing, duplicate or unexpected"):
                    firmware.verify_apk(self.apk, self.data)

    def test_duplicate_embedded_entries_rejected(self):
        self.write_apk()
        with zipfile.ZipFile(self.apk, "a") as archive, warnings.catch_warnings():
            warnings.simplefilter("ignore", UserWarning)
            archive.writestr("assets/firmware/stock-aza3.bin", b"stock")
        with self.assertRaisesRegex(ValueError, "missing, duplicate or unexpected"):
            firmware.verify_apk(self.apk, self.data)


if __name__ == "__main__":
    unittest.main()
