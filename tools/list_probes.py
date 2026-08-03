#!/usr/bin/env python3
"""List connected SEGGER J-Link probes through the pinned pylink library."""

import sys

import pylink
from devtools import find_jlink_library


def main():
    library = pylink.library.Library(str(find_jlink_library()))
    jlink = pylink.JLink(lib=library)
    serials = sorted(int(info.SerialNumber) for info in jlink.connected_emulators())
    if serials:
        print("Connected J-Link probes: " + ", ".join(str(s) for s in serials))
    else:
        print("Connected J-Link probes: none")
    return 0


if __name__ == "__main__":
    sys.path.insert(0, __file__.rsplit("/", 1)[0])
    sys.exit(main())
