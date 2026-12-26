#
# Ilmarinen - The Forge
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

# ilmarinend is the service: a node of the cluster running Ilmarinen.
add_executable(ilmarinend ilmarinend.cpp)
target_link_libraries(ilmarinend PRIVATE ilmarinen ilmarinen_warnings)
# Lugh's sign-on is the daemon's alone: the library names nothing of it.
if(ILMARINEN_LUGH)
  target_link_libraries(ilmarinend PRIVATE lugh::client)
  target_compile_definitions(ilmarinend PRIVATE ILMARINEN_LUGH)
endif()

# ilm is the command line, for a user's own machine: it needs only the libraries
# it calls, so the store is not among them.
add_executable(ilm ilm.cpp)
target_link_libraries(ilm PRIVATE ilmarinen ilmarinen_warnings)
target_link_options(ilm PRIVATE "LINKER:--as-needed")

# ilm's manual pages, one a command and help topic, written by ilm itself from
# its own help, so that none tells of what does not exist.
add_custom_command(
  OUTPUT ${PROJECT_BINARY_DIR}/man/ilm.1
  COMMAND ${CMAKE_COMMAND} -E rm -rf ${PROJECT_BINARY_DIR}/man
  COMMAND ${CMAKE_COMMAND} -E make_directory ${PROJECT_BINARY_DIR}/man
  COMMAND ilm manuals ${PROJECT_BINARY_DIR}/man
  DEPENDS ilm
  COMMENT "Writing ilm's manual pages")
add_custom_target(ilm_manuals ALL DEPENDS ${PROJECT_BINARY_DIR}/man/ilm.1)

# Installed only against the installed Dannan and Dagda, as a Debian build has it
# (debian/rules): the daemon, its service and the example configuration; ilm and
# its Claude skill, which a user links into ~/.claude/skills (a package writes no
# home directory).
if(ILMARINEN_SYSTEM_DEPENDENCIES)
  install(TARGETS ilm RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(FILES ${PROJECT_SOURCE_DIR}/skills/ilm/SKILL.md DESTINATION ${CMAKE_INSTALL_DATADIR}/ilm/skills/ilm)
  install(DIRECTORY ${PROJECT_BINARY_DIR}/man/ DESTINATION ${CMAKE_INSTALL_MANDIR}/man1 FILES_MATCHING PATTERN "*.1")
  set(ILMARINEND_BINARY "${CMAKE_INSTALL_FULL_BINDIR}/ilmarinend")
  set(ILMARINEN_CONFDIR "${CMAKE_INSTALL_FULL_SYSCONFDIR}/ilmarinen")
  configure_file(${PROJECT_SOURCE_DIR}/deploy/ilmarinen.service.in ${PROJECT_BINARY_DIR}/ilmarinen.service @ONLY)
  install(TARGETS ilmarinend RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(FILES ${PROJECT_BINARY_DIR}/ilmarinen.service DESTINATION ${CMAKE_INSTALL_PREFIX}/lib/systemd/system)
  install(FILES ${PROJECT_SOURCE_DIR}/config/config.yaml DESTINATION ${CMAKE_INSTALL_SYSCONFDIR}/ilmarinen)
  install(FILES ${PROJECT_SOURCE_DIR}/man/ilmarinend.8 DESTINATION ${CMAKE_INSTALL_MANDIR}/man8)
endif()
