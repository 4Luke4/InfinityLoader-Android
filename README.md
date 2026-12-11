# InfinityLoader-Android

[![CI](https://github.com/4Luke4/InfinityLoader-Android/actions/workflows/ci.yml/badge.svg)](https://github.com/4Luke4/InfinityLoader-Android/actions/workflows/ci.yml)
[![CodeQL](https://github.com/4Luke4/InfinityLoader-Android/actions/workflows/codeql.yml/badge.svg)](https://github.com/4Luke4/InfinityLoader-Android/actions/workflows/codeql.yml)
[![Commit messages](https://github.com/4Luke4/InfinityLoader-Android/actions/workflows/commitlint.yml/badge.svg)](https://github.com/4Luke4/InfinityLoader-Android/actions/workflows/commitlint.yml)
[![Release](https://github.com/4Luke4/InfinityLoader-Android/actions/workflows/release.yml/badge.svg)](https://github.com/4Luke4/InfinityLoader-Android/actions/workflows/release.yml)
![License: source-available](https://img.shields.io/badge/license-source--available%20(proprietary)-red)
![Platform](https://img.shields.io/badge/platform-Android%205.0%2B-3DDC84?logo=android&logoColor=white)
![ABIs](https://img.shields.io/badge/ABI-arm64--v8a%20%7C%20armeabi--v7a%20%7C%20x86%20%7C%20x86__64-blue)
![Language](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
[![Conventional Commits](https://img.shields.io/badge/Conventional%20Commits-1.0.0-FE5196?logo=conventionalcommits&logoColor=white)](https://www.conventionalcommits.org/en/v1.0.0/)
[![Keep a Changelog](https://img.shields.io/badge/changelog-Keep%20a%20Changelog%201.1.0-E05735)](https://keepachangelog.com/en/1.1.0/)
[![SemVer](https://img.shields.io/badge/semver-2.0.0-3F4551)](https://semver.org/spec/v2.0.0.html)
[![Built with Nix](https://img.shields.io/badge/built%20with-Nix-5277C3?logo=nixos&logoColor=white)](https://nixos.org)

> [!IMPORTANT]
> **This repository is NOT intended to be used for installing EEex.** InfinityLoader-Android is only the
> engine layer of [EEex-Android](https://github.com/4Luke4/EEex-Android). Download the files you need from
> the **EEex-Android** releases and follow its
> [patching guide](https://github.com/4Luke4/EEex-Android/blob/main/docs/PATCHING.md): the matching loader
> library is built from this repository's tagged source and bundled with every EEex-Android release after
> `v0.1.0-alpha.1`, so you never need to pick a release here. The releases of this repository after `v0.1.0-alpha.2`
> carry notes only, no downloadable files (older ones still do: do not use them).

> **Status: early scaffold.** The loader's plumbing (symbol/pattern resolution, module registry, build,
> CI, release automation) exists and is tested on a host machine. The AArch64 hook backend and the client
> service table exist and run under qemu-user; **nothing has been run on a device yet.** See [ROADMAP.md](ROADMAP.md) for the honest picture.

InfinityLoader-Android is an **original, native Android implementation** of the role that
[InfinityLoader](https://github.com/Bubb13/InfinityLoader) plays on Windows: a small shared library
that is loaded into the game process and lets other code locate and hook engine functions. It is built
for the Android builds of Beamdog's Enhanced Editions:

| Game | Version | Package |
| --- | --- | --- |
| Baldur's Gate: EE | 2.7.3.2 | `com.beamdog.baldursgateenhancededition` |
| Baldur's Gate II: EE | 2.7.3.2 | `com.beamdog.baldursgateIIenhancededition` |
| Icewind Dale: EE | 2.7.3.2 | `com.beamdog.icewinddale` |
| Siege of Dragonspear | 2.7.3.2 | `com.beamdog.siegeofdragonspear` |
| Planescape: Torment: EE | 3.2.2.0 | `com.beamdog.pstee` |

It is the engine layer for [EEex-Android](https://github.com/4Luke4/EEex-Android), which provides the
EEex Lua API and the Termux/Python patcher that end users run. **Users normally do not build or patch
anything from this repository**; follow the EEex-Android instructions.

## Design in one paragraph

The library is injected by adding it as a dependency of the game's own `libBaldursGate.so`. Functions
are found by their exported C++ symbol names (the game libraries export ~30k of them) and, only where
that fails, by unique masked byte patterns kept as per-version data. Hooks are inline trampolines, one
small implementation per CPU architecture, installed once at load time so the per-call cost on the
render and AI paths stays at a couple of branches. The reasoning, with the evidence it rests on, is in
[ADR-0001](docs/adr/0001-hooking-mechanism.md); the layers are in [ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Building

Everything runs inside a pinned [Nix](https://nixos.org/download) development shell. Nothing is
installed globally.

```sh
# one-time: enable flakes (or pass --extra-experimental-features 'nix-command flakes')
mkdir -p ~/.config/nix && echo 'experimental-features = nix-command flakes' >> ~/.config/nix/nix.conf

nix develop                              # Android NDK, CMake, hk, linters ... (first run downloads ~1 GB)
nix develop -c tools/build_android.sh    # libInfinityLoader.so for the 4 ABIs, structurally verified
nix develop -c bash -c 'cmake -S . -B build/host -G Ninja -DIL_BUILD_TESTS=ON && cmake --build build/host && ctest --test-dir build/host --output-on-failure'
nix develop -c hk check --all            # every lint hook, same as CI
```

## Repository layout

| Path | Purpose |
| --- | --- |
| `include/infinityloader/` | public headers (C++ API and the C ABI in `loader.h`) |
| `src/` | implementation, one file per concern, heavily commented for reverse-engineering newcomers |
| `tests/` | host-side unit tests (no device needed) |
| `tools/` | release automation, commit lint, Android build + verification scripts |
| `docs/` | architecture and decision records |
| `.github/` | workflows, Dependabot, CODEOWNERS |

Found a vulnerability? Report it privately as described in [SECURITY.md](SECURITY.md).

AI-assisted contributors: start at [CLAUDE.md](CLAUDE.md).

## Legal

This project is **source-available, not open source**: see [LICENSE.md](LICENSE.md). It contains and
distributes **no game files**, and its releases after `v0.1.0-alpha.2` carry no downloadable files (EEex-Android builds the loader from the tagged source). You need your
own legally purchased copy of each game. Not affiliated with Beamdog or the owners of the games.
