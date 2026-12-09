# SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
#
# Host unit tests. One executable per file, each registered with CTest.
# -rdynamic exports the test executable's own symbols so test_elf_symbols can
# look them up in its dynamic symbol table (see that file).
foreach(name pattern elf_symbols loader arm64_insn)
    add_executable(test_${name} test_${name}.cpp)
    target_link_libraries(test_${name} PRIVATE infinityloader_core)
    target_link_options(test_${name} PRIVATE -rdynamic)
    target_compile_options(test_${name} PRIVATE -Wall -Wextra)
    add_test(NAME ${name} COMMAND test_${name})
endforeach()
