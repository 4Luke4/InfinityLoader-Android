# SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
#
# InfinityLoader-Android build.
#
# TWO MODES
#   * Android (NDK):  cmake -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake
#                           -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 ...
#                     builds libInfinityLoader.so for the device.
#   * Host (Linux):   cmake -S . -B build -DIL_BUILD_TESTS=ON
#                     builds only the portable core + unit tests so CI can verify
#                     the logic without a device or emulator.
cmake_minimum_required(VERSION 3.22)

# Single source of truth for the version: the VERSION file (kept in sync with
# CHANGELOG.md and git tags by tools/release.py).
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" IL_VERSION LIMIT_COUNT 1)
if(NOT IL_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+(-[0-9A-Za-z.-]+)?$")
    message(FATAL_ERROR "VERSION file does not contain a SemVer string: '${IL_VERSION}'")
endif()
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" IL_VERSION_CORE "${IL_VERSION}")

project(InfinityLoaderAndroid VERSION ${IL_VERSION_CORE} LANGUAGES CXX)

option(IL_BUILD_TESTS "Build host-side unit tests" OFF)
option(IL_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
# Cross-built AArch64 tests run on an x86_64 host under qemu-user. They are *static* NDK
# executables (a dynamic bionic binary needs /system/bin/linker64, which a Linux host lacks), and
# the NDK ships liblog only as a shared library, so such builds log to stderr instead.
option(IL_QEMU_STATIC_TESTS "Android build of the qemu-runnable static tests (needs IL_BUILD_TESTS)" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

configure_file(cmake/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h" @ONLY)

# ---- Portable core ---------------------------------------------------------
add_library(infinityloader_core STATIC
    src/status.cpp
    src/log.cpp
    src/pattern.cpp
    src/elf_symbols.cpp
    src/resolver.cpp
    src/arm64_insn.cpp
    src/proc_maps.cpp
    src/veneer_placement.cpp
    src/veneer_page.cpp
    src/hook.cpp
    src/hook_backend_aarch64.cpp
    src/hook_backend_arm.cpp
    src/hook_backend_x86_64.cpp
    src/hook_backend_x86.cpp
    src/hook_backend_unknown.cpp
    src/loader_api.cpp
    src/loader.cpp)
target_include_directories(infinityloader_core
    PUBLIC include
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_options(infinityloader_core PRIVATE
    -fno-exceptions -fno-rtti -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
if(IL_WARNINGS_AS_ERRORS)
    target_compile_options(infinityloader_core PRIVATE -Werror)
endif()
if(IL_QEMU_STATIC_TESTS)
    target_compile_definitions(infinityloader_core PUBLIC IL_LOG_STDERR=1)
elseif(ANDROID)
    target_link_libraries(infinityloader_core PUBLIC log)
endif()

# ---- The injectable library (Android only) ----------------------------------
if(ANDROID)
    add_library(infinityloader SHARED src/entry.cpp)
    set_target_properties(infinityloader PROPERTIES OUTPUT_NAME "InfinityLoader")
    # Keep every object of the static core, even those nothing references yet:
    # il_register_module / il_loader_start are our exported C ABI.
    target_link_libraries(infinityloader PRIVATE
        -Wl,--whole-archive infinityloader_core -Wl,--no-whole-archive log)
    target_compile_options(infinityloader PRIVATE -fno-exceptions -fno-rtti)
    # 16 KiB segment alignment: required by Android 15+ devices that use 16 KiB
    # memory pages. (NDK r28+ does this by default; we state it explicitly.)
    target_link_options(infinityloader PRIVATE
        -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384
        -Wl,--no-undefined -Wl,--build-id=sha1)
    install(TARGETS infinityloader LIBRARY DESTINATION "lib/${ANDROID_ABI}")
endif()

# ---- Host tests -------------------------------------------------------------
if(IL_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
