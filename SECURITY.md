# Security Policy

InfinityLoader-Android is native code that is loaded **into another application's process** (a game you
own) and rewrites machine code at run time. Memory-safety or integrity bugs in it therefore matter more
than the project's size suggests. Thank you for reporting them responsibly.

## Supported versions

The project is pre-1.0 (`0.y.z`, see [CHANGELOG.md](CHANGELOG.md)). Only the **latest release** (including
pre-releases) and the current `main` branch receive security fixes. Older releases are not patched; upgrade.

| Version | Supported |
| --- | --- |
| Latest release / `main` | Yes |
| Anything older | No |

## Reporting a vulnerability

**Do not open a public issue or pull request for a security problem.**

Use GitHub's private vulnerability reporting: open the repository's **Security** tab, choose
**Report a vulnerability**, and fill in the form
(<https://github.com/4Luke4/InfinityLoader-Android/security/advisories/new>). Only you and the maintainer
can see the report. If that form is not available, open a public issue that says only "I need a private
channel to report a security problem" (no details) and the maintainer will respond there.

Please include, as far as you can:

- the affected version (`VERSION`, or the commit) and CPU architecture (ABI);
- what an attacker needs (local app? crafted game file? crafted mod?) and what they gain;
- steps or a minimal input that reproduces it, and `adb logcat` output if it crashes;
- whether you plan to disclose it publicly, and when.

### What to expect

This is maintained by one person in their spare time, so these are targets, not guarantees:

| Step | Target |
| --- | --- |
| Acknowledge your report | within 7 days |
| Initial assessment (accepted / declined, with reasons) | within 14 days |
| Fix or mitigation for an accepted, serious issue | within 90 days |

Fixes ship as a normal release; the advisory credits you unless you ask not to be named. We follow
coordinated disclosure: please keep the details private until a fixed release exists or 90 days have
passed, whichever comes first.

## Scope

In scope:

- memory-safety or logic errors in the loader (`src/`, `include/`): pattern scanner, ELF symbol reader,
  AArch64 hook backend and relocator, module registry and the C ABI exposed to client libraries;
- a way for untrusted input (a crafted game library, module or file) to make the loader execute
  unintended code, or to corrupt memory beyond the hooked function;
- weaknesses in the release pipeline: a workflow that could leak secrets, publish unreviewed code, or
  attach game files (APK/AAB/OBB) to a release; unpinned or compromised build inputs.

Out of scope:

- bugs in Beamdog's games or in Android itself;
- using this project to cheat, to bypass licence checks, or to pirate games (it is not designed for that
  and will not be extended for it);
- crashes of a modified game caused by third-party mods or by hooking functions the project does not hook;
- findings that require a rooted or already-compromised device, or physical access;
- missing hardening that has no demonstrable impact.

## Safe harbour

Good-faith research that follows this policy (no data destruction, no testing against other people's
devices or accounts, no public disclosure before a fix) will not be met with legal action by the maintainer.

## For contributors

Never commit secrets, signing keys or game files (the `detect-private-key` hook and `check_no_binaries.sh`
enforce part of this). Workflows run with least-privilege tokens; keep it that way
([.github/CLAUDE.md](.github/CLAUDE.md)). Dependabot keeps GitHub Actions and the Nix flake current, and
CodeQL scans pull requests that change code (documentation-only changes are skipped) and runs weekly.
