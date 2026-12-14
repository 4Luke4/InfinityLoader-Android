# SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
#
# Unit tests. One executable per file, each registered with CTest.
#
# THREE FLAVOURS
#   * host (default): portable tests on the build machine. -rdynamic exports the test executable's
#     own symbols so test_elf_symbols can look them up in its dynamic symbol table (see that file).
#   * host on arm64: additionally test_hook_aarch64, which really patches code.
#   * IL_QEMU_STATIC_TESTS (Android toolchain, arm64-v8a): ONLY the two tests that exercise
#     AArch64 code, linked statically so `qemu-aarch64` can run them on an x86_64 machine.
#     See tools/run_qemu_tests.sh.
set(il_tests arm64_insn page_protection veneer_placement proc_maps veneer_page)
if(IL_QEMU_STATIC_TESTS)
    set(il_tests arm64_insn page_protection veneer_placement proc_maps veneer_page hook_aarch64)
else()
    list(APPEND il_tests pattern elf_symbols loader)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
        list(APPEND il_tests hook_aarch64)
    endif()
endif()

foreach(name IN LISTS il_tests)
    add_executable(test_${name} test_${name}.cpp)
    target_link_libraries(test_${name} PRIVATE infinityloader_core)
    target_compile_options(test_${name} PRIVATE -Wall -Wextra)
    if(IL_QEMU_STATIC_TESTS)
        target_link_options(test_${name} PRIVATE -static)
        target_compile_definitions(test_${name} PRIVATE IL_QEMU_STATIC_TEST=1)
    else()
        target_link_options(test_${name} PRIVATE -rdynamic)
    endif()
    add_test(NAME ${name} COMMAND test_${name})
endforeach()
