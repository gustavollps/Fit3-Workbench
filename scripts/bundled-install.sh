#!/bin/bash

make android

adb install android/app/build/outputs/apk/debug/app-debug.apk
