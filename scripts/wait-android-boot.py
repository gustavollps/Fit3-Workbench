#!/usr/bin/env python3
"""Run inside the isolated emulator container: wait for boot event, without sleep polling."""
import subprocess

def wait_event(tag, marker):
    process = subprocess.Popen([
        "/sdk/platform-tools/adb", "-s", "emulator-5554", "shell", "logcat",
        "-b", "events", "-v", "brief", "-s", tag + ":I",
    ], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    try:
        for line in process.stdout:
            if marker in line:
                print("Android emulator readiness event: " + tag, flush=True)
                return
        raise SystemExit("Emulator log stream ended before readiness event")
    finally:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


wait_event("boot_progress_enable_screen", "boot_progress_enable_screen")
wait_event("am_user_state_changed", "[0,3]")
