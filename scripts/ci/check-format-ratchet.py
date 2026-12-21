#!/usr/bin/env python3
"""Ratchet clang-format violations instead of demanding a clean tree.

The tree is not clang-format clean under any available clang-format version
(14, 18 and the NDK's 18.0.3 all disagree with parts of it), so a plain
`--dry-run --Werror` gate is red forever and gets ignored. This keeps a
per-file baseline and fails only when a file gets *worse*. Counts are
version-dependent, so the baseline records the clang-format major version and
a mismatch is an error, not a silent pass.

Usage:
  scripts/ci/check-format-ratchet.py            # check
  scripts/ci/check-format-ratchet.py --update   # rewrite baseline (same version)
  scripts/ci/check-format-ratchet.py --update --force  # allow raising entries

--update refuses to raise any file's baseline (the ratchet only turns one
way); --force is for the rare case where a dependency's formatting change is
accepted deliberately.
"""

import json
import os
import subprocess
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))
BASELINE = os.path.join(REPO_ROOT, "scripts", "ci",
                       "clang-format-baseline.json")
SCOPE_DIRS = ("src", "include")
SCOPE_EXTRA = ("test/unit",)
EXTENSIONS = (".c", ".h", ".cpp")


def clang_format_version():
    out = subprocess.run(["clang-format", "--version"],
                         capture_output=True, text=True, check=True).stdout
    # "clang-format version 18.1.8" / "Android (...) clang-format version 18.0.3"
    for token in out.split():
        if token[:1].isdigit():
            return int(token.split(".")[0])
    raise SystemExit(f"cannot parse clang-format version: {out.strip()}")


def tracked_files():
    out = subprocess.run(
        ["git", "-C", REPO_ROOT, "ls-files", *SCOPE_DIRS, *SCOPE_EXTRA],
        capture_output=True, text=True, check=True).stdout
    return sorted(p for p in out.splitlines() if p.endswith(EXTENSIONS))


def violation_count(path):
    out = subprocess.run(
        ["clang-format", "--dry-run", "--Werror",
         os.path.join(REPO_ROOT, path)],
        capture_output=True, text=True, check=False)
    # One line per violation: "<path>:<line>:<col>: error: ... [-Wclang-...]"
    return sum(1 for line in out.stderr.splitlines()
               if "-Wclang-format-violations" in line)


def main():
    args = sys.argv[1:]
    update = "--update" in args
    force = "--force" in args
    version = clang_format_version()

    baseline = {"version": version, "files": {}}
    if os.path.exists(BASELINE):
        with open(BASELINE, encoding="utf-8") as f:
            baseline = json.load(f)
    if not update and baseline.get("version") != version:
        raise SystemExit(
            f"clang-format {version} != baseline version "
            f"{baseline.get('version')}: regenerate with --update using the "
            f"project's pinned version, or install it")

    current = {}
    worse = []
    for path in tracked_files():
        count = violation_count(path)
        current[path] = count
        allowed = baseline.get("files", {}).get(path, 0)
        if count > allowed:
            worse.append((path, allowed, count))

    if update:
        # The ratchet only turns one way: updating must not bless new debt.
        raised = [(path, allowed, current.get(path, 0))
                  for path, allowed in baseline.get("files", {}).items()
                  if current.get(path, 0) > allowed]
        raised += [(path, 0, count) for path, count in current.items()
                   if path not in baseline.get("files", {}) and count > 0]
        if raised and not force:
            for path, allowed, count in raised:
                print(f"{path}: refusing to raise baseline "
                      f"{allowed} -> {count} (use --force)")
            return 1
        with open(BASELINE, "w", encoding="utf-8") as f:
            json.dump({"version": version, "files": current}, f,
                      indent=2, sort_keys=True)
            f.write("\n")
        print(f"baseline updated: {len(current)} files, "
              f"{sum(current.values())} violations (clang-format {version})")
        return 0

    if worse:
        for path, allowed, count in worse:
            print(f"{path}: clang-format violations {allowed} -> {count}")
        return 1

    print(f"no new clang-format violations "
          f"(baseline {sum(baseline.get('files', {}).values())}, "
          f"current {sum(current.values())}, clang-format {version})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
