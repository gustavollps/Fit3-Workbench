#!/usr/bin/env python3
"""Stage pinned firmware verbatim as APK assets, or verify a built APK against it."""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
PINS = {
    "stock-aza3.bin": ("25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a", 18_265_369),
    "fit3-firmware-v1.3.bin": ("50bfcdaee0ddc77e5bd73a7ab88fd533cb2e72b0e2290d27a2cf59d7659bdf80", 18_273_520),
}
DEFAULT_VALIDATOR = Path("/opt/fit3-toolkit/src/firmware/validate_fwd.py")


def checked_firmware(sources, *, root=ROOT):
    if set(sources) != set(PINS):
        raise ValueError("expected exactly the pinned stock and custom firmware files")
    catalog = (Path(root) / "android/app/src/main/java/dev/fit3/home/FirmwarePackage.kt").read_text()
    checked = {}
    for name, (digest, size) in PINS.items():
        match = re.search(r'Entry\("' + re.escape(name) + r'",\s*"([0-9a-f]{64})",\s*([0-9_]+)', catalog)
        if match is None or match[1] != digest or int(match[2].replace("_", "")) not in (0, size):
            raise ValueError("firmware catalogue changed; review release pins: " + name)
        data = Path(sources[name]).read_bytes()
        if len(data) != size:
            raise ValueError("firmware size mismatch: " + name)
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError("firmware SHA-256 mismatch: " + name)
        checked[name] = data
    return checked


def verify_apk(apk, expected):
    if set(expected) != set(PINS):
        raise ValueError("expected exactly the pinned stock and custom firmware files")
    with zipfile.ZipFile(apk) as archive:
        all_names = archive.namelist()
        names = [name for name in all_names if name.lower().startswith("assets/firmware/") and not name.endswith("/")]
        wanted = {"assets/firmware/" + name for name in expected}
        if len(all_names) != len(set(all_names)) or set(names) != wanted:
            raise ValueError("APK has missing, duplicate or unexpected embedded firmware")
        if archive.testzip() is not None:
            raise ValueError("APK contains damaged ZIP entries")
        for name, data in expected.items():
            if archive.read("assets/firmware/" + name) != data:
                raise ValueError("APK embedded firmware differs from verified source: " + name)
    return len(expected)


def stage(stock, custom, *, root=ROOT, validator=None):
    root = Path(root)
    sources = {"stock-aza3.bin": Path(stock), "fit3-firmware-v1.3.bin": Path(custom)}
    checked = checked_firmware(sources, root=root)
    validator = Path(validator) if validator is not None else DEFAULT_VALIDATOR
    destination = root / "android/app/build-firmware"
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".firmware-stage-", dir=destination.parent) as temporary:
        temporary = Path(temporary)
        replacement = temporary / "replacement"
        assets = replacement / "assets/firmware"
        assets.mkdir(parents=True)
        for name, data in checked.items():
            (assets / name).write_bytes(data)
        # Validate the exact copied bytes, rather than rereading a changing source path.
        if validator.is_file():
            subprocess.run([sys.executable, str(validator), *[str(assets / name) for name in checked]], check=True)
        elif validator != DEFAULT_VALIDATOR:
            raise ValueError("explicit firmware validator does not exist")
        backup = temporary / "previous"
        if destination.exists():
            destination.rename(backup)
        try:
            replacement.rename(destination)
        except OSError:
            if backup.exists():
                backup.rename(destination)
            raise
        if backup.exists():
            shutil.rmtree(backup)
    return destination / "assets/firmware"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stock", type=Path)
    parser.add_argument("--custom", type=Path)
    parser.add_argument("--validator", type=Path)
    parser.add_argument("--verify-apk", type=Path)
    args = parser.parse_args()
    try:
        if args.verify_apk:
            if args.stock or args.custom or args.validator:
                parser.error("--verify-apk verifies existing staged assets; do not supply staging options")
            assets = ROOT / "android/app/build-firmware/assets/firmware"
            if {p.name for p in assets.iterdir()} != set(PINS):
                raise ValueError("staged firmware has missing or unexpected files")
            checked = checked_firmware({name: assets / name for name in PINS})
            print(f"Verified {verify_apk(args.verify_apk, checked)} exact embedded firmware packages")
        else:
            if args.stock is None or args.custom is None:
                parser.error("staging requires --stock and --custom")
            print("Staged exact existing firmware in " + str(stage(args.stock, args.custom, validator=args.validator)))
    except (OSError, ValueError, zipfile.BadZipFile, subprocess.CalledProcessError) as error:
        parser.exit(1, "Firmware bundle failed: " + str(error) + "\n")


if __name__ == "__main__":
    main()
