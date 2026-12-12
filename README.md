# Fit3 Workbench

Android companion and band applications for Galaxy Fit3 firmware R390XXU0AZA3.
The band code uses the pinned Apache-2.0 fit3-toolkit revision listed in
`sources.lock.json`. This project is not affiliated with Samsung. Firmware
patching and installation can make a device unusable; use at your own risk.

## Download

See [GitHub releases](https://github.com/gustavollps/Fit3-Workbench/releases) for
downloadable builds. The companion APK includes all 13 regular band apps,
community stock AZA3 firmware and the latest catalogued custom firmware. The
optional ZIP also supplies those files separately for computer-based flashing.
Read the [setup guide](docs/release-start-here.md) first: the established first
flash from stock uses a factory reset and computer; first flashing from this
companion alone is unverified. Firmware is experimental, contains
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

Run `scripts/build-public-apk --stock /path/to/stock-aza3.bin --custom /path/to/out-music-native-3.bin`
with the Docker build image available. This copies the existing pinned firmware
files without compiling them, embeds both, and builds
and tests a non-debuggable release APK, excludes private provisioning and the
local Routes key, signs it and checks its bundled apps. Back up both ignored
`.cache/signing/public-release.keystore` and `.cache/signing/public-release.pass`
privately: subsequent public updates must use this same key. Never upload them.

Package the verified APK and the exact catalogued firmware files:

```sh
python3 scripts/package-release.py \
  --apk build/public-release/Fit3-Workbench-0.1.0.apk \
  --stock /path/to/stock-aza3.bin \
  --custom /path/to/out-music-native-3.bin \
  --guide docs/release-start-here.md \
  --notes docs/release-notes-0.1.0.md \
  --output build/github-release-0.1.0
```

Upload the resulting APK and `SHA256SUMS`, with the ZIP as an optional separate-file
bundle, to a GitHub release tagged
`v0.1.0`, and paste the generated release notes. Mark this initial release as a
pre-release pending fresh device validation. GitHub's automatic source archives
do not include the APK or firmware. Packaging does not publish or push anything.

## License

Apache License 2.0; see `LICENSE`. Third-party components and their licenses
are listed in `NOTICE`.

## Documentation

The companion includes local to-do lists. See the [documentation index](docs/README.md) and [to-do guide](docs/todo-sync.md).

<!-- CATALOG:BEGIN (generated by scripts/catalog-readme from docs/catalog/index.html; do not edit) -->
## Band apps

| App | Features | Preview |
|---|---|---|
| **Music** | Plays music stored on the band to Bluetooth earphones.<ul><li>Play music stored on the band to Bluetooth earphones, with transport and volume controls</li><li>Resident background player for listening while using other apps or with the screen off</li><li>Track browser and playlists</li><li>Live equalizer for Opus playback</li><li>Phone: import MP3, convert to Opus, manage the music library and send tracks to the band</li><li>Phone: choose earphones and manage songs and playlists on the band</li></ul> | <img src="docs/catalog/img/band/music/01-now-playing.png" width="128" alt="Now playing: Beta / Artist B, progress 0:00/0:00, Browse row, transport with pause highlighted."><br><img src="docs/catalog/img/band/music/04-equalizer-on.png" width="128" alt="Equalizer toggle on (blue); curve +6/0/-3/0/0 on the low bands."> |
| **Home controls** | Smart-home buttons on the band that run Tuya scenes through the phone and report the outcome.<ul><li>Grid of room buttons with icons</li><li>Per-button result: Sending, Accepted, Failed, No reply, No phone</li><li>Phone edits the layout and assigns Tuya scenes to buttons</li></ul> | <img src="docs/catalog/img/band/home-controls/01-grid.png" width="128" alt="Home controls grid of six round buttons (Kitchen, Living room, Climbing wall, Porch, Pool, Office) with icons; long names are clipped mid-scroll."> |
| **Map** | Offline route map with GPS position, driven by a map file the phone prepares from a GPX route or an area.<ul><li>Pan, zoom, rotate and recenter</li><li>Live GPS position with accuracy circle and permission prompts</li><li>Track playback and pace targets</li><li>Phone: import GPX, choose layers and size budget, area selector, library, send to band</li></ul> | <img src="docs/catalog/img/band/map/05-gps-fix.png" width="128" alt="GPS fix shown as a blue dot with white ring on the route, green progress line at the top."> |
| **To-do** | Shows and checks the companion&#x27;s local to-do lists on the band, syncing changes back.<ul><li>Lists with progress, items, long item detail</li><li>Checking items and pending-sync note</li><li>Empty list state</li><li>Phone: local list editing, reminders and sync status</li></ul> | <img src="docs/catalog/img/band/todo/01-lists.png" width="128" alt="To-do lists with progress counts for Groceries, Work and General."> |
| **Shortcuts** | A grid of up to eight app shortcuts, on the Hub or inside a tile.<ul><li>Grid with icons and labels</li><li>Cell picker, placeholders for missing apps</li><li>Launching an app from a cell</li><li>Phone: fill the cells from the installed apps</li></ul> | <img src="docs/catalog/img/band/shortcuts/01-grid.png" width="128" alt="Shortcuts in the Hub: Home controls, To-do and Level, with empty cells for more apps."> |
| **Sets timer** | Workout timer for series and rest periods.<ul><li>Setup of series, rest and optional work time</li><li>Working, rest countdown and ready warning</li><li>Timed work mode and the finish summary</li></ul> | <img src="docs/catalog/img/band/sets-timer/01-setup.png" width="128" alt="Setup: Series 3, Rest between 2:00, Work time Off, Start button."> |
| **Level** | Spirit level using the band&#x27;s accelerometer.<ul><li>Live bubble with X/Y angles and inclination</li><li>Hold to lock a reading, calibrate and clear</li><li>Tunable thresholds</li></ul> | <img src="docs/catalog/img/band/level/01-live.png" width="128" alt="Live spirit level: blue bubble in crosshair circle, X/Y degrees, inclination 6.50 deg, Hold and Calib buttons."> |
| **Photo** | Remote camera: takes pictures with the phone&#x27;s camera and shows them on the band.<ul><li>Shutter and self-timer controls</li><li>Picture-size selection, cached pictures and latest-photo request</li><li>Zoom, pan and browsing of received pictures</li><li>Messages when the phone or camera does not answer</li></ul> | <img src="docs/catalog/img/band/photo/04-shown.png" width="128" alt="Illustrative composite with captured app controls; photo by Nathan Anderson (Unsplash: https://unsplash.com/photos/SDCPcgB0B5I). Colors approximate the band’s palette."> |
<!-- CATALOG:END -->
