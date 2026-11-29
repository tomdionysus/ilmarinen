#
# Ilmarinen - The Forge
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

# ilmarinend is the service: a node of the cluster running Ilmarinen.
add_executable(ilmarinend ilmarinend.cpp)
target_link_libraries(ilmarinend PRIVATE ilmarinen ilmarinen_warnings)

# Installed only against the installed Dannan and Dagda, as a Debian build has it.
if(ILMARINEN_SYSTEM_DEPENDENCIES)
  install(TARGETS ilmarinend RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
