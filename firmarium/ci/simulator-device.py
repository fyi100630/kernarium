#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Print the UDID of the Simulator device to test on.

Reads `xcrun simctl list devices available -j` on stdin and picks, from the
newest iOS runtime that has one, an iPad Pro 11-inch (M5), else any iPad,
else any iPhone.
"""

import json
import re
import sys

PREFERENCES = ("iPad Pro 11-inch (M5)", "iPad", "iPhone")


def runtime_version(identifier: str) -> tuple[int, ...]:
    match = re.search(r"iOS-([0-9-]+)$", identifier)
    return tuple(int(part) for part in match.group(1).split("-")) if match else ()


def main() -> int:
    devices = json.load(sys.stdin)["devices"]
    runtimes = sorted((r for r in devices if ".iOS-" in r), key=runtime_version, reverse=True)
    for want in PREFERENCES:
        for runtime in runtimes:
            for device in devices[runtime]:
                if want in device.get("name", "") and device.get("isAvailable", True):
                    print(device["udid"])
                    return 0
    print("no iOS Simulator device is available", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
