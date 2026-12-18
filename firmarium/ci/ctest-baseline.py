#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare a CTest run's failures with a baseline of known failures.

Reads BUILD/Testing/Temporary/LastTestsFailed.log (one "<index>:<name>"
line per failed test) and the baseline (one test name per line, '#'
comments). Exits 1 when a test outside the baseline failed, and lists the
baseline tests that passed so the baseline can shrink. Writes a summary to
$GITHUB_STEP_SUMMARY when it is set.
"""

import argparse
import os
import sys
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("baseline", type=Path)
    args = parser.parse_args()
    failed_log = args.build / "Testing/Temporary/LastTestsFailed.log"
    failed = set()
    if failed_log.is_file():
        for line in failed_log.read_text().splitlines():
            if ":" in line:
                failed.add(line.split(":", 1)[1].strip())
    baseline = {line.strip() for line in args.baseline.read_text().splitlines()
                if line.strip() and not line.startswith("#")}
    new = sorted(failed - baseline)
    fixed = sorted(baseline - failed)
    known = sorted(failed & baseline)
    lines = [f"check-unit: {len(failed)} failed, {len(known)} in the runner baseline, {len(new)} new"]
    lines += [f"- NEW failure: {name}" for name in new]
    lines += [f"- baseline test passed (shrink the baseline): {name}" for name in fixed]
    text = "\n".join(lines)
    print(text)
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as f:
            f.write("### " + lines[0] + "\n" + "\n".join(lines[1:]) + "\n")
    return 1 if new else 0


if __name__ == "__main__":
    sys.exit(main())
