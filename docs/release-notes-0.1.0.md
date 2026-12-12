# Fit3 Workbench 0.1.0

Initial experimental release for **Samsung Galaxy Fit3 SM-R390 on R390XXU0AZA3**, with an Android 8.0+ companion.

**Download `Fit3-Workbench-0.1.0.zip` for the complete package.** It includes the signed companion APK, all 13 regular band apps (also embedded in the APK), community stock AZA3 firmware, the latest catalogued custom firmware `out-music-native-3.bin`, setup instructions, licenses and checksums. Users who already have compatible custom firmware can download only the APK.

Apps: Music, Home controls, Map, To-do, Shortcuts, Sets timer, Level, Photo, Space probe, Counter, Dice, Tennis Score and Mars Production. Diagnostic test apps are excluded.

Read the included setup guide before proceeding. **A stock band requires a factory reset and a Bluetooth-capable computer for its first custom firmware installation.** The companion supports later updates and individual band-app installation.

The custom firmware includes Application Hub, tiles, ring, GPS pin and native Music controls. Stock is supplied for rollback; installing it removes the custom features and companion access. Firmware changes may permanently disable the band. Other firmware versions and downgrades are unsupported. Firmware contains Samsung software and is outside the project's Apache license; the stock package is a community copy with unestablished Samsung provenance/signature.

The public APK contains no personal Tuya configuration or built-in Google Routes key. Configure your own credentials if you use those services. Its release signing key differs from development APKs; migration may require uninstalling a development APK, which clears its data.

Checksums are in `SHA256SUMS`; the full ZIP also contains a file manifest and internal checksums. Preparation includes automated tests, APK signing and bundle checks, and firmware container validation. No fresh physical-device installation was performed for this release. Historical feature reports did not confirm the exact installed firmware hash.
