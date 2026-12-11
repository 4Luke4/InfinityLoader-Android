#!/usr/bin/env python3
"""Release automation: SemVer computation, VERSION/CHANGELOG sync, asset guard.

This single stdlib-only script is the source of truth for release policy, so the
GitHub workflow stays a thin wrapper and every rule below can be unit-tested
locally (``python3 -m unittest discover -s tools/tests``).

Sub-commands
------------
next [--pre {alpha,beta,rc}] [--bump {major,minor,patch}]
    Print the next version, derived from the Conventional Commits made since the
    latest *stable* tag.
prepare --version X.Y.Z[-pre.N] [--date YYYY-MM-DD]
    Write VERSION and turn the CHANGELOG ``[Unreleased]`` section (plus the
    commits since the previous tag) into a dated ``[X.Y.Z]`` section.
check [--expect-version X]
    Verify VERSION, CHANGELOG.md and (optionally) an expected version agree.
notes --version X
    Print the CHANGELOG section of version X (used as the GitHub release body).
check-assets PATH...
    Fail if any path is a game/binary artifact that must never be released.

Rules (all from the official specs)
-----------------------------------
* SemVer 2.0.0 (https://semver.org/spec/v2.0.0.html), including precedence (item 11).
* Conventional Commits 1.0.0 -> bump: ``!``/``BREAKING CHANGE`` = major,
  ``feat`` = minor, ``fix``/``perf``/``revert`` = patch. While the version is
  0.y.z the public API is unstable (SemVer item 4), so *breaking* changes bump the
  minor number instead of leaving 0.x.
* Keep a Changelog 1.1.0 (https://keepachangelog.com/en/1.1.0/).
"""

from __future__ import annotations

import argparse
import dataclasses
import datetime as dt
import functools
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERSION_FILE = ROOT / "VERSION"
CHANGELOG_FILE = ROOT / "CHANGELOG.md"

# Official SemVer 2.0.0 regular expression (semver.org, "Is there a suggested
# regular expression"), with the pre-release/build groups made non-capturing where
# we do not need them.
SEMVER_RE = re.compile(
    r"^(?P<major>0|[1-9]\d*)\.(?P<minor>0|[1-9]\d*)\.(?P<patch>0|[1-9]\d*)"
    r"(?:-(?P<pre>(?:0|[1-9]\d*|\d*[a-zA-Z-][0-9a-zA-Z-]*)"
    r"(?:\.(?:0|[1-9]\d*|\d*[a-zA-Z-][0-9a-zA-Z-]*))*))?"
    r"(?:\+(?P<build>[0-9a-zA-Z-]+(?:\.[0-9a-zA-Z-]+)*))?$"
)

PRERELEASE_IDS = ("alpha", "beta", "rc")

# Keep a Changelog section names, in the order they must appear.
CATEGORIES = ("Added", "Changed", "Deprecated", "Removed", "Fixed", "Security")

# Extensions that must never appear in a release (LICENSE.md section 4). Native
# engine libraries (.so) ARE allowed: users need them to patch their own APK.
FORBIDDEN_ASSET_RE = re.compile(
    r"\.(apk|aab|apks|xapk|obb|idsig|jks|keystore|p12|pfx|dex|odex|vdex|art)$", re.IGNORECASE
)


class ReleaseError(Exception):
    """A violated release rule; the message is shown to the user verbatim."""


# --------------------------------------------------------------------------- #
# SemVer
# --------------------------------------------------------------------------- #
@functools.total_ordering
@dataclass(frozen=True)
class SemVer:
    major: int
    minor: int
    patch: int
    pre: tuple[str, ...] = ()

    @classmethod
    def parse(cls, text: str) -> SemVer:
        match = SEMVER_RE.match(text)
        if not match:
            raise ReleaseError(f"'{text}' is not a valid SemVer 2.0.0 version")
        pre = tuple(match["pre"].split(".")) if match["pre"] else ()
        return cls(int(match["major"]), int(match["minor"]), int(match["patch"]), pre)

    @property
    def is_prerelease(self) -> bool:
        return bool(self.pre)

    @property
    def core(self) -> tuple[int, int, int]:
        return (self.major, self.minor, self.patch)

    def __str__(self) -> str:
        base = f"{self.major}.{self.minor}.{self.patch}"
        return f"{base}-{'.'.join(self.pre)}" if self.pre else base

    def _key(self) -> tuple:
        return (self.core, _pre_key(self.pre))

    def __eq__(self, other: object) -> bool:
        return isinstance(other, SemVer) and self._key() == other._key()

    def __lt__(self, other: SemVer) -> bool:
        return self._key() < other._key()

    def __hash__(self) -> int:
        return hash(self._key())


