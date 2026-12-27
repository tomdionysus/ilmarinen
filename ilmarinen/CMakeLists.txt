#
# Ilmarinen - The Forge
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

# Public headers are ilmarinen/include/ilmarinen/*.h, included as "ilmarinen/x.h"; everything
# else is included from the repository root as "ilmarinen/<subsystem>/x.h".

# The server, linked into ilmarinend and the tests; static, as no other program links it.
# The OpenAPI document as written, carried into the library as it is (api/service.h).
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/api/openapi.json" ILMARINEN_OPENAPI_DOCUMENT)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/api/openapi.json")
configure_file(api/openapi.cpp.in "${PROJECT_BINARY_DIR}/generated/ilmarinen/api/openapi.cpp" @ONLY)

add_library(ilmarinen STATIC
  "${PROJECT_BINARY_DIR}/generated/ilmarinen/api/openapi.cpp"
  access/access.cpp
  admin/cluster_members.cpp
  admin/token_verifier.cpp
  api/model.cpp
  api/service.cpp
  api/times.cpp
  auth/authenticate.cpp
  auth/token.cpp
  cli/api.cpp
  cli/auth.cpp
  cli/command.cpp
  cli/config.cpp
  cli/configuration.cpp
  cli/fields.cpp
  cli/flags.cpp
  cli/forge.cpp
  cli/jq.cpp
  cli/json_output.cpp
  cli/pager.cpp
  cli/printing.cpp
  cli/prompt.cpp
  cli/regexp.cpp
  cli/git.cpp
  cli/listing.cpp
  cli/repo.cpp
  cli/node.cpp
  cli/token.cpp
  cli/user.cpp
  cli/repository.cpp
  cli/root.cpp
  cli/system.cpp
  cli/table.cpp
  cli/template.cpp
  cli/timefmt.cpp
  directory/directory.cpp
  directory/index_walk.cpp
  directory/late_records.cpp
  directory/name_claims.cpp
  directory/name_keeping.cpp
  directory/records.cpp
  git/commit.cpp
  git/delta.cpp
  git/gitmodules.cpp
  git/object.cpp
  git/pack.cpp
  git/pack_index.cpp
  git/ref_name.cpp
  git/tree.cpp
  http/body.cpp
  http/git_service.cpp
  http/outbox.cpp
  http/route_guard.cpp
  http/tls.cpp
  lfs/batch.cpp
  node/await_opening.cpp
  node/await_shards.cpp
  node/caught_up_gate.cpp
  node/counters.cpp
  node/figures.cpp
  node/init.cpp
  node/peer_check.cpp
  node/refusals_log.cpp
  node/settings.cpp
  protocol/pkt_line.cpp
  protocol/receive_pack.cpp
  protocol/response.cpp
  protocol/upload_pack.cpp
  protocol/v2.cpp
  repo/advertisement.cpp
  repo/bitmap.cpp
  repo/control_claims.cpp
  repo/control_reads.cpp
  repo/copy_census.cpp
  repo/fetch_command.cpp
  repo/fetch_pack.cpp
  repo/locator.cpp
  repo/lfs_store.cpp
  repo/ls_refs.cpp
  repo/maintenance.cpp
  repo/object_reader.cpp
  repo/pack_sender.cpp
  repo/pack_objects.cpp
  repo/pack_store.cpp
  repo/progress.cpp
  repo/purge.cpp
  repo/push.cpp
  repo/push_command.cpp
  repo/reach_builder.cpp
  repo/reach_command.cpp
  repo/reach_index.cpp
  repo/reach_select.cpp
  repo/reach_view.cpp
  repo/ready_check.cpp
  repo/readme.cpp
  repo/received_pack.cpp
  repo/records.cpp
  repo/refill.cpp
  repo/repack.cpp
  repo/repositories.cpp
  repo/serve.cpp
  repo/shard.cpp
  repo/snapshot.cpp
  repo/spool.cpp
  repo/spool_files.cpp
  repo/v0_fetch_command.cpp
  repo/term_leases.cpp
  repo/walk.cpp
  repo/work_leases.cpp
  version.cpp
)
# The Unicode categories and scripts of `--jq`'s regular expressions
# (cli/regexp.cpp): made at build time, by a host tool of ours, from the
# vendored Unicode data (third_party/unicode), so the data files are the only
# source.
add_executable(ilmarinen_unicode_tables ${PROJECT_SOURCE_DIR}/tools/unicode_tables.cpp)
target_link_libraries(ilmarinen_unicode_tables PRIVATE ilmarinen_warnings)
set(ilmarinen_unicode_data ${PROJECT_SOURCE_DIR}/third_party/unicode/UnicodeData.txt ${PROJECT_SOURCE_DIR}/third_party/unicode/Scripts.txt)
set(ilmarinen_unicode_tables_inc ${PROJECT_BINARY_DIR}/generated/ilmarinen/cli/unicode_tables.inc)
add_custom_command(OUTPUT ${ilmarinen_unicode_tables_inc}
                   COMMAND ${CMAKE_COMMAND} -E make_directory ${PROJECT_BINARY_DIR}/generated/ilmarinen/cli
                   COMMAND ilmarinen_unicode_tables ${ilmarinen_unicode_data} ${ilmarinen_unicode_tables_inc}
                   DEPENDS ilmarinen_unicode_tables ${ilmarinen_unicode_data}
                   COMMENT "The Unicode category and script tables, from Unicode's data files" VERBATIM)
target_sources(ilmarinen PRIVATE ${ilmarinen_unicode_tables_inc})
set_source_files_properties(cli/regexp.cpp PROPERTIES OBJECT_DEPENDS ${ilmarinen_unicode_tables_inc})
target_include_directories(ilmarinen
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/generated>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}>
)
target_link_libraries(ilmarinen
  PUBLIC dannan::dannan dagda::dagda OpenSSL::SSL OpenSSL::Crypto Threads::Threads
  PRIVATE ilmarinen_warnings
)
