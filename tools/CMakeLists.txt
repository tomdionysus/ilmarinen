#
# Ilmarinen - The Forge
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

# ilmarinend is the service: a node of the cluster running Ilmarinen.
add_executable(ilmarinend ilmarinend.cpp)
target_link_libraries(ilmarinend PRIVATE ilmarinen ilmarinen_warnings)

# Installed only against the installed Dannan and Dagda, as a Debian build has it
# (debian/rules): the daemon, its service and the example configuration.
if(ILMARINEN_SYSTEM_DEPENDENCIES)
  set(ILMARINEND_BINARY "${CMAKE_INSTALL_FULL_BINDIR}/ilmarinend")
  set(ILMARINEN_CONFDIR "${CMAKE_INSTALL_FULL_SYSCONFDIR}/ilmarinen")
  configure_file(${PROJECT_SOURCE_DIR}/deploy/ilmarinen.service.in ${PROJECT_BINARY_DIR}/ilmarinen.service @ONLY)
  install(TARGETS ilmarinend RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(FILES ${PROJECT_BINARY_DIR}/ilmarinen.service DESTINATION ${CMAKE_INSTALL_PREFIX}/lib/systemd/system)
  install(FILES ${PROJECT_SOURCE_DIR}/config/config.yaml DESTINATION ${CMAKE_INSTALL_SYSCONFDIR}/ilmarinen)
endif()