def _pre_key(pre: tuple[str, ...]) -> tuple:
    """Sort key implementing SemVer precedence rules (item 11).

    * A version WITHOUT pre-release is greater than one with it (1.0.0 > 1.0.0-rc.1).
    * Identifiers compare left to right; numeric ones numerically, alphanumeric ones
      lexically in ASCII order, and numeric identifiers sort BEFORE alphanumeric.
    * A longer set of identifiers wins if all preceding ones are equal.
    """
    if not pre:
        return (1,)
    return (0, tuple((0, int(i), "") if i.isdigit() else (1, 0, i) for i in pre))


# --------------------------------------------------------------------------- #
# Conventional Commits
# --------------------------------------------------------------------------- #
HEADER_RE = re.compile(r"^(?P<type>[a-zA-Z]+)(?:\((?P<scope>[^)\n]+)\))?(?P<bang>!)?: (?P<desc>.+)$")
BREAKING_FOOTER_RE = re.compile(r"^BREAKING[ -]CHANGE: ", re.MULTILINE)


@dataclass(frozen=True)
class Commit:
    sha: str
    type: str
    scope: str | None
    description: str
    breaking: bool
    # True when this very commit also edited CHANGELOG.md: its author already wrote
    # the user-facing entry by hand, so generating a second one would duplicate it. With
    # squash merges one commit is one whole pull request, so the hand-written bullets must
    # cover that entire PR (documented in CONTRIBUTING.md).
    curated: bool = False

    @classmethod
    def parse(cls, sha: str, subject: str, body: str) -> Commit | None:
        """Parse a commit message; None if it is not a Conventional Commit."""
        match = HEADER_RE.match(subject.strip())
        if not match:
            return None
        breaking = bool(match["bang"]) or bool(BREAKING_FOOTER_RE.search(body))
        return cls(sha, match["type"].lower(), match["scope"], match["desc"].strip(), breaking)


def bump_for(commits: list[Commit], current: SemVer) -> str | None:
    """Return 'major' | 'minor' | 'patch', or None when nothing is releasable."""
    level: str | None = None
    for commit in commits:
        if commit.breaking:
            # SemVer item 4: below 1.0.0 anything may change, we use minor for it.
            return "minor" if current.major == 0 else "major"
        if commit.type == "feat":
            level = "minor"
        elif commit.type in ("fix", "perf", "revert") and level is None:
            level = "patch"
    return level


def apply_bump(base: SemVer, level: str) -> SemVer:
    if level == "major":
        return SemVer(base.major + 1, 0, 0)
    if level == "minor":
        return SemVer(base.major, base.minor + 1, 0)
    if level == "patch":
        return SemVer(base.major, base.minor, base.patch + 1)
    raise ReleaseError(f"unknown bump level '{level}'")


# --------------------------------------------------------------------------- #
# git helpers
# --------------------------------------------------------------------------- #
def git(*args: str) -> str:
    result = subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, check=False)
    if result.returncode != 0:
        raise ReleaseError(f"`git {' '.join(args)}` failed: {result.stderr.strip()}")
    return result.stdout


def release_tags() -> list[SemVer]:
    """All ``vX.Y.Z[-pre]`` tags that are valid SemVer, ascending."""
    versions = []
    for tag in git("tag", "--list", "v*").split():
        try:
            versions.append(SemVer.parse(tag[1:]))
        except ReleaseError:
            continue  # ignore foreign tags such as "v2-experimental"
    return sorted(versions)


def commits_since(ref: str | None) -> list[Commit]:
    rev_range = f"{ref}..HEAD" if ref else "HEAD"
    # Commits that touched CHANGELOG.md carry a hand-written entry (see Commit.curated).
    curated = set(git("log", "--no-merges", "--format=%H", rev_range, "--", CHANGELOG_FILE.name).split())
    raw = git("log", "--no-merges", "--format=%H%x1f%s%x1f%b%x1e", rev_range)
    commits = []
    for record in raw.split("\x1e"):
        record = record.strip("\n")
        if not record:
            continue
        sha, subject, body = (record.split("\x1f") + ["", ""])[:3]
        commit = Commit.parse(sha, subject, body)
        if commit is None:
            print(f"warning: ignoring non-conventional commit {sha[:8]}: {subject}", file=sys.stderr)
            continue
        commits.append(dataclasses.replace(commit, curated=sha in curated))
    return commits


