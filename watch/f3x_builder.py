#!/usr/bin/env python3
"""Run the pinned toolkit's F3X builder with this project's image limit.

The toolkit source is never modified. F3X_TOOLKIT selects a checked-out toolkit;
the normal container uses /opt/fit3-toolkit. The binary format is unchanged.
--version V stamps V in the header's reserved bytes after the build (watch/f3x_version.py);
--check also prints the stamped version.
"""
import os
import sys
from pathlib import Path

toolkit = Path(os.environ.get("F3X_TOOLKIT", "/opt/fit3-toolkit")).resolve()
sys.path.insert(0, str(toolkit / "src/f3x"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import f3x
import build_f3x
import f3x_version

# Keep this in sync with the checked Hub overlay and F3x.parse.
assert f3x.MAX_IMAGE == 0x8000, "unexpected toolkit image limit"
f3x.MAX_IMAGE = 0x20000


def main(argv):
    args = list(argv); version = None
    if "--version" in args:
        i = args.index("--version")
        if i + 1 >= len(args) or "--check" in args:
            sys.exit("--version needs a value and a build (not --check)")
        version = args[i + 1]; del args[i:i + 2]
        if not f3x_version.VERSION.match(version):
            sys.exit("--version: 1..10 characters of 0-9 A-Z a-z . + _ -")
    code = build_f3x.main(args)
    valued = {"--name", "--icon", "--icon-kind"}  # the toolkit's options that take a value
    positional = [a for i, a in enumerate(args) if not a.startswith("--") and (i == 0 or args[i - 1] not in valued)]
    if code == 0 and "--check" in args:
        print("version: %s" % (f3x_version.read(open(positional[0], "rb").read()) or "none"))
    elif code == 0 and version:
        out = positional[1]
        with open(out, "rb") as f:
            data = f.read()
        with open(out, "wb") as f:
            f.write(f3x_version.stamp(data, version))
        print("stamped version %s" % version)
    return code


sys.exit(main(sys.argv[1:]))
