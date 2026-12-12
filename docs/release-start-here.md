# Fit3 Workbench 0.1.0 — start here

Unofficial, experimental software for the Samsung Galaxy Fit3 **SM-R390**, running exactly **R390XXU0AZA3**. Android **8.0 or newer** is required. Check the model and firmware on the band before continuing. Other versions and downgrades are unsupported.

## What to download

Download **`Fit3-Workbench-0.1.0.apk`** from this project's GitHub release. It includes all 13 regular band apps and both firmware files. You can select the included firmware directly inside the companion; no separate firmware download or file picker is needed. Installing the APK does **not** automatically install firmware or apps on the band.

The optional `Fit3-Workbench-0.1.0.zip` provides separate files for computer-based flashing. Extract it to get:

- `Fit3-Workbench-0.1.0.apk`: Android companion with all 13 regular band apps and both firmware files already bundled.
- `firmware/out-music-native-3.bin`: latest custom build in this project's catalog, with Application Hub, tiles, ring, GPS pin and native Music controls.
- `firmware/stock-aza3.bin`: community stock AZA3 package for rollback.
- `band-apps/`: the same 13 installable apps as the APK, for separate use with compatible tools.
- Checksums, a manifest, licenses and these instructions.

The firmware files inside the APK and ZIP are byte-for-byte copies of the existing personal-project packages, identified by the hashes below. They were not rebuilt. Diagnostic apps shown in the companion's catalog are deliberately excluded from the download.

## Before flashing

Firmware changes can permanently disable the band. Sync health data and keep a separate copy of the stock package. The companion implements Bluetooth firmware upload, read-back verification and installation. First flashing from stock with this companion alone is unverified. The companion offers an experimental setup-screen route based on the established factory-reset and computer procedure. There is no established wired recovery for a band that cannot boot.

Both firmware files contain Samsung firmware. They are not covered by this project's Apache license. The stock file is a community copy; its Samsung provenance and signature have not been established. Hash and container checks detect a changed file, but do not establish that flashing is safe on your device.

Keep the band charging at 50% or more and within 1 m of the device transferring the firmware. The user reports two or three successful firmware updates through the companion on a patched band while Galaxy Wearable was running. Stopping Wearable is not a demonstrated requirement. Do not flash while Galaxy Wearable is syncing or if another pending OTA package may be on the band.

## First installation from stock firmware

1. Verify **SM-R390 / R390XXU0AZA3** on the band and sync your data before resetting it. A factory reset erases band data.
2. Install and open the companion on your phone. Factory-reset the band and leave it on its setup screen. Pair the band with the phone in Android Bluetooth settings, accepting any pairing request on the band.
3. In **Band > Settings > Advanced > Flash firmware**, grant Nearby devices permission and open **First flash from stock firmware**. Tap **Test setup-screen connection**. This is a read-only connection check; success does not prove that writing works or that the firmware is compatible. The Android first-flash route has not yet been verified on a stock band.
4. Select the included custom firmware and complete the displayed requirements. Upload and verify it; stop if pairing, the connection test, upload or verification fails. When verification succeeds, send the separate installation command and allow the band to restart.
5. Set up the restarted band with Galaxy Wearable. If the Android route does not work, the [toolkit's computer procedure](https://github.com/yksen/fit3-toolkit/tree/c9ecea8a3278553c3e768d648dc090fc4725de4f) is an alternative; it requires a Bluetooth-capable computer and setup-screen pairing.

## Companion and band apps

1. Install `Fit3-Workbench-0.1.0.apk` on your Android phone. Android may ask you to allow installation from the app opening the file.
2. Open **Fit 3 Companion** (the APK's launcher name) with your Galaxy Fit3 already paired through Galaxy Wearable. The companion finds bonded Galaxy Fit3 devices automatically. Grant the permissions requested for the features you use, and enable Fit 3 Companion notifications in Galaxy Wearable for notification-based band commands.
3. Open **Band apps**, read the installed apps, select an app and tap **Install**. Wait for verified completion before starting the next transfer. The APK already holds the app files; you do not need to select the separate `.f3x` files.
4. Open **Application Hub** on the band (the World Clock entry). Installed apps appear there. Configure optional tile assignments in the companion.

Included apps: Music, Home controls, Map, To-do, Shortcuts, Sets timer, Level, Photo, Space probe, Counter, Dice, Tennis Score and Mars Production. Space probe is the storage utility. Apps install individually and the Hub has 16 slots.

Home controls needs your own Tuya cloud configuration and scene assignments. Google routing needs your own API key in the companion's route settings; offline GPX use does not include a Google key. This release contains no personal Tuya configuration or built-in Google Routes key.

This APK uses a dedicated release signing key. If Android rejects an update over an existing development/debug APK, export anything you need before uninstalling it: uninstalling clears companion data. Future public releases must keep the same signing key.

## Updating an already modified band

In the companion, open **Band > Settings > Advanced > Flash firmware**. The included latest custom firmware `out-music-native-3.bin` is selected and checked automatically. Complete the displayed prerequisites. **Upload and check (installs nothing)** takes approximately 20–40 minutes. Wait for verification, then tap **Install now (cannot be stopped)** when ready. The band restarts to install the firmware. Never interrupt installation. The manual file picker remains available for packages not included in the APK.

## Returning to stock

Select the included `stock-aza3.bin` in the firmware card while the custom firmware still works; its file is loaded and checked automatically. Stock removes Application Hub and the Bluetooth patches. The companion will then lose its established access path; the experimental setup-screen route or the computer procedure is needed to flash again. A stock package does not guarantee recovery from a band that no longer boots.

## Verify your download

Compare the download's SHA-256 with the release's `SHA256SUMS`. On Linux, run `sha256sum --ignore-missing -c SHA256SUMS` beside the downloaded APK or ZIP. On Windows, use `Get-FileHash .\Fit3-Workbench-0.1.0.apk -Algorithm SHA256`. The optional extracted bundle has its own checksums for its contents.

Expected firmware SHA-256:

```text
25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a  stock-aza3.bin
7ec439fff1a8179d52a08117d27962b5e3d3ef069c2d1043cc72ef909bf3af90  out-music-native-3.bin
```

## Validation limits

Release preparation checks the app tests, APK signature and contents, band-app hashes, and firmware container integrity. No new physical-device installation was performed for this release. Historical reports describe working original tiles and native Music, but the exact firmware hash installed in that report was not confirmed. Treat this initial release as experimental.
