#!/usr/bin/env python3
"""Keep the Option Coverage table in docs/dev/CI_CD.md complete.

Every `option(...)` in the top-level CMakeLists.txt must appear in that table
(either as "exercised by <config>" or with an explicit reason for not being
gated). The table is the record of decisions that used to be rediscovered one
option at a time.

Usage: scripts/ci/check-option-table.py
Exit 0 when every option is listed, 1 otherwise.
"""

import os
import re
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))
CMAKE = os.path.join(REPO_ROOT, "CMakeLists.txt")
CI_DOC = os.path.join(REPO_ROOT, "docs", "dev", "CI_CD.md")


def options_from_cmake():
    text = open(CMAKE, encoding="utf-8").read()
    return sorted(set(re.findall(
        r"^\s*option\(\s*([A-Z0-9_]+)", text, re.M)))


def options_from_table():
    text = open(CI_DOC, encoding="utf-8").read()
    listed = set()
    for line in text.splitlines():
        # table rows only: | `NAME` ... | ... |
        if not line.startswith("| `"):
            continue
        first_cell = line.split("|")[1]
        listed.update(re.findall(r"`([A-Z0-9_]+)`", first_cell))
    return listed


def main():
    declared = options_from_cmake()
    listed = options_from_table()
    missing = [o for o in declared if o not in listed]
    if missing:
        for name in missing:
            print(f"{name}: CMake option not in the Option Coverage table "
                  f"(docs/dev/CI_CD.md)")
        return 1
    print(f"option table covers all {len(declared)} CMake options")
    return 0


if __name__ == "__main__":
    sys.exit(main())