# --------------------------------------------------------------------------- #
# next
# --------------------------------------------------------------------------- #
def compute_next(tags: list[SemVer], commits: list[Commit], pre: str | None, forced: str | None) -> SemVer:
    """Pure function behind ``next`` (kept separate so it is trivially testable).

    ``commits`` must be the commits since the latest STABLE tag.
    """
    stable = [t for t in tags if not t.is_prerelease]
    current = stable[-1] if stable else SemVer(0, 0, 0)

    level = forced or bump_for(commits, current)
    if level is None:
        raise ReleaseError(
            "no releasable commits since "
            f"{'v' + str(current) if stable else 'the beginning'}: a release needs at least one "
            "`feat`, `fix`, `perf` or `revert` commit (or a breaking change). "
            "Pass --bump to force a level."
        )
    # A stable tag at/after a pre-release of the same core supersedes it. If a
    # pre-release for a HIGHER core already exists (e.g. v0.2.0-rc.1 while the
    # latest stable is v0.1.0) we keep targeting that core, so the series continues.
    target = apply_bump(current, level)
    pre_cores = {t.core for t in tags if t.is_prerelease and t.core > current.core}
    if pre_cores and min(pre_cores) >= target.core:
        target = SemVer(*min(pre_cores))
    if pre is None:
        return target
    if pre not in PRERELEASE_IDS:
        raise ReleaseError(f"--pre must be one of {', '.join(PRERELEASE_IDS)}")
    numbers = [
        int(t.pre[1])
        for t in tags
        if t.core == target.core and len(t.pre) == 2 and t.pre[0] == pre and t.pre[1].isdigit()
    ]
    return SemVer(*target.core, (pre, str((max(numbers) if numbers else 0) + 1)))


def cmd_next(args: argparse.Namespace) -> int:
    tags = release_tags()
    stable = [t for t in tags if not t.is_prerelease]
    ref = f"v{stable[-1]}" if stable else None
    print(compute_next(tags, commits_since(ref), args.pre, args.bump))
    return 0


# --------------------------------------------------------------------------- #
# CHANGELOG
# --------------------------------------------------------------------------- #
UNRELEASED_RE = re.compile(r"^## \[Unreleased\][ \t]*$", re.MULTILINE)
SECTION_RE = re.compile(r"^## \[(?P<version>[^\]]+)\](?: - (?P<date>\d{4}-\d{2}-\d{2}))?[ \t]*$", re.MULTILINE)
LINK_RE = re.compile(r"^\[(?P<label>[^\]]+)\]: (?P<url>\S+)[ \t]*$", re.MULTILINE)


def category_for(commit: Commit) -> str | None:
    """Map a commit to a Keep a Changelog category (None = not user-facing)."""
    if commit.scope == "security" or commit.type == "security":
        return "Security"
    return {
        "feat": "Added",
        "fix": "Fixed",
        "perf": "Changed",
        "refactor": "Changed",
        "revert": "Changed",
    }.get(commit.type) or ("Changed" if commit.breaking else None)


# GitHub's squash-merge appends " (#123)" to the subject. In a Markdown file that is plain text,
# so it is rewritten into a link to the pull request.
PR_REF_RE = re.compile(r"\(#(?P<number>\d+)\)")


def render_entry(commit: Commit, repo_url: str | None = None) -> str:
    scope = f"**{commit.scope}:** " if commit.scope else ""
    breaking = "**BREAKING** " if commit.breaking else ""
    description = commit.description
    if repo_url:
        description = PR_REF_RE.sub(lambda m: f"([#{m['number']}]({repo_url}/pull/{m['number']}))", description)
    return f"- {breaking}{scope}{description}"


