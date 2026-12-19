#!/usr/bin/env python3
"""Keep the Option Coverage table in docs/dev/CI_CD.md complete.

Every `option(...)` in the top-level CMakeLists.txt must appear in that table
(either as "exercised by <config>" or with an explicit reason for not being
gated). Every `-D` flag passed from .github/workflows must also be accounted
for: either it is a table row or it is a standard CMake/CTest variable listed
below. The table is the record of decisions that used to be rediscovered one
option at a time.

Usage: scripts/ci/check-option-table.py
Exit 0 when every option and workflow flag is accounted for, 1 otherwise.
"""

import os
import re
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))
CMAKE = os.path.join(REPO_ROOT, "CMakeLists.txt")
CI_DOC = os.path.join(REPO_ROOT, "docs", "dev", "CI_CD.md")
WORKFLOWS = os.path.join(REPO_ROOT, ".github", "workflows")

# `-D` names used by workflows that are not project switches and therefore do
# not belong in the Option Coverage table. Each entry needs a reason.
NON_OPTION_FLAGS = {
    "CMAKE_BUILD_TYPE": "standard CMake build type",
    "CMAKE_C_FLAGS": "standard CMake compiler flags",
    "CMAKE_CXX_FLAGS": "standard CMake compiler flags",
    "CMAKE_EXE_LINKER_FLAGS": "standard CMake linker flags",
    "CMAKE_EXPORT_COMPILE_COMMANDS": "standard CMake compile-commands switch",
    "BUILD_TESTING": "CTest's own switch; used only to skip dependency tests",
    "UVHTTP_STRINGIFY": "preprocessor macro for cppcheck, not a CMake option",
}

# Same idea for whole namespaces: cppcheck is fed feature macros with -D, but
# those are preprocessor defines, not CMake cache variables.
NON_OPTION_PREFIXES = {
    "UVHTTP_FEATURE_": "preprocessor feature define for cppcheck",
}


def is_non_option(name):
    if name in NON_OPTION_FLAGS:
        return True
    return any(name.startswith(p) for p in NON_OPTION_PREFIXES)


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


def flags_from_workflows():
    """Return {NAME: "path:line"} for every -DNAME in the workflow files."""
    flags = {}
    for root, _dirs, files in os.walk(WORKFLOWS):
        for name in sorted(files):
            if not name.endswith((".yml", ".yaml")):
                continue
            path = os.path.join(root, name)
            rel = os.path.relpath(path, REPO_ROOT)
            with open(path, encoding="utf-8") as f:
                for lineno, line in enumerate(f, 1):
                    for match in re.finditer(
                            r"-D\s*([A-Za-z_][A-Za-z0-9_]*)", line):
                        flags.setdefault(match.group(1), f"{rel}:{lineno}")
    return flags


def main():
    declared = options_from_cmake()
    listed = options_from_table()
    used = flags_from_workflows()
    failed = False

    for name in declared:
        if name not in listed:
            print(f"{name}: CMake option not in the Option Coverage table "
                  f"(docs/dev/CI_CD.md)")
            failed = True

    for name in sorted(used):
        if name in listed or is_non_option(name):
            continue
        print(f"{name}: -D flag at {used[name]} is neither in the Option "
              f"Coverage table nor an allowed standard variable")
        failed = True

    if failed:
        return 1
    print(f"option table covers all {len(declared)} CMake options; "
          f"{len(used)} -D flags in workflows accounted for")
    return 0


if __name__ == "__main__":
    sys.exit(main())
