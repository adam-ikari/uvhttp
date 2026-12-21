#!/usr/bin/env python3
"""Keep documented test counts equal to the real ctest count.

Docs state things like "passes 140/140 CTest targets" (EN) or "140/140 个
CTest 目标" (ZH). Those numbers go stale whenever a test is added, and the
doc-sync check only compares EN/ZH structure, not truth.

A line carrying `<!-- test-count: ignore -->` is skipped: a doc that quotes
the count of another configuration on purpose can opt out explicitly instead
of relying on the scanner's heuristics.

Usage: scripts/ci/check-doc-test-counts.py [build-dir]
Exit 0 when every count matches (or none are found), 1 otherwise.
"""

import os
import re
import subprocess
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))

SKIP_DIRS = {"node_modules", ".vitepress", ".doxygen", "generated",
            "weekly", "releases"}
SKIP_FILES = {"CHANGELOG.md"}


def actual_test_count(build_dir):
    out = subprocess.run(
        ["ctest", "--test-dir", build_dir, "-N"],
        capture_output=True, text=True, check=False)
    if out.returncode != 0:
        raise SystemExit(f"ctest -N failed in {build_dir}: {out.stderr.strip()}")
    matches = re.findall(r"Total Tests:\s*(\d+)", out.stdout)
    if not matches:
        raise SystemExit(f"could not find 'Total Tests' in ctest -N output")
    return int(matches[-1])


def doc_files():
    for root, dirs, files in os.walk(os.path.join(REPO_ROOT, "docs")):
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
        for name in files:
            if name.endswith(".md") and name not in SKIP_FILES:
                yield os.path.join(root, name)
    for name in ("README.md", "README_CN.md"):
        path = os.path.join(REPO_ROOT, name)
        if os.path.exists(path):
            yield path


# "140/140 CTest targets", "140/140 个 CTest 目标", "tests 140/140"
COUNT_RE = re.compile(
    r"(\d{2,4})/\1(?=[^0-9\n]{0,24}(?:CTest|ctest|[Tt]ests?|测试))")


def main():
    build_dir = sys.argv[1] if len(sys.argv) > 1 else "build"
    if not os.path.isabs(build_dir):
        build_dir = os.path.join(REPO_ROOT, build_dir)
    expected = actual_test_count(build_dir)

    bad = []
    for path in doc_files():
        with open(path, encoding="utf-8", errors="ignore") as f:
            for line_no, line in enumerate(f, 1):
                # Version-history rows quote the count of their release.
                if line.lstrip().startswith("| **v"):
                    continue
                if "test-count: ignore" in line:
                    continue
                for m in COUNT_RE.finditer(line):
                    if int(m.group(1)) != expected:
                        rel = os.path.relpath(path, REPO_ROOT)
                        bad.append((rel, line_no, m.group(0)))

    for rel, line_no, text in bad:
        print(f"{rel}:{line_no}: documented {text}, actual {expected}/{expected}")
    if bad:
        return 1
    print(f"test counts in docs match ctest ({expected}/{expected})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
