#
# Ilmarinen - The Forge
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

# One fuzz target per parser of untrusted bytes, <format>_fuzz.cpp,
# registered with Dannan's harness (dannan::testing), with its seeds in the
# target itself. ilmarinen_tests smokes every target on each gate; here, with
# ILMARINEN_BUILD_FUZZING and a clang that ships libFuzzer, each is also a
# libFuzzer binary through driver.cpp. tools/ci.sh fuzz runs them.
include(CheckCXXSourceCompiles)
# Compiled and linked: a plain flag check links a main() of its own, which
# libFuzzer's main collides with.
set(CMAKE_REQUIRED_FLAGS "-fsanitize=fuzzer")
set(CMAKE_REQUIRED_LINK_OPTIONS "-fsanitize=fuzzer")
check_cxx_source_compiles("
#include <cstddef>
#include <cstdint>
extern \"C\" int LLVMFuzzerTestOneInput(const std::uint8_t*, std::size_t) { return 0; }
" ILMARINEN_HAS_LIBFUZZER)
unset(CMAKE_REQUIRED_FLAGS)
unset(CMAKE_REQUIRED_LINK_OPTIONS)
if(NOT ILMARINEN_HAS_LIBFUZZER)
  message(FATAL_ERROR "ILMARINEN_BUILD_FUZZING is on but ${CMAKE_CXX_COMPILER} has no libFuzzer (-fsanitize=fuzzer)")
endif()

foreach(format ${ILMARINEN_FUZZ_TARGETS})
  add_executable(ilmarinen_fuzz_${format} ${format}_fuzz.cpp driver.cpp)
  target_link_libraries(ilmarinen_fuzz_${format} PRIVATE ilmarinen dannan::testing ilmarinen_warnings)
  target_compile_options(ilmarinen_fuzz_${format} PRIVATE -fsanitize=fuzzer)
  target_link_options(ilmarinen_fuzz_${format} PRIVATE -fsanitize=fuzzer)
endforeach()