def parse_unreleased(text: str) -> dict[str, list[str]]:
    """Split the body of the [Unreleased] section into {category: [bullet lines]}."""
    found: dict[str, list[str]] = {}
    current: str | None = None
    for line in text.splitlines():
        heading = re.match(r"^### (\w+)\s*$", line)
        if heading:
            if heading[1] not in CATEGORIES:
                raise ReleaseError(f"unknown CHANGELOG category '### {heading[1]}'")
            current = heading[1]
            found.setdefault(current, [])
        elif line.strip():
            if current is None:
                raise ReleaseError(f"text outside a '### Category' in [Unreleased]: {line!r}")
            found[current].append(line.rstrip())
    return found


def build_section(version: str, date: str, entries: dict[str, list[str]]) -> str:
    lines = [f"## [{version}] - {date}", ""]
    for category in CATEGORIES:
        bullets = entries.get(category)
        if bullets:
            lines += [f"### {category}", "", *bullets, ""]
    return "\n".join(lines)


def update_changelog(text: str, version: str, date: str, commits: list[Commit], previous_tag: str | None) -> str:
    """Return CHANGELOG text with [Unreleased] promoted to ``version``."""
    match = UNRELEASED_RE.search(text)
    if not match:
        raise ReleaseError("CHANGELOG.md has no '## [Unreleased]' heading")
    next_section = SECTION_RE.search(text, match.end())
    link_start = LINK_RE.search(text, match.end())
    body_end = min(m.start() for m in (next_section, link_start) if m) if (next_section or link_start) else len(text)
    manual = parse_unreleased(text[match.end() : body_end])

    repo_url = repository_url(text)
    entries = {cat: list(lines) for cat, lines in manual.items()}
    for commit in commits:
        category = category_for(commit)
        if category is None or commit.curated:
            continue
        entry = render_entry(commit, repo_url)
        if entry not in entries.setdefault(category, []):
            entries[category].append(entry)
    if not any(entries.values()):
        raise ReleaseError("nothing to put in the changelog: no [Unreleased] entries and no user-facing commits")

    head = text[: match.end()]
    tail = text[body_end:]
    new_text = f"{head}\n\n{build_section(version, date, entries)}\n{tail.lstrip(chr(10))}"
    return update_links(new_text, version, previous_tag)


def repository_url(text: str) -> str:
    """Repository URL, derived from the ``[Unreleased]: <repo>/compare/...`` reference link."""
    unreleased = next((m["url"] for m in LINK_RE.finditer(text) if m["label"] == "Unreleased"), None)
    if unreleased is None:
        raise ReleaseError("CHANGELOG.md has no '[Unreleased]: <url>' reference link")
    return unreleased.split("/compare/")[0].rstrip("/")


def update_links(text: str, version: str, previous_tag: str | None) -> str:
    """Refresh the reference links at the bottom (``[Unreleased]: .../compare/...``)."""
    links = {m["label"]: m["url"] for m in LINK_RE.finditer(text)}
    repo_url = repository_url(text)
    new_links = {"Unreleased": f"{repo_url}/compare/v{version}...HEAD"}
    new_links[version] = (
        f"{repo_url}/compare/{previous_tag}...v{version}" if previous_tag else f"{repo_url}/releases/tag/v{version}"
    )
    merged = {**new_links, **{k: v for k, v in links.items() if k not in new_links and k != "Unreleased"}}
    ordered = ["Unreleased", version] + [k for k in merged if k not in ("Unreleased", version)]
    block = "\n".join(f"[{label}]: {merged[label]}" for label in ordered)
    without_links = LINK_RE.sub("", text).rstrip("\n")
    return f"{without_links}\n\n{block}\n"


def cmd_prepare(args: argparse.Namespace) -> int:
    version = SemVer.parse(args.version)
    tags = release_tags()
    if version in tags:
        raise ReleaseError(f"tag v{version} already exists")
    if tags and version <= tags[-1]:
        raise ReleaseError(f"version {version} must be greater than the latest tag v{tags[-1]}")
    # Commits since the previous tag of ANY kind; for a stable release that
    # follows release candidates, collect everything since the last stable tag.
    stable = [t for t in tags if not t.is_prerelease]
    base = tags[-1] if version.is_prerelease and tags else (stable[-1] if stable else None)
    previous_tag = f"v{base}" if base else None
    commits = commits_since(previous_tag)
    date = args.date or dt.date.today().isoformat()
    original = CHANGELOG_FILE.read_text(encoding="utf-8")
    CHANGELOG_FILE.write_text(update_changelog(original, str(version), date, commits, previous_tag), encoding="utf-8")
    VERSION_FILE.write_text(f"{version}\n", encoding="utf-8")
    print(f"prepared {version}: updated VERSION and CHANGELOG.md")
    return 0


