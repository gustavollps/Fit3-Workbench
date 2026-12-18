#!/bin/bash
# Builds the companion APK and installs it. A failed build stops here, so an older APK left in the output folder is never installed.
set -euo pipefail

make android

adb install android/app/build/outputs/apk/debug/app-debug.apk
