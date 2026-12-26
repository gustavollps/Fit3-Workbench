# Fit3 Workbench 0.5.0 — start here

Unofficial, experimental software for the Samsung Galaxy Fit3 **SM-R390**, running exactly **R390XXU0AZA3**. Android **8.0 or newer** is required. Check the model and firmware on the band before continuing. Other versions and downgrades are unsupported.

## What to download

Download **`Fit3-Workbench-0.5.0.apk`** from this project's GitHub release. To install the custom firmware, also download **`fit3-firmware-v1.3.bin`** from the same release and select it in the companion's file picker. Installing the APK does **not** automatically install firmware or apps on the band.

The APK includes 18 regular band apps, stock AZA3 firmware for rollback, and a copy of the v1.3 custom firmware. The companion loads only the stock file from the APK; select the downloaded `fit3-firmware-v1.3.bin` with the file picker. Its bytes are identical to the copy in the APK. Diagnostic apps shown in the companion's catalog are deliberately excluded from the download.

## Before flashing

Firmware changes can permanently disable the band. Sync health data and keep a separate copy of the stock package. The companion implements Bluetooth firmware upload, verification and installation, both for updates and for a first flash from stock on the setup screen. Both routes are confirmed on real bands. There is no established wired recovery for a band that cannot boot.

Both firmware files contain Samsung firmware. They are not covered by this project's Apache license. The stock file is a community copy; its Samsung provenance and signature have not been established. Hash and container checks detect a changed file, but do not establish that flashing is safe on your device.

Keep the band charging at 50% or more and within 1 m of the device transferring the firmware. For a first flash from stock, the tutorial recommends force-stopping Galaxy Wearable and Galaxy Fit3 Plugin and temporarily denying their Nearby devices permission; restore permission after installation. Do not flash while Galaxy Wearable is syncing or if another pending OTA package may be on the band.

## First installation from stock firmware

1. Verify **SM-R390 / R390XXU0AZA3** on the band and sync your data before resetting it. A factory reset erases band data.
2. Install and open the companion on your phone. Factory-reset the band and leave it on its setup screen. Pair the band with the phone in Android Bluetooth settings, accepting any pairing request on the band.
3. In **Band > Settings > Advanced > Flash firmware**, grant Nearby devices permission and open **First flash from stock firmware**. Tap **Test setup-screen connection**. This is a read-only connection check; success does not prove that writing works or that the firmware is compatible.
4. Select the downloaded `fit3-firmware-v1.3.bin` and complete the displayed requirements. Upload and verify it; stop if pairing, the connection test, upload or verification fails. When verification succeeds, send the separate installation command and allow the band to restart.
5. Set up the restarted band with Galaxy Wearable. If the Android route does not work, the [toolkit's computer procedure](https://github.com/yksen/fit3-toolkit/tree/c9ecea8a3278553c3e768d648dc090fc4725de4f) is an alternative; it requires a Bluetooth-capable computer and setup-screen pairing.

## Companion and band apps

1. Install `Fit3-Workbench-0.5.0.apk` on your Android phone. Android may ask you to allow installation from the app opening the file.
2. Open **Fit 3 Companion** (the APK's launcher name) with your Galaxy Fit3 already paired through Galaxy Wearable. The companion finds bonded Galaxy Fit3 devices automatically. Grant the permissions requested for the features you use, and enable Fit 3 Companion notifications in Galaxy Wearable for notification-based band commands.
3. Open **Band apps**, read the installed apps, select an app and tap **Install**. Wait for verified completion before starting the next transfer. The APK already holds the app files; you do not need to select the separate `.f3x` files.
4. On Samsung phones, open **Application Hub** on the band (the World Clock entry). On non-Samsung phones where World Clock is absent, install Shortcuts and use the Shortcuts tile to access apps. Configure tile assignments in the companion.

Included apps: Music, Home controls, Map, To-do, Shortcuts, Sets timer, Level, Photo, Reader, WhatsApp viewer, ntfy viewer, Battery, Keyboard, Storage manager, Counter, Dice, Tennis Score and Mars Production. Storage manager is the storage utility; it also moves files left in `/user` by older app builds into each app's folder when the companion offers **Migrate**. Keyboard is used by the firmware's **Write reply** row. Apps install individually and the Hub has 16 slots.

Home controls needs your own Tuya cloud configuration and scene assignments. Google routing needs your own API key in the companion's route settings; offline GPX use does not include a Google key. This release contains no personal Tuya configuration or built-in Google Routes key.

This APK uses the original v0.1 signing key and can update the published v0.1 APK. APKs signed with a different development or release key cannot be updated in place; uninstalling them clears companion data. Future public releases must keep the same signing key.

## Updating an already modified band

In the companion, open **Band > Settings > Advanced > Flash firmware**. Download `fit3-firmware-v1.3.bin` from this release and choose it using the file picker. To stay on v1.1, keep your band as it is; its download remains on the v0.1 release. v1.2 is no longer offered as a download: v1.3 contains it. Complete the displayed prerequisites. **Upload and check (installs nothing)** takes approximately 20–40 minutes. Verification reads the whole file back. With Storage manager 1.6 or newer open on the band, **Check package on band** verifies an uploaded package by checksum instead. Wait for verification, then tap **Install now (cannot be stopped)** when ready. The band restarts to install the firmware. Never interrupt installation. The manual file picker remains available for packages not included in the APK.

## Returning to stock

Select the included `stock-aza3.bin` in the firmware card while the custom firmware still works; its file is loaded and checked automatically. Stock removes Application Hub and the Bluetooth patches. The companion will then lose its established access path; the experimental setup-screen route or the computer procedure is needed to flash again. A stock package does not guarantee recovery from a band that no longer boots.

## Verify your download

Compare the download's SHA-256 with the release's `SHA256SUMS`. On Linux, run `sha256sum --ignore-missing -c SHA256SUMS` beside the downloaded APK. On Windows, use `Get-FileHash .\Fit3-Workbench-0.5.0.apk -Algorithm SHA256`.

Expected firmware SHA-256:

```text
25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a  stock-aza3.bin
50bfcdaee0ddc77e5bd73a7ab88fd533cb2e72b0e2290d27a2cf59d7659bdf80  fit3-firmware-v1.3.bin
```

## Validation limits

Release preparation checks the app tests, APK signature and contents, band-app hashes, and firmware container integrity. The features up to v0.4 were tested on a physical phone and band, with firmware v1.3 flashed on a band that already ran custom firmware. For v0.5, the first Reader version was used on a band; its redesigned screens and larger zoom, and the saved sets of Sets timer, have been checked only in the emulator. Another user confirmed the first flash from stock with the companion, and the checksum verification of the firmware package is confirmed on a band. Treat this release as experimental.
