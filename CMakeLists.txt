#
# Ilmarinen - The Forge
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

cmake_minimum_required(VERSION 3.24)

# The tag, this number and `ilmarinend --version` are the same.
project(ilmarinen VERSION 0.1.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Executables at the top of the build tree: ./build/ilmarinen_tests, ./build/ilmarinend.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(ILMARINEN_BUILD_TESTING "Build ilmarinen_tests (GoogleTest)" OFF)
option(ILMARINEN_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(ILMARINEN_BUILD_FUZZING "Build each fuzz target as a libFuzzer binary (ilmarinen/fuzz/), with clang" OFF)
# Every parser of untrusted bytes, ilmarinen/fuzz/<format>_fuzz.cpp: smoked
# by ilmarinen_tests, and each its own binary with ILMARINEN_BUILD_FUZZING.
set(ILMARINEN_FUZZ_TARGETS api_body cli_configuration delta directory_record forge_answer git_credential gitmodules jq lfs_batch object pack pack_entry pack_index pkt_line push_request reach_index received_pack regexp repo_entry template upload_request v2_request)
# On: Dannan and Dagda are the installed packages (find_package), never copies, and the install
# rules are defined, as a Debian build has it. Off: each is fetched at its pin.
option(ILMARINEN_SYSTEM_DEPENDENCIES "Build against the installed Dannan and Dagda and define the install rules" OFF)
# On: the administration API also takes the access tokens of the Lughs that lugh.issuers names, by
# Lugh's installed client. Off: a node that names one does not start, and says why.
option(ILMARINEN_LUGH "Take Lugh's sign-on on the administration API; needs ILMARINEN_SYSTEM_DEPENDENCIES" OFF)

# Boost comes only through dannan::dannan, at Dannan's exact pin: a Boost found here first
# would define Boost::headers from another copy (Debian's), and Dannan's own lookup would reuse it.
find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto SSL)
find_package(Threads REQUIRED)
include(GNUInstallDirs)

# Dannan's one sanitizer switch, honoured by name for Ilmarinen's own targets: `address` (ASan
# with UBSan) or `thread` (TSan). A sanitizer instruments every library in the process, so it
# builds Dannan and Dagda from source with the same flags; an installed library has none.
set(DANNAN_SANITIZE "" CACHE STRING "Sanitizer for every target: empty, address or thread")
if(DANNAN_SANITIZE STREQUAL "address")
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
  add_link_options(-fsanitize=address,undefined)
elseif(DANNAN_SANITIZE STREQUAL "thread")
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
elseif(NOT DANNAN_SANITIZE STREQUAL "")
  message(FATAL_ERROR "DANNAN_SANITIZE is address, thread or empty, not '${DANNAN_SANITIZE}'")
endif()
if(ILMARINEN_SYSTEM_DEPENDENCIES AND NOT DANNAN_SANITIZE STREQUAL "")
  message(FATAL_ERROR "DANNAN_SANITIZE=${DANNAN_SANITIZE} needs Dannan and Dagda built from source: turn ILMARINEN_SYSTEM_DEPENDENCIES off")
endif()
if(ILMARINEN_LUGH AND NOT ILMARINEN_SYSTEM_DEPENDENCIES)
  message(FATAL_ERROR "ILMARINEN_LUGH needs Lugh's installed client and the Dannan it was built on: turn ILMARINEN_SYSTEM_DEPENDENCIES on")
endif()

# Dannan, the network layer, and Dagda, the store, each at its tag, cloned from the sibling
# checkout into the build tree, so building Ilmarinen never touches ../dannan or ../dagda. A path
# or a URL: STRING, as a PATH entry would make a URL given with -D into a path under the source
# tree.
set(ILMARINEN_DANNAN_REPOSITORY "${CMAKE_CURRENT_SOURCE_DIR}/../dannan" CACHE STRING "Dannan's repository, a path or a URL")
set(ILMARINEN_DAGDA_REPOSITORY "${CMAKE_CURRENT_SOURCE_DIR}/../dagda" CACHE STRING "Dagda's repository, a path or a URL")
# Not cache variables: a moved pin must take effect in a build tree that already exists.
# Dannan 0.14.1: its zlib and SHA-1 with collision detection, which packs need, its HTTP server,
# and data-lane reassembly that pauses a reader the memory ledger cannot hold rather than dropping
# the control session; on the stack's Boost 1.92.0. 0.14.1: an exchange released late no longer
# answers the next request on its connection. 0.14.2: an exchange that ended badly gives its place
# back, so a long-running server does not come to answer 503 to everything.
# 0.16.0: the admin kit (dannan/admin/). Not tagged yet: this branch merges only once it is.
set(ILMARINEN_DANNAN_TAG "0.16.0")
set(ILMARINEN_DANNAN_VERSION "0.16.0")
# Dagda 0.8.5: CONTROL objects and claims owed to the nodes that were away, with their copy count
# (contract 8), and the collector over every open register space; repair that does not stall, a
# collector that keeps what a newly accepted head names, and journals that a refused write or a
# disk read error no longer cut. 0.8.6: a node back from a partition reads caught up again once
# it has its peers' heads.
set(ILMARINEN_DAGDA_TAG "0.8.6")
set(ILMARINEN_DAGDA_VERSION "0.8.6")
include(FetchContent)
if(ILMARINEN_SYSTEM_DEPENDENCIES)
  # Dannan is found by minor, at least the pinned patch (its SameMinorVersion). Dagda's package
  # matches its release exactly: no release promises another's ABI yet.
  find_package(dannan ${ILMARINEN_DANNAN_VERSION} CONFIG REQUIRED)
  find_package(dagda ${ILMARINEN_DAGDA_VERSION} EXACT CONFIG REQUIRED)
  if(ILMARINEN_LUGH)
    find_package(lugh CONFIG REQUIRED)
  endif()
else()
  # One process, one Dannan: a build that already has it keeps its own.
  if(NOT TARGET dannan::dannan)
    # OVERRIDE_FIND_PACKAGE: Dagda's find_package(dannan) takes this one, not an installed one.
    FetchContent_Declare(dannan GIT_REPOSITORY "${ILMARINEN_DANNAN_REPOSITORY}" GIT_TAG "${ILMARINEN_DANNAN_TAG}" OVERRIDE_FIND_PACKAGE)
    set(DANNAN_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(DANNAN_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(dannan)
  endif()
  if(NOT TARGET dagda::dagda)
    FetchContent_Declare(dagda GIT_REPOSITORY "${ILMARINEN_DAGDA_REPOSITORY}" GIT_TAG "${ILMARINEN_DAGDA_TAG}")
    set(DAGDA_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(dagda)
  endif()
endif()

# Every TSan run passes the stack's one list of suppressions, which Dannan names whether found
# installed or fetched; tools/ci.sh reads its path here.
if(DEFINED DANNAN_TSAN_SUPPRESSIONS)
  file(WRITE "${PROJECT_BINARY_DIR}/tsan-suppressions.path" "${DANNAN_TSAN_SUPPRESSIONS}")
endif()

# Only Ilmarinen's own code is instrumented for libFuzzer's coverage, so the
# fuzzer explores Ilmarinen's parsers and not Dannan's or Dagda's internals.
# The fuzz step builds with DANNAN_SANITIZE=address, which instruments all of
# them for ASan and UBSan alike.
if(ILMARINEN_BUILD_FUZZING)
  add_compile_options(-fsanitize=fuzzer-no-link)
endif()

add_library(ilmarinen_warnings INTERFACE)
target_compile_options(ilmarinen_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # The lock annotations are checked, not decorative.
  target_compile_options(ilmarinen_warnings INTERFACE -Wthread-safety)
endif()
if(ILMARINEN_WARNINGS_AS_ERRORS)
  target_compile_options(ilmarinen_warnings INTERFACE -Werror)
endif()

configure_file(ilmarinen/include/ilmarinen/version.h.in ${PROJECT_BINARY_DIR}/generated/ilmarinen/version.h @ONLY)

add_subdirectory(ilmarinen)
add_subdirectory(tools)

if(ILMARINEN_BUILD_TESTING)
  find_package(GTest 1.14 CONFIG REQUIRED)
  add_subdirectory(ilmarinen/test)
endif()

if(ILMARINEN_BUILD_FUZZING)
  add_subdirectory(ilmarinen/fuzz)
endif()
