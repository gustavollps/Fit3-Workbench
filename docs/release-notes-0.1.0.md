# Fit3 Workbench 0.1.0

Initial experimental release for **Samsung Galaxy Fit3 SM-R390 on R390XXU0AZA3**, with an Android 8.0+ companion.

**Download `Fit3-Workbench-0.1.0.apk`.** This single signed APK includes all 13 regular band apps, community stock AZA3 firmware and the latest catalogued custom firmware `out-music-native-3.bin`. Select an included firmware in the companion; no file download or picker is needed. Firmware files are unchanged copies of the existing personal-project files, verified by SHA-256. Nothing is flashed automatically.

The optional `Fit3-Workbench-0.1.0.zip` includes the same APK, separate apps and firmware for computer-based flashing, setup instructions, licenses and checksums.

Apps: Music, Home controls, Map, To-do, Shortcuts, Sets timer, Level, Photo, Space probe, Counter, Dice, Tennis Score and Mars Production. Diagnostic test apps are excluded.

Read the included setup guide before proceeding. The companion can upload, verify and flash firmware over Bluetooth, as well as install band apps. **The first flash from stock using this companion alone is unverified.** An experimental setup-screen route follows the established factory-reset and computer procedure; it has not yet been verified on Android.

The custom firmware includes Application Hub, tiles, ring, GPS pin and native Music controls. Stock is supplied for rollback; installing it removes the custom features and companion access. Firmware changes may permanently disable the band. Other firmware versions and downgrades are unsupported. Firmware contains Samsung software and is outside the project's Apache license; the stock package is a community copy with unestablished Samsung provenance/signature.

The public APK contains no personal Tuya configuration or built-in Google Routes key. Configure your own credentials if you use those services. Its release signing key differs from development APKs; migration may require uninstalling a development APK, which clears its data.

Checksums are in `SHA256SUMS`; the full ZIP also contains a file manifest and internal checksums. Preparation includes automated tests, APK signing and bundle checks, and firmware container validation. No fresh physical-device installation was performed for this release. Historical feature reports did not confirm the exact installed firmware hash.
