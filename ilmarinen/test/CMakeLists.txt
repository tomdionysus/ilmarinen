#
# Ilmarinen - The Forge
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

add_executable(ilmarinen_tests
  tools_ilmarinend_test.cpp
  version_test.cpp
)
target_link_libraries(ilmarinen_tests PRIVATE ilmarinen GTest::gtest_main ilmarinen_warnings)
# The process tests run the real daemon.
add_dependencies(ilmarinen_tests ilmarinend)
target_compile_definitions(ilmarinen_tests PRIVATE ILMARINEND_BINARY="$<TARGET_FILE:ilmarinend>")
