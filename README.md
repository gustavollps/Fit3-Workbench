# Fit3 Workbench

Android companion and band applications for Galaxy Fit3 firmware R390XXU0AZA3.
The band code uses the pinned Apache-2.0 fit3-toolkit revision listed in
`sources.lock.json`. This project is not affiliated with Samsung. Firmware
patching and installation can make a device unusable; use at your own risk.

## Download

See [GitHub releases](https://github.com/gustavollps/Fit3-Workbench/releases) for
downloadable builds. The companion APK includes all 18 regular band apps,
community stock AZA3 firmware and the latest catalogued custom firmware, which is
also a separate download. See [all features](#band-apps).
Read the [setup guide](docs/release-start-here.md) first: the first flash from
stock needs a factory reset and works from the companion alone (confirmed by a
user on a stock band) or from a computer. Firmware is experimental, contains
Samsung software and is outside the project's Apache license.

## Build and check

Install Docker with Compose, then run `make image`, `make check` and `make android`.
The image downloads the pinned toolkit, Android SDK and build dependencies.
`make android` rebuilds and packages all band apps before building the APK.
The emulator tools additionally need a separately obtained matching stock
firmware image; no stock firmware is tracked in the source tree. The optional visual generation
scripts and private research notes are not part of this snapshot.

## Band app simulator

Run `scripts/watch-simulator` and open [http://127.0.0.1:18765](http://127.0.0.1:18765) on this PC. The simulator uses Docker and the existing stock firmware at `build/firmware-inputs/stock-aza3.bin`; run `make image` first if the development image is not already available. Stop it with Ctrl+C.

Choose Sets timer, Home controls, Level or To-do from the main page. Click the screen to tap; use Back within an app, or All apps to return to the chooser. Opening an app starts a fresh simulation. Startup rebuilds the band apps and can take a little while.

The simulator runs the band app and firmware renderer, with simulated services. It cannot replace testing on the band, particularly for hardware and phone interactions. Its interface is only accessible from this PC. To choose a different local port, set `FIT3_SIMULATOR_PORT`; to select a firmware file elsewhere in this workspace, set `FIT3_STOCK` to its `/workspace/...` path.

## Installation

Before each installation, rebuild all bundled band apps and verify that they
match the companion APK. Run `scripts/install-companion -s SERIAL`; it runs the
no-secret build and checks the entire bundle before installing the companion.
To install an app from that verified bundle, run `scripts/band-install -s SERIAL --background install android/app/build-f3x/assets/f3x/APP.f3x` using the file from the same build. For a single-app private update, build it with `scripts/dev python3 watch/build.py --toolkit /opt/fit3-toolkit --only APP --single-out build/watch-single/APP.f3x`, then publish it with `scripts/update-band-app -s SERIAL build/watch-single/APP.f3x`. Install the published version with `scripts/band-install -s SERIAL --background install-private APP.f3x SHA256`, using the digest printed by the update command. Confirm the band task ends DONE; the companion verifies the digest and reads the band copy back. The installed companion must support private updates and have the current catalog.

Never install an older bundle. Device setup and any required Bluetooth and
notification permissions must be performed by the device owner.

`scripts/build-personal-apk` without `--no-cloud-secret` can package local cloud
credentials in an APK. Do not publish such APKs. Android builds also read an
optional local `.cache/google-routes-key`; do not publish builds containing a
private key. The source export omits local caches and provisioning files.

The tracked source tree was audited for secrets, personal data, firmware and
build outputs before publication. Local caches and provisioning files are not
included. Still review any APK you build yourself before distributing it.

## Prepare a public release

Run `scripts/build-public-apk --stock /path/to/stock-aza3.bin --custom /path/to/fit3-firmware-v1.3.bin`
with the Docker build image available. This copies the existing pinned firmware
files without compiling them, embeds both, and builds
and tests a non-debuggable release APK, excludes private provisioning and the
local Routes key, signs it and checks its bundled apps. Back up both ignored
`.cache/signing/v01-release.keystore` and `.cache/signing/v01-release.pass`
privately: subsequent public updates must use this same key. Never upload them.

For v0.5, publish the verified `build/public-release/Fit3-Workbench-0.5.0.apk`,
`fit3-firmware-v1.3.bin` and their checksums. The companion loads only the stock
file from the APK, so the custom firmware is also a separate download. Review release
notes and device validation before publishing. Building does not push or
publish anything. The older `scripts/package-release.py` targets the earlier
0.1.0 bundle layout and must be updated before using it for a new release.

## Build your own reply keyboard

> **Any band app that follows the reply contract can be the keyboard behind the notification "Write reply" row.**
> The firmware (v1.2 or newer) opens the app you select in the companion, and the text the app hands to
> `reply_submit()` goes out as the reply, so you can ship your own layout, language or input method without
> touching the firmware.

1. **Start from the example.** [`watch/examples/quick_replies.c`](watch/examples/quick_replies.c) is a complete
   keyboard: four fixed phrases, and a tap on one sends it. Copy [`watch/reply_app.h`](watch/reply_app.h) beside
   your source; it documents the context, `reply_submit()` and its return codes. In `create()`, `reply_ctx(root)`
   is 0 when the app was opened from the Hub instead of the Reply page.
2. **Build** in the development container:
   `scripts/dev python3 -I watch/f3x_builder.py my_keyboard.c build/my_keyboard.f3x --icon icon64.png`, then
   check it with `--check build/my_keyboard.f3x`. Put "keyboard" in the app name so the companion lists it first.
3. **Keep files in your own app data folder**, `/user/appdata/<app>`, never in the `/user` root. Copy
   [`watch/appdata.h`](watch/appdata.h) beside your source, include it after `ui.h`, define for example
   `#define MYKB_DIR APPDATA_DIR "/mykb"` and call `appdata_ensure(MYKB_DIR)` in `create()` before any file access:
   the phone cannot create the folder.
   - Use one fixed path per file with a size cap: one file per language (`MYKB_DIR "/en.dic"`) and one for the
     language choice (`MYKB_DIR "/lang.cfg"`). Check size and checksum on open, and keep typing possible without them.
   - The bundled Keyboard does the same in `/user/appdata/kbd` ([`watch/kbddir.h`](watch/kbddir.h)). Do not write into
     its folder. Your app may read its dictionaries ([`watch/kbd_dict.h`](watch/kbd_dict.h)) when they are installed.
   - The companion's dictionary card serves only the bundled Keyboard. To send your own language file, open your app
     once, then, with Storage manager open on the band, upload the file in the **Storage** tab and move it from
     `/user/uploads` into your folder with the pencil action. This route has not been tried with a third-party keyboard.
4. **Install and select:** add the `.f3x` in **Band apps > Add custom app from a .f3x**, then choose it under
   **Settings > Reply keyboard**.

The full bundled Keyboard is [`watch/kbd_app.c`](watch/kbd_app.c); [`watch/reply_stub.c`](watch/reply_stub.c)
(one button, sends "ok") is the test reference.

**Credits:** the bundled Keyboard is based on [Ask AI for Galaxy Fit3](https://github.com/z4hida1i/fit3-ask-ai) by z4hida1i (its keyboard screen and swipe
recognizer) and built with [fit3-toolkit](https://github.com/yksen/fit3-toolkit) by yksen (band UI headers, app
builder, accent font). Licences and the modified files are listed in [NOTICE](NOTICE).

### Version your band app

> **Stamp a version into your `.f3x` and the companion shows it, prefills it on import and offers your next build
> as an update.** The stamp lives in the file header's reserved bytes, so a stamped app loads on every band and Hub
> exactly like an unstamped one.

```sh
scripts/dev python3 -I watch/f3x_builder.py my_app.c build/MyApp-v1.0.f3x --icon icon64.png --version 1.0
scripts/dev python3 -I watch/f3x_builder.py --check build/MyApp-v1.0.f3x   # prints "version: 1.0"
```

- **Format:** 1 to 10 characters of `0-9 A-Z a-z . + _ -` ([`watch/f3x_version.py`](watch/f3x_version.py)).
- **Importing:** **Band apps > Add custom app** (or opening the `.f3x` from another app) prefills the version from the
  stamp, else from a file name such as `MyApp-v1.0.f3x`, else leaves it to type
  ([`CustomBandApps.kt`](android/app/src/main/java/dev/fit3/home/CustomBandApps.kt)).
- **Shipping an update:** keep the name in `APP_EXPORT`, raise `--version` and share the new file. Importing it over
  the saved copy shows the old and new version and replaces and installs it in one step. The name in `APP_EXPORT` is
  the band's identity; names of the bundled apps are reserved.
- **Bundled apps** get their version from the registry in `watch/app-versions.json`, not by hand
  ([`scripts/bundle_f3x.py`](scripts/bundle_f3x.py)).

### Punch gestures in your band app

[`watch/gesture.h`](watch/gesture.h) recognises two double punches from the accelerometer: forward and towards the
screen side. It is integer only, with no globals and no firmware calls.

- Call `gs_punches_init()` with the sample rate, then pass each sample to `gs_punches()`. It returns `GS_FORWARD` or
  `GS_SIDE` once per gesture.
- Sample at 50 Hz or more; slower rates miss forward punches.
- The rule prefers a missed gesture to a false one: hold the arm still, punch twice, hold still again. Its limits were
  tuned on one person's recordings.
- [`watch/sets_timer.c`](watch/sets_timer.c) uses it from a background worker. The Gesture probe test app and
  [`watch/gesture_report.py`](watch/gesture_report.py) record and check your own gestures.

## License

Apache License 2.0; see `LICENSE`. Third-party components and their licenses
are listed in `NOTICE`.

## Documentation

The companion includes local to-do lists. See the [documentation index](docs/README.md) and [to-do guide](docs/todo-sync.md).

<!-- CATALOG:BEGIN (generated by scripts/catalog-readme from docs/catalog/index.html; do not edit) -->
## Band apps

| App | Features | Preview |
|---|---|---|
| **Music** | Plays music stored on the band to Bluetooth earphones it finds and connects to itself.<ul><li>Play music stored on the band to Bluetooth earphones, with transport and volume controls</li><li>Bluetooth popup on the band: discovers, connects, disconnects and rescans earphones</li><li>Resident background player for listening while using other apps or with the screen off</li><li>Track browser and playlists</li><li>Live equalizer for Opus playback</li><li>Phone: import MP3 files or a whole folder in a queue, convert to Opus 128/96/64 kbps or SBC, and send tracks to the band</li><li>Phone: search the library, the band&#x27;s songs and playlists by title or artist; edit playlists stored on the band</li></ul> | <img src="docs/catalog/img/band/music/01-now-playing.png" width="128" alt="Now playing: Alpha / Artist A, progress 0:00/0:00, Bluetooth, volume and menu buttons, Browse row and transport."><br><img src="docs/catalog/img/band/music/04-equalizer-on.png" width="128" alt="Equalizer toggle on (blue); curve +6/0/-3/0/0 on the low bands."> |
| **Home controls** | Smart-home buttons on the band that run Tuya scenes through the phone and report the outcome.<ul><li>Grid of room buttons with icons; a button with several devices opens a list of its commands</li><li>Commands go to the phone as a BLE frame; the outcome comes back in a status file</li><li>Per-button result: Sending, Phone OK as soon as the phone has the command, then Accepted or Failed; No reply, No result or No phone when something is missing</li><li>Phone edits the layout and assigns Tuya scenes to buttons</li></ul> | <img src="docs/catalog/img/band/home-controls/01-grid.png" width="128" alt="Home controls grid of six round buttons (Kitchen, Living room, Climbing wall, Porch, Pool, Office) with icons; long names are clipped mid-scroll."> |
| **Map** | Offline route map with GPS position, driven by a map file the phone prepares from a GPX route or an area.<ul><li>Pan, zoom, rotate and recenter</li><li>Live GPS position with accuracy circle, or an offline estimate along the route without GPS</li><li>Track playback and pace targets</li><li>Pop-ups and status messages dim the map behind them</li><li>Phone: import GPX, choose layers and size budget, area selector, library, send to band</li></ul> | <img src="docs/catalog/img/band/map/05-gps-fix.png" width="128" alt="GPS fix shown as a blue dot with white ring on the route, green progress line at the top."> |
| **To-do** | Shows and checks the companion&#x27;s local to-do lists on the band, syncing changes back.<ul><li>Lists with progress, items, long item detail</li><li>Checking items and pending-sync note</li><li>Empty list state</li><li>Phone: local list editing, reminders and sync status</li></ul> | <img src="docs/catalog/img/band/todo/01-lists.png" width="128" alt="To-do lists with progress counts for Groceries, Work and General."> |
| **Shortcuts** | A grid of up to eight app shortcuts, on the Hub or inside a tile.<ul><li>Grid with icons and labels</li><li>Cell picker, placeholders for missing apps</li><li>Launching an app from a cell</li><li>Phone: fill the cells from the installed apps</li></ul> | <img src="docs/catalog/img/band/shortcuts/01-grid.png" width="128" alt="Shortcuts in the Hub: Home controls, To-do and Level, with empty cells for more apps."> |
| **Sets timer** | Workout timer for sets, sides and rest periods, with a built-in climbing routine.<ul><li>Setup of sets, rest and optional timed sides</li><li>Up to five saved sets, named by number or typed with the Keyboard app</li><li>Working, rest countdown and ready warning</li><li>Pause and Resume, by button or by punching twice towards the screen side</li><li>Punch twice forward for the main button, also with the screen off</li><li>Finish screen with Again to restart the workout</li><li>Climbing routine &quot;Emil&#x27;s Sub-Max&quot;: six finger-grip exercises with the next one shown during rest</li></ul> | <img src="docs/catalog/img/band/sets-timer/01-setup.png" width="128" alt="Setup: Set 3, Set rest 2:00, Side 1 Off, Side rest 0:00, Side 2 0:00, Start button."> |
| **Level** | Spirit level using the band&#x27;s accelerometer.<ul><li>Live bubble with X/Y angles and inclination</li><li>Hold to lock a reading, calibrate and clear</li><li>Tunable thresholds</li></ul> | <img src="docs/catalog/img/band/level/01-live.png" width="128" alt="Live spirit level: blue bubble in crosshair circle, X/Y degrees, inclination 6.50 deg, Hold and Calib buttons."> |
| **Photo** | Remote camera: takes pictures with the phone&#x27;s camera and shows them on the band.<ul><li>Shutter and self-timer controls</li><li>Picture-size selection, cached pictures and latest-photo request</li><li>Tap the picture to hide the controls; double tap zooms; arrows step through kept pictures</li><li>Messages when the phone or camera does not answer</li></ul> | <img src="docs/catalog/img/band/photo/04-shown.png" width="128" alt="Illustrative composite with captured app controls; photo by Nathan Anderson (Unsplash: https://unsplash.com/photos/SDCPcgB0B5I). Colors approximate the band’s palette."> |
| **Reader** | Reads documents, PDFs and pictures on the band, offline.<ul><li>Opens on the last document read, with Continue at the saved position</li><li>Library of up to 20 documents; long names scroll</li><li>Tap a page for the position bar, zoom and previous / next buttons</li><li>Dark or light pages; storage popup</li><li>Phone: upload text, PDF, Office, EPUB and picture files, remove documents and set a storage limit</li></ul><br><b>Credits:</b> Based on <a href="https://github.com/z4hida1i/fit3-reader">Fit3 Reader</a> by <a href="https://github.com/z4hida1i">z4hida1i</a> (band reader and phone document conversion, Apache-2.0), modified here. | <img src="docs/catalog/img/band/reader/02-home.png" width="128" alt="Reader home: the document being read with its position (12 / 40), the Library with 5 documents, and Continue."> |
| **Keyboard** | Reply keyboard for notifications: types a short reply with swipe or taps and predicts words in Portuguese or English.<ul><li>QWERTY with swipe typing and word chips, or a T9 pad with predictions or multi-tap</li><li>Symbols page; accents come from the predicted words</li><li>Brazilian Portuguese or English, switched with the language chip</li><li>Opens from the notification &quot;Write reply&quot; row and sends the text as the reply</li><li>Phone: choose the reply keyboard and the dictionaries to install</li></ul><br><b>Credits:</b> Based on <a href="https://github.com/z4hida1i/fit3-ask-ai">Ask AI for Galaxy Fit3</a> by <a href="https://github.com/z4hida1i">z4hida1i</a> (keyboard screen and swipe recognizer), and built with <a href="https://github.com/yksen/fit3-toolkit">fit3-toolkit</a> by yksen (band UI headers, app builder, accent font). | <img src="docs/catalog/img/band/keyboard/01-qwerty.png" width="128" alt="QWERTY with &quot;nao&quot; typed and the chips nao / na / no above the keys; T9, space and Send on the bottom row."> |
| **WhatsApp viewer** | Shows the pictures sent in WhatsApp notifications on the band.<ul><li>Lists the WhatsApp notifications that carry a picture</li><li>Opens a picture; a double tap zooms and arrows step through stacked pictures</li><li>History of earlier pictures</li><li>Arms the WhatsApp notification action after each reset</li></ul> | <img src="docs/catalog/img/band/whatsapp-viewer/01-list.png" width="128" alt="WhatsApp notices: the sample contacts Sam and Alex, Scan, Next and History buttons."> |
<!-- CATALOG:END -->

### Also included

**More band apps**

- **Battery:** battery graph, drain per day, last charge and estimated time left.
- **ntfy viewer:** ntfy notifications and their pictures.
- **Storage manager:** lets the companion browse, upload, download, move and delete files on the band.
- **Counter, Dice, Tennis Score and Mars Production:** small apps from [fit3-toolkit](https://github.com/yksen/fit3-toolkit).

**Custom firmware**

- Application Hub in place of World Clock, with 16 app slots, and five tiles that can each show a band app.
- Caller name on the call screen for WhatsApp and phone calls (v1.3).
- **Write reply** row on notifications, opening the keyboard app you choose (v1.2 or newer).

**Companion**

- Installs, updates and removes band apps in a queue, and adds custom apps from a `.f3x` file.
- Flashes firmware over Bluetooth, with verification before you install it.
