# Fit3 Workbench v0.5 — preview

Experimental companion, band apps and custom firmware for the Galaxy Fit3 **SM-R390 on AZA3** (Android 8.0 or newer).

## What's new

- **Reader app:** read documents, PDFs and pictures on the band, without the phone. Upload text, PDF, Office, EPUB and picture files from the Reader page in **Band apps**. It keeps your place, has dark and light pages, and zooms up to 8x on whole PDF pages.
- **Sets timer:** save up to five workouts. Set one up on the first page, swipe up and save it. Names are numbered, or typed with the Keyboard app.
- **Home controls:** a button now shows **Phone OK** as soon as the phone has the command, then **Accepted** or **Failed**. **No result** means the phone took it but no outcome came back.
- **Credits:** the Reader and Keyboard pages link to the original projects.

**See everything the project does so far in the [feature list](https://github.com/gustavollps/Fit3-Workbench/blob/v0.5/README.md#band-apps).**

## Updating

1. Install `Fit3-Workbench-0.5.0.apk` over any earlier release; your data is kept.
2. In **Band apps**, update **Sets timer** and **Home controls**, then restart the band.
3. Install **Reader** and open it once on the band before sending the first document.

**Coming from v0.3 or older?** You don't need to install v0.4 first. In **Band apps**, update **Storage manager** first, then your other apps. Then restart the band. The new versions keep their files in new folders, so the companion offers to **Migrate** your songs, maps, pictures and lists. This is optional and only keeps your existing data: to start fresh, choose **Delete old data** instead. Either way, open Storage manager on the band first, and restart the band when it finishes.

## Firmware

The firmware has not changed since v0.4: if you already run v1.3, there is nothing to flash. Otherwise follow the [setup guide](https://github.com/gustavollps/Fit3-Workbench/blob/v0.5/docs/release-start-here.md) with `fit3-firmware-v1.3.bin`. Flashing is at your own risk.

Check your downloads against `SHA256SUMS`.

Reader is based on [Fit3 Reader](https://github.com/z4hida1i/fit3-reader) and Keyboard on [Ask AI for Galaxy Fit3](https://github.com/z4hida1i/fit3-ask-ai), both by z4hida1i. Built with [fit3-toolkit](https://github.com/yksen/fit3-toolkit) by yksen; licences are in `NOTICE`.
