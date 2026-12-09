# SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
#
# Reproducible development environment, used identically by developers and CI.
#
#   nix develop            # enter the shell (needs `nix-command flakes` enabled)
#   nix develop -c hk run pre-commit --all    # run every lint hook
#   nix flake check        # evaluate + build-check the flake
#
# Nothing is installed globally; every tool below comes from the pinned nixpkgs
# revision in flake.lock, so "works on my machine" and "works in CI" are the same
# statement.
{
  description = "InfinityLoader-Android development environment";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";

  outputs = { self, nixpkgs }:
    let
      # The NDK and the Android build tools are only packaged for these hosts.
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f system);

      # Pinned toolchain versions. Bump deliberately, in their own PR.
      ndkVersion = "27.2.12479018";
      buildToolsVersion = "35.0.0";
    in
    {
      devShells = forAllSystems (system:
        let
          pkgs = import nixpkgs {
            inherit system;
            config = {
              # The Android SDK/NDK are unfree. We accept the Android SDK licence
              # EXPLICITLY and ONLY for those packages (not a blanket allowUnfree).
              android_sdk.accept_license = true;
              allowUnfreePredicate = pkg:
                builtins.elem (nixpkgs.lib.getName pkg) [
                  # Exact names, discovered by evaluating the SDK composition
                  # with a tracing predicate (not guessed).
                  "android-sdk-build-tools"
                  "android-sdk-cmdline-tools"
                  "android-sdk-ndk"
                  "android-sdk-platform-tools"
                  "android-sdk-tools"
                  "build-tools"
                  "cmdline-tools"
                  "ndk"
                  "platform-tools"
                  "tools"
                ];
            };
          };

          android = pkgs.androidenv.composeAndroidPackages {
            includeNDK = true;
            ndkVersions = [ ndkVersion ];
            buildToolsVersions = [ buildToolsVersion ];
            # No emulator, no system images, no platforms: CI never boots a device.
            # CMake and Ninja come from nixpkgs, not the SDK.
            includeCmake = false;
            includeEmulator = false;
            includeSystemImages = false;
            platformVersions = [ ];
          };
          sdkRoot = "${android.androidsdk}/libexec/android-sdk";

          # Tools needed to lint and to run the Python tests. Shared by both shells.
          lintTools = with pkgs; [
            python3
            hk
            pkl
            actionlint
            shellcheck
            ruff
            clang-tools
            yamllint
            git
            gh
          ];

          shellHook = ''
            # Point git at the Conventional Commits template and the hk hooks,
            # but only inside a real checkout.
            if git rev-parse --git-dir >/dev/null 2>&1; then
              git config --local commit.template .gitmessage
              hk install >/dev/null 2>&1 || true
            fi
          '';
        in
        {
          # Small shell (no Android SDK, ~100 MB): used by the lint CI job so it
          # never has to download the NDK.
          lint = pkgs.mkShell {
            packages = lintTools;
            inherit shellHook;
          };

          default = pkgs.mkShell {
            packages = lintTools ++ (with pkgs; [
              cmake
              ninja
              gcc # host compiler for the unit tests
              android.androidsdk
              jdk17_headless # required by apksigner
              patchelf
              qemu-user # qemu-aarch64: runs the cross-built AArch64 hook tests (tools/run_qemu_tests.sh)
            ]);

            ANDROID_SDK_ROOT = sdkRoot;
            ANDROID_HOME = sdkRoot;
            ANDROID_NDK_ROOT = "${sdkRoot}/ndk/${ndkVersion}";
            IL_NDK_VERSION = ndkVersion;

            shellHook = shellHook + ''
              # apksigner and zipalign live in the SDK build-tools directory.
              export PATH="$ANDROID_SDK_ROOT/build-tools/${buildToolsVersion}:$PATH"
              echo "InfinityLoader-Android dev shell (NDK $IL_NDK_VERSION)"
            '';
          };
        });

      formatter = forAllSystems (system: nixpkgs.legacyPackages.${system}.nixpkgs-fmt);
    };
}
