"""Unit tests for tools/release.py (stdlib unittest, no network, no real git repo)."""

import contextlib
import io
import itertools
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import release
from release import Commit, ReleaseError, SemVer

CHANGELOG = """# Changelog

All notable changes to this project will be documented in this file.

## [Unreleased]

### Added

- Manual entry

[Unreleased]: https://github.com/example/repo/compare/v0.1.0...HEAD
"""


def commit(kind: str, desc: str = "x", scope: str | None = None, breaking: bool = False) -> Commit:
    return Commit("a" * 40, kind, scope, desc, breaking)


class SemVerTests(unittest.TestCase):
    def test_precedence_chain_from_the_spec(self):
        # semver.org item 11 gives this exact ascending chain.
        chain = [
            "1.0.0-alpha", "1.0.0-alpha.1", "1.0.0-alpha.beta", "1.0.0-beta",
            "1.0.0-beta.2", "1.0.0-beta.11", "1.0.0-rc.1", "1.0.0",
        ]  # fmt: skip
        parsed = [SemVer.parse(v) for v in chain]
        self.assertEqual(parsed, sorted(parsed))
        for lower, higher in itertools.pairwise(parsed):
            self.assertLess(lower, higher)

    def test_numeric_not_lexical(self):
        self.assertLess(SemVer.parse("1.9.0"), SemVer.parse("1.10.0"))

    def test_invalid_versions_rejected(self):
        for bad in ("1.0", "01.0.0", "1.0.0-", "1.0.0-01", "v1.0.0", "1.0.0-rc..1"):
            with self.assertRaises(ReleaseError, msg=bad):
                SemVer.parse(bad)

    def test_roundtrip_and_build_metadata_ignored(self):
        self.assertEqual(str(SemVer.parse("1.2.3-rc.1")), "1.2.3-rc.1")
        self.assertEqual(SemVer.parse("1.2.3+build5"), SemVer.parse("1.2.3"))


class CommitTests(unittest.TestCase):
    def test_parse(self):
        c = Commit.parse("s", "feat(loader)!: add thing", "")
        self.assertEqual((c.type, c.scope, c.breaking, c.description), ("feat", "loader", True, "add thing"))
        self.assertTrue(Commit.parse("s", "fix: x", "body\n\nBREAKING CHANGE: gone").breaking)
        self.assertFalse(Commit.parse("s", "fix: x", "mentions breaking change in prose").breaking)
        self.assertIsNone(Commit.parse("s", "Update readme", ""))
        self.assertIsNone(Commit.parse("s", "feat:missing space", ""))


class NextVersionTests(unittest.TestCase):
    V = staticmethod(SemVer.parse)

    def test_first_release_from_nothing(self):
        self.assertEqual(str(release.compute_next([], [commit("feat")], None, None)), "0.1.0")
        self.assertEqual(str(release.compute_next([], [commit("fix")], None, None)), "0.0.1")

    def test_breaking_below_one_bumps_minor_and_above_bumps_major(self):
        tags = [self.V("0.3.1")]
        self.assertEqual(str(release.compute_next(tags, [commit("fix", breaking=True)], None, None)), "0.4.0")
        tags = [self.V("1.3.1")]
        self.assertEqual(str(release.compute_next(tags, [commit("fix", breaking=True)], None, None)), "2.0.0")

    def test_feat_beats_fix(self):
        tags = [self.V("1.0.0")]
        self.assertEqual(str(release.compute_next(tags, [commit("fix"), commit("feat")], None, None)), "1.1.0")

    def test_non_releasable_commits_fail_with_clear_message(self):
        with self.assertRaisesRegex(ReleaseError, "no releasable commits"):
            release.compute_next([self.V("1.0.0")], [commit("docs"), commit("chore")], None, None)

    def test_forced_bump(self):
        self.assertEqual(str(release.compute_next([self.V("1.0.0")], [commit("docs")], None, "patch")), "1.0.1")

    def test_prerelease_counter(self):
        tags = [self.V("0.1.0")]
        commits = [commit("feat")]
        first = release.compute_next(tags, commits, "rc", None)
        self.assertEqual(str(first), "0.2.0-rc.1")
        tags.append(first)
        self.assertEqual(str(release.compute_next(tags, commits, "rc", None)), "0.2.0-rc.2")
        # A different identifier restarts at 1 for the same core version.
        self.assertEqual(str(release.compute_next(tags, commits, "beta", None)), "0.2.0-beta.1")
        # The stable release after the candidates targets the same core.
        self.assertEqual(str(release.compute_next(tags, commits, None, None)), "0.2.0")

    def test_bad_prerelease_id(self):
        with self.assertRaises(ReleaseError):
            release.compute_next([], [commit("feat")], "nightly", None)


