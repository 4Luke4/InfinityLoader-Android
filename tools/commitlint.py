#!/usr/bin/env python3
"""Validate commit messages / PR titles against Conventional Commits 1.0.0.

Why a local script instead of a marketplace action? It has no third-party
supply-chain exposure, runs in about a second without installing Nix, and uses the
same grammar as tools/release.py (which derives version bumps from these messages).

Usage:
  commitlint.py --range BASE..HEAD     # every non-merge commit in the range
  commitlint.py --title "feat: x"      # a single subject line (e.g. a PR title)
  commitlint.py --message-file FILE    # a commit message file (git hook style)
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys

# Keep in sync with .gitmessage and the CONTRIBUTING.md table.
TYPES = ("feat", "fix", "perf", "refactor", "docs", "style", "test", "build", "ci", "chore", "revert")
# Hard limit for the subject. GitHub appends " (#123)" when squash-merging a PR, so
# titles may be a little longer than the 72 recommended for hand-written commits.
MAX_SUBJECT = 100

HEADER = re.compile(r"^(?P<type>[a-z]+)(?:\((?P<scope>[a-z0-9][a-z0-9._/-]*)\))?(?P<bang>!)?: (?P<desc>\S.*)$")


def problems_in_subject(subject: str) -> list[str]:
    match = HEADER.match(subject)
    if not match:
        return [
            "does not match '<type>(<scope>)!: <description>' (lower-case type, "
            "optional scope, colon + single space, then a description)"
        ]
    found = []
    if match["type"] not in TYPES:
        found.append(f"unknown type '{match['type']}' (allowed: {', '.join(TYPES)})")
    if len(subject) > MAX_SUBJECT:
        found.append(f"subject is {len(subject)} characters (max {MAX_SUBJECT})")
    if subject.endswith("."):
        found.append("subject must not end with a period")
    return found


def problems_in_message(message: str) -> list[str]:
    lines = message.splitlines()
    # Ignore comment lines the way git does when it opens the template.
    lines = [line for line in lines if not line.startswith("#")]
    if not lines or not lines[0].strip():
        return ["empty commit message"]
    found = problems_in_subject(lines[0])
    if len(lines) > 1 and lines[1].strip():
        found.append("the line after the subject must be blank")
    return found


def git_range(rev_range: str) -> list[tuple[str, str]]:
    out = subprocess.run(
        ["git", "log", "--no-merges", "--format=%H%x1f%B%x1e", rev_range],
        capture_output=True, text=True, check=True,
    ).stdout  # fmt: skip
    commits = []
    for record in out.split("\x1e"):
        record = record.strip("\n")
        if record:
            sha, _, message = record.partition("\x1f")
            commits.append((sha, message))
    return commits


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--range")
    group.add_argument("--title")
    group.add_argument("--message-file")
    args = parser.parse_args()

    failures: list[str] = []
    if args.range:
        for sha, message in git_range(args.range):
            for problem in problems_in_message(message):
                failures.append(f"commit {sha[:8]} '{message.splitlines()[0] if message else ''}': {problem}")
    elif args.title:
        failures += [f"title '{args.title}': {p}" for p in problems_in_subject(args.title)]
    else:
        with open(args.message_file, encoding="utf-8") as handle:
            failures += problems_in_message(handle.read())

    if failures:
        for failure in failures:
            print(f"::error title=Conventional Commits violation::{failure}")
            print(f"error: {failure}", file=sys.stderr)
        print("\nSee CONTRIBUTING.md ('Commit messages') and .gitmessage for the rules.", file=sys.stderr)
        return 1
    print("ok: all messages follow Conventional Commits 1.0.0")
    return 0


if __name__ == "__main__":
    sys.exit(main())
