#!/usr/bin/env python3
"""Run the pinned toolkit's F3X builder with this project's image limit.

The toolkit source is never modified. F3X_TOOLKIT selects a checked-out toolkit;
the normal container uses /opt/fit3-toolkit. The binary format is unchanged.
"""
import os
import sys
from pathlib import Path

toolkit = Path(os.environ.get("F3X_TOOLKIT", "/opt/fit3-toolkit")).resolve()
sys.path.insert(0, str(toolkit / "src/f3x"))
import f3x
import build_f3x

# Keep this in sync with the checked Hub overlay and F3x.parse.
assert f3x.MAX_IMAGE == 0x8000, "unexpected toolkit image limit"
f3x.MAX_IMAGE = 0x20000
sys.exit(build_f3x.main())