# --------------------------------------------------------------------------- #
# check / notes / check-assets
# --------------------------------------------------------------------------- #
def read_version() -> SemVer:
    return SemVer.parse(VERSION_FILE.read_text(encoding="utf-8").strip())


def changelog_sections(text: str) -> list[tuple[str, str | None]]:
    return [(m["version"], m["date"]) for m in SECTION_RE.finditer(text)]


def cmd_check(args: argparse.Namespace) -> int:
    version = read_version()
    text = CHANGELOG_FILE.read_text(encoding="utf-8")
    problems = []
    if not UNRELEASED_RE.search(text):
        problems.append("CHANGELOG.md is missing the '## [Unreleased]' section")
    sections = [(v, d) for v, d in changelog_sections(text) if v != "Unreleased"]
    for found, date in sections:
        try:
            SemVer.parse(found)
        except ReleaseError:
            problems.append(f"CHANGELOG.md section '[{found}]' is not valid SemVer")
        if date is None:
            problems.append(f"CHANGELOG.md section '[{found}]' has no '- YYYY-MM-DD' date")
    links = {m["label"] for m in LINK_RE.finditer(text)}
    for label in ["Unreleased", *[v for v, _ in sections]]:
        if label not in links:
            problems.append(f"CHANGELOG.md has no reference link for '[{label}]'")
    if str(version) == "0.0.0":
        if sections:
            problems.append("VERSION is 0.0.0 but CHANGELOG.md already lists released versions")
    elif not sections or sections[0][0] != str(version):
        top = sections[0][0] if sections else "none"
        problems.append(f"VERSION is {version} but the newest CHANGELOG release is {top}")
    if args.expect_version and str(version) != args.expect_version:
        problems.append(f"VERSION is {version} but {args.expect_version} was expected")
    if problems:
        raise ReleaseError("version sync check failed:\n  - " + "\n  - ".join(problems))
    print(f"ok: VERSION {version} is in sync with CHANGELOG.md")
    return 0


def cmd_notes(args: argparse.Namespace) -> int:
    text = CHANGELOG_FILE.read_text(encoding="utf-8")
    for match in SECTION_RE.finditer(text):
        if match["version"] == args.version:
            following = SECTION_RE.search(text, match.end())
            link = LINK_RE.search(text, match.end())
            end = min(m.start() for m in (following, link) if m) if (following or link) else len(text)
            print(text[match.end() : end].strip())
            return 0
    raise ReleaseError(f"CHANGELOG.md has no section for version {args.version}")


def cmd_check_assets(args: argparse.Namespace) -> int:
    bad = [p for p in args.paths if FORBIDDEN_ASSET_RE.search(p)]
    if bad:
        raise ReleaseError(
            "refusing to release game/binary artifacts (LICENSE.md section 4):\n  - " + "\n  - ".join(bad)
        )
    print(f"ok: {len(args.paths)} asset(s) checked, none forbidden")
    return 0


# --------------------------------------------------------------------------- #
def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)

    p_next = sub.add_parser("next", help="print the next version")
    p_next.add_argument("--pre", choices=PRERELEASE_IDS)
    p_next.add_argument("--bump", choices=("major", "minor", "patch"))
    p_next.set_defaults(func=cmd_next)

    p_prep = sub.add_parser("prepare", help="write VERSION and CHANGELOG for a version")
    p_prep.add_argument("--version", required=True)
    p_prep.add_argument("--date")
    p_prep.set_defaults(func=cmd_prepare)

    p_check = sub.add_parser("check", help="verify VERSION and CHANGELOG are in sync")
    p_check.add_argument("--expect-version")
    p_check.set_defaults(func=cmd_check)

    p_notes = sub.add_parser("notes", help="print the changelog section of a version")
    p_notes.add_argument("--version", required=True)
    p_notes.set_defaults(func=cmd_notes)

    p_assets = sub.add_parser("check-assets", help="reject forbidden release assets")
    p_assets.add_argument("paths", nargs="+")
    p_assets.set_defaults(func=cmd_check_assets)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        return args.func(args)
    except ReleaseError as err:
        # GitHub Actions turns this into a red annotation with the full message.
        print(f"::error title=release.py {args.command}::{str(err).replace(chr(10), '%0A')}")
        print(f"error: {err}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
