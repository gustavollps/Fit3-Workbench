#!/usr/bin/env python3
"""Validate and package a public Fit3 Workbench release without touching a device."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import zipfile


ROOT = Path(__file__).resolve().parents[1]
VERSION = "0.1.0"
STEM = "Fit3-Workbench-" + VERSION
FIRMWARE = {
    "stock-aza3.bin": "25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a",
    "out-music-native-3.bin": "7ec439fff1a8179d52a08117d27962b5e3d3ef069c2d1043cc72ef909bf3af90",
}

firmware_spec = importlib.util.spec_from_file_location("release_firmware_bundle", ROOT / "scripts/bundle-firmware.py")
firmware_bundle = importlib.util.module_from_spec(firmware_spec)
firmware_spec.loader.exec_module(firmware_bundle)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def verify_bundle(apk, bundle, stage):
    spec = importlib.util.spec_from_file_location("release_bundle_verifier", ROOT / "scripts/verify-f3x-bundle.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.verify(apk, bundle, stage_dir=stage)


def checksums(files):
    return "".join(f"{sha256(data)}  {name}\n" for name, data in sorted(files.items())).encode()


def third_party_licenses(root):
    sections = []
    for title, relative in (
        ("Google libsbc — https://github.com/google/libsbc (Apache License 2.0)",
         "android/app/src/main/cpp/libsbc/LICENSE"),
        ("Opus 1.6.1 — https://opus-codec.org (BSD license)",
         "watch/codec-study/third_party/opus-1.6.1/COPYING"),
    ):
        sections.append(title + "\n" + "=" * 72 + "\n" + (root / relative).read_text())
    source = (root / "watch/third_party/tjpgd/tjpgd.c").read_text()
    if not source.startswith("/*") or "*/" not in source:
        raise ValueError("TJpgDec source has no opening license header")
    header = source[:source.index("*/") + 2]
    sections.append("TJpgDec R0.03 — ChaN, 2021\n" + "=" * 72 + "\n" + header)
    sections.append(
        "fit3-toolkit — https://github.com/yksen/fit3-toolkit\n" + "=" * 72 + "\n"
        "Build SDK and bundled demo apps, pinned in sources.lock.json.\n"
        "Licensed under the Apache License, Version 2.0; the complete license\n"
        "is included in LICENSE and in the Google libsbc section above.\n"
    )
    return ("\n\n".join(sections) + "\n").encode()


def package(apk, stock, custom, output, guide, notes, *, root=ROOT):
    apk, stock, custom, output, guide, notes = map(Path, (apk, stock, custom, output, guide, notes))
    root = Path(root)
    if output.exists():
        raise ValueError("output directory already exists; choose a new release directory")
    bundle = root / "android/app/build-f3x/assets/f3x"
    stage = root / "build/f3x-stage"
    catalog = (root / "android/app/src/main/java/dev/fit3/home/FirmwarePackage.kt").read_text()
    firmware_bytes = {}
    for filename, source in (("stock-aza3.bin", stock), ("out-music-native-3.bin", custom)):
        pattern = r'Entry\("' + re.escape(filename) + r'",\s*"([0-9a-f]{64})",\s*([0-9_]+)'
        match = re.search(pattern, catalog)
        if match is None or match[1] != FIRMWARE[filename]:
            raise ValueError("firmware catalogue changed; review release pins: " + filename)
        data = source.read_bytes()
        if sha256(data) != FIRMWARE[filename]:
            raise ValueError("firmware SHA-256 mismatch: " + filename)
        expected_size = int(match[2].replace("_", ""))
        if expected_size and len(data) != expected_size:
            raise ValueError("firmware size mismatch: " + filename)
        firmware_bytes["firmware/" + filename] = data
    with zipfile.ZipFile(apk) as archive:
        names = archive.namelist()
        if len(names) != len(set(names)) or archive.testzip() is not None:
            raise ValueError("APK contains duplicate or damaged entries")
        for name in names:
            lower = name.lower()
            if lower.endswith("/fit3_tuya_cloud.json"):
                raise ValueError("APK contains private Tuya provisioning")
    firmware_bundle.verify_apk(apk, {name.removeprefix("firmware/"): data for name, data in firmware_bytes.items()})
    count = verify_bundle(apk, bundle, stage)
    if count != 13:
        raise ValueError("expected exactly 13 bundled public band apps")
    index_bytes = (bundle / "index.json").read_bytes()
    index = json.loads(index_bytes)
    apps = [entry for entry in index["apps"] if entry.get("bundled", True)]
    if len(apps) != count or any(entry.get("kind") != "app" for entry in apps):
        raise ValueError("public band-app index does not match the verified bundle")
    files = {
        STEM + ".apk": apk.read_bytes(),
        "START-HERE.md": guide.read_bytes(),
        "RELEASE-NOTES.md": notes.read_bytes(),
        "LICENSE": (root / "LICENSE").read_bytes(),
        "NOTICE": (root / "NOTICE").read_bytes(),
        "THIRD-PARTY-LICENSES.txt": third_party_licenses(root),
        "band-apps/apk-index.json": index_bytes,
        **firmware_bytes,
    }
    for app in apps:
        filename = app["file"]
        if Path(filename).name != filename or not filename.endswith(".f3x"):
            raise ValueError("unsafe band-app filename")
        data = (bundle / filename).read_bytes()
        if len(data) != app["size"] or sha256(data) != app["sha256"]:
            raise ValueError("band app changed after verification: " + filename)
        files["band-apps/" + filename] = data
    public_index = {"apps": apps, "history": {a["name"]: index.get("history", {}).get(a["name"], {}) for a in apps}}
    files["band-apps/index.json"] = (json.dumps(public_index, indent=2, sort_keys=True) + "\n").encode()
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=root, text=True).strip()
    dirty = bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=root, text=True).strip())
    manifest = {
        "version": VERSION, "source_commit": head, "source_dirty": dirty,
        "band_app_count": count,
        "files": {name: {"sha256": sha256(data), "size": len(data)} for name, data in sorted(files.items())},
    }
    files["manifest.json"] = (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode()
    files["SHA256SUMS"] = checksums(files)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".fit3-release-", dir=output.parent) as temporary:
        target = Path(temporary)
        archive_path = target / (STEM + ".zip")
        with zipfile.ZipFile(archive_path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for name, data in sorted(files.items()):
                archive.writestr(name, data)
        with zipfile.ZipFile(archive_path) as archive:
            if archive.testzip() is not None:
                raise ValueError("release ZIP failed CRC verification")
            for name, data in files.items():
                if archive.read(name) != data:
                    raise ValueError("release ZIP verification failed: " + name)
        (target / (STEM + ".apk")).write_bytes(files[STEM + ".apk"])
        (target / "RELEASE-NOTES.md").write_bytes(files["RELEASE-NOTES.md"])
        (target / "manifest.json").write_bytes(files["manifest.json"])
        (target / "SHA256SUMS").write_bytes(checksums({
            STEM + ".apk": files[STEM + ".apk"], STEM + ".zip": archive_path.read_bytes(),
        }))
        # mkdir is exclusive: even a concurrent publisher cannot silently replace a release.
        output.mkdir()
        for path in target.iterdir():
            shutil.move(str(path), output / path.name)
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("apk", "stock", "custom", "output", "guide", "notes"):
        parser.add_argument("--" + flag, required=True, type=Path)
    args = parser.parse_args()
    try:
        manifest = package(**vars(args))
    except (OSError, ValueError, KeyError, TypeError, zipfile.BadZipFile, subprocess.CalledProcessError) as error:
        parser.exit(1, "Release packaging failed: " + str(error) + "\n")
    print(f"Packaged {STEM}: {manifest['band_app_count']} band apps, stock and custom firmware in {args.output}")


if __name__ == "__main__":
    main()