class ChangelogTests(unittest.TestCase):
    def test_promotes_unreleased_and_adds_commits(self):
        out = release.update_changelog(
            CHANGELOG, "0.2.0", "2026-01-02",
            [commit("feat", "new hook", "hook"), commit("fix", "crash"), commit("docs", "typo"),
             commit("feat", "gone", breaking=True)],
            "v0.1.0",
        )  # fmt: skip
        self.assertIn("## [Unreleased]\n\n## [0.2.0] - 2026-01-02", out)
        self.assertIn("### Added\n\n- Manual entry\n- **hook:** new hook", out)
        self.assertIn("### Fixed\n\n- crash", out)
        self.assertIn("**BREAKING** gone", out)
        self.assertNotIn("typo", out)  # docs commits are not user-facing
        self.assertIn("[Unreleased]: https://github.com/example/repo/compare/v0.2.0...HEAD", out)
        self.assertIn("[0.2.0]: https://github.com/example/repo/compare/v0.1.0...v0.2.0", out)
        self.assertTrue(out.endswith("\n") and not out.endswith("\n\n"))

    def test_second_release_keeps_history_and_links(self):
        first = release.update_changelog(CHANGELOG, "0.2.0", "2026-01-02", [commit("fix", "a")], "v0.1.0")
        second = release.update_changelog(first, "0.2.1", "2026-01-03", [commit("fix", "b")], "v0.2.0")
        self.assertLess(second.index("## [0.2.1]"), second.index("## [0.2.0]"))
        self.assertIn("[0.2.0]: https://github.com/example/repo/compare/v0.1.0...v0.2.0", second)
        self.assertIn("[0.2.1]: https://github.com/example/repo/compare/v0.2.0...v0.2.1", second)
        # Unreleased was emptied by the first promotion, so 0.2.1 holds only its own entry.
        section = second.split("## [0.2.1]")[1].split("## [0.2.0]")[0]
        self.assertNotIn("Manual entry", section)

    def test_pr_references_become_links(self):
        out = release.update_changelog(
            CHANGELOG, "0.2.0", "2026-01-02", [commit("feat", "new hook (#7)", "hook")], "v0.1.0"
        )  # fmt: skip
        self.assertIn("- **hook:** new hook ([#7](https://github.com/example/repo/pull/7))", out)
        self.assertNotIn(" (#7)", out)

    def test_commit_with_a_hand_written_entry_is_not_duplicated(self):
        # The author edited CHANGELOG.md in the same (squashed) commit: only the manual bullet may appear.
        done = Commit("b" * 40, "feat", None, "Manual entry again (#3)", False, curated=True)
        out = release.update_changelog(CHANGELOG, "0.2.0", "2026-01-02", [done, commit("fix", "other")], "v0.1.0")
        self.assertEqual(out.count("Manual entry"), 1)
        self.assertNotIn("again", out)
        self.assertIn("- other", out)

    def test_render_entry_without_repo_url_keeps_text(self):
        self.assertEqual(release.render_entry(commit("feat", "x (#1)")), "- x (#1)")

    def test_empty_release_is_refused(self):
        empty = CHANGELOG.replace("### Added\n\n- Manual entry\n\n", "")
        with self.assertRaisesRegex(ReleaseError, "nothing to put"):
            release.update_changelog(empty, "0.2.0", "2026-01-02", [commit("docs")], "v0.1.0")

    def test_unknown_category_is_refused(self):
        bad = CHANGELOG.replace("### Added", "### Misc")
        with self.assertRaisesRegex(ReleaseError, "unknown CHANGELOG category"):
            release.update_changelog(bad, "0.2.0", "2026-01-02", [], "v0.1.0")


class SyncCheckTests(unittest.TestCase):
    def run_check(self, version: str, changelog: str, expect: str | None = None) -> str | None:
        with tempfile.TemporaryDirectory() as tmp:
            vfile, cfile = Path(tmp, "VERSION"), Path(tmp, "CHANGELOG.md")
            vfile.write_text(version + "\n")
            cfile.write_text(changelog)
            old = release.VERSION_FILE, release.CHANGELOG_FILE
            release.VERSION_FILE, release.CHANGELOG_FILE = vfile, cfile
            try:
                with contextlib.redirect_stdout(io.StringIO()):
                    release.cmd_check(type("A", (), {"expect_version": expect})())
                return None
            except ReleaseError as err:
                return str(err)
            finally:
                release.VERSION_FILE, release.CHANGELOG_FILE = old

    def released(self) -> str:
        return release.update_changelog(CHANGELOG, "0.2.0", "2026-01-02", [commit("fix", "a")], "v0.1.0")

    def test_in_sync(self):
        self.assertIsNone(self.run_check("0.2.0", self.released()))

    def test_version_ahead_of_changelog(self):
        self.assertIn("newest CHANGELOG release is 0.2.0", self.run_check("0.3.0", self.released()))

    def test_unreleased_zero_version(self):
        self.assertIsNone(self.run_check("0.0.0", CHANGELOG.replace("v0.1.0", "v0.0.0")))
        self.assertIn("already lists released", self.run_check("0.0.0", self.released()))

    def test_expect_version_mismatch(self):
        self.assertIn("0.9.9 was expected", self.run_check("0.2.0", self.released(), "0.9.9"))

    def test_missing_reference_link(self):
        broken = self.released().replace("[0.2.0]: https://github.com/example/repo/compare/v0.1.0...v0.2.0\n", "")
        self.assertIn("no reference link for '[0.2.0]'", self.run_check("0.2.0", broken))


class AssetGuardTests(unittest.TestCase):
    def check(self, paths: list[str]) -> bool:
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                release.cmd_check_assets(type("A", (), {"paths": paths})())
            return True
        except ReleaseError:
            return False

    def test_engine_libraries_are_allowed(self):
        self.assertTrue(self.check(["libInfinityLoader-arm64-v8a.so", "SHA256SUMS"]))

    def test_game_artifacts_are_rejected(self):
        for name in ("game.apk", "x.AAB", "a/b.obb", "bundle.apks", "k.jks", "classes.dex"):
            self.assertFalse(self.check(["ok.so", name]), name)


if __name__ == "__main__":
    unittest.main()
