# Fit3 Workbench v0.4 — preview

Experimental companion, band apps and custom firmware for the Galaxy Fit3 **SM-R390 on AZA3** (Android 8.0 or newer).

## What's new

- **Caller name:** the band shows who is calling instead of "Unknown" or the number, for WhatsApp and phone calls (firmware v1.3).
- **Write reply and Keyboard app:** type replies to notifications on the band, with swipe typing, T9 and English and Portuguese suggestions (firmware v1.2 or newer).
- **Battery app:** battery graph, drain per day and estimated time left.
- **ntfy viewer app:** your ntfy notifications and their pictures on the band.
- **Sets timer:** pause and resume, a rest after the last set, and punch gestures that also work with the screen off. Punch twice forward to end a set or skip a rest; punch twice towards the screen side to pause.
- **Storage tab:** browse, upload, download, move and delete files on the band, through the new Storage manager app (replaces Space probe).
- **App folders:** each app keeps its files in its own folder. The companion offers to **Migrate** your existing files.
- **Band link:** band apps talk to the phone directly, so the permanent Fit 3 Link notification is no longer needed.
- **Band apps tab:** shows installed and available versions, queues several installs or removals, and adds or updates custom apps from a shared `.f3x` file.
- **Faster firmware check:** the band can verify the firmware package by checksum before you install it, instead of sending the whole file back. It needs Storage manager on the band.
- **Map with Music:** very dense maps use less memory while the Music player is loaded, to avoid restarting the band.
- **Smaller improvements:** clearer Music transfer and loading messages, scrolling text in WhatsApp viewer, collapsible Settings sections, and background workers that rest when idle.
- **For developers:** a reusable [punch gesture library](https://github.com/gustavollps/Fit3-Workbench/blob/v0.4/README.md#punch-gestures-in-your-band-app) and [version stamps](https://github.com/gustavollps/Fit3-Workbench/blob/v0.4/README.md#version-your-band-app) for your own band apps.

## Updating

1. Install `Fit3-Workbench-0.4.0.apk` over v0.1–v0.3; your data is kept.
2. In **Band apps**, update **Storage manager** first, then your other apps.
3. Open Storage manager on the band and accept **Migrate** where the companion offers it.
4. Restart the band.

For typed replies, install **Keyboard**, open it once on the band, then install a dictionary.

## Firmware

Download **`fit3-firmware-v1.3.bin`** and select it in **Band > Settings > Advanced > Flash firmware**. It is only needed for the caller name; everything else also works on v1.2, and all but **Write reply** on v1.1.

Flashing with the companion is confirmed on real bands, both as an update and as a first install from stock firmware. Follow the [setup guide](https://github.com/gustavollps/Fit3-Workbench/blob/v0.4/docs/release-start-here.md). Flashing is still at your own risk: never interrupt an installation, as there is no established wired recovery. Stock AZA3 firmware is included for going back.

Check your downloads against `SHA256SUMS`.

Keyboard is based on [Ask AI for Galaxy Fit3](https://github.com/z4hida1i/fit3-ask-ai) by z4hida1i and built with [fit3-toolkit](https://github.com/yksen/fit3-toolkit) by yksen; licences are in `NOTICE`.
