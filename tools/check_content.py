#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
"""Fail if git holds files that docs/CONTENT_POLICY.md keeps out of the repository.

    python3 tools/check_content.py                       the tracked files (runs as a CTest)
    python3 tools/check_content.py --history [REV ...]   every file of every commit, of all refs or REV

It goes by the names of files. Without a git checkout (a source tarball, say) there is nothing to check.
"""
import argparse
import fnmatch
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

OUR_PACK = "Expansions/GrooveMind Fills.gmpak/"
PACKS = "Expansions/*.gmpak/*"
# (pattern, why). A pattern without "/" is matched against the name of the file, in any case.
KEPT_OUT = (
    (PACKS, "a pack that is not GrooveMind's own to give away, or can be rebuilt"),
    ("Expansions/*.gmpak.build/*", "build output"),
    ("*.exs", "sampler instrument of another product"),
    ("*.nki", "sampler instrument of another product"),
    ("*.nkx", "sample library of another product"),
    ("*.nkc", "sample library of another product"),
    ("*.dpst", "preset of another product"),
    ("*.aupreset", "preset of another product"),
    ("*.patch", "preset of another product"),
    ("*.pst", "preset of another product"),
)


def git(*args):
    return subprocess.run(["git", "-C", str(ROOT), *args], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          check=True).stdout.decode("utf-8", "surrogateescape")


def offence(path):
    """Why git must not hold `path`, or None."""
    name = path.rsplit("/", 1)[-1].lower()
    for pattern, why in KEPT_OUT:
        if fnmatch.fnmatchcase(path if "/" in pattern else name, pattern) \
                and not (pattern == PACKS and path.startswith(OUR_PACK)):
            return why
    return None


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--history", nargs="*", metavar="REV", help="check the commits of REV (default: all refs) instead")
    args = ap.parse_args(argv)
    try:
        git("rev-parse", "--git-dir")
    except (OSError, subprocess.CalledProcessError) as exc:
        if (ROOT / ".git").exists():
            why = (getattr(exc, "stderr", None) or b"").decode("utf-8", "replace").strip() or exc
            print("content policy: not checked, git cannot read this checkout: %s" % why)
            return 2
        print("content policy: skipped, no git checkout")
        return 0
    try:
        if args.history is None:
            paths = [p for p in git("ls-files", "-z").split("\0") if p]
        else:
            # Commit by commit: `rev-list --objects` names a file only once, however often it was renamed.
            # -m shows what a merge changed against each parent.
            names = git("log", "-z", "--format=", "--name-only", "--no-renames", "-m", "--root",
                        *(args.history or ["--all"]), "--").split("\0")
            paths = sorted({name.strip("\n") for name in names} - {""})
    except subprocess.CalledProcessError as exc:
        print("content policy: %s" % exc.stderr.decode("utf-8", "replace").strip())
        return 2
    bad = [(path, why) for path in paths if (why := offence(path))]
    for path, why in bad:
        print("%s (%s)" % (path, why))
    print("content policy: %d of %d files break docs/CONTENT_POLICY.md" % (len(bad), len(paths)) if bad
          else "content policy: %d files, nothing that has to stay out" % len(paths))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
