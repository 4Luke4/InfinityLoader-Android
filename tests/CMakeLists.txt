# SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
#
# Host unit tests. One executable per file, each registered with CTest.
# -rdynamic exports the test executable's own symbols so test_elf_symbols can
# look them up in its dynamic symbol table (see that file).
set(il_tests pattern elf_symbols loader arm64_insn)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    list(APPEND il_tests hook_aarch64)  # really patches code: arm64 only
endif()
foreach(name IN LISTS il_tests)
    add_executable(test_${name} test_${name}.cpp)
    target_link_libraries(test_${name} PRIVATE infinityloader_core)
    target_link_options(test_${name} PRIVATE -rdynamic)
    target_compile_options(test_${name} PRIVATE -Wall -Wextra)
    add_test(NAME ${name} COMMAND test_${name})
endforeach()
