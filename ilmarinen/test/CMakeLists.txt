#
# Ilmarinen - The Forge
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#

add_executable(ilmarinen_tests
  access_test.cpp
  admin_cluster_members_test.cpp
  admin_plugin_manifest_test.cpp
  admin_routes_test.cpp
  admin_token_verifier_test.cpp
  api_model_test.cpp
  api_service_test.cpp
  auth_token_test.cpp
  cli_api_test.cpp
  cli_auth_test.cpp
  cli_command_test.cpp
  cli_config_test.cpp
  cli_configuration_test.cpp
  cli_fields_test.cpp
  cli_flags_test.cpp
  cli_forge_test.cpp
  cli_jq_test.cpp
  cli_manual_test.cpp
  cli_git_test.cpp
  cli_json_output_test.cpp
  cli_pager_test.cpp
  cli_printing_test.cpp
  cli_prompt_test.cpp
  cli_repo_test.cpp
  cli_node_test.cpp
  cli_token_test.cpp
  cli_user_test.cpp
  cli_repository_test.cpp
  cli_root_test.cpp
  cli_skill_test.cpp
  cli_system_test.cpp
  cli_table_test.cpp
  cli_template_test.cpp
  directory_index_walk_test.cpp
  directory_records_test.cpp
  directory_test.cpp
  fuzz_smoke_test.cpp
  git_commit_test.cpp
  git_delta_test.cpp
  git_gitmodules_test.cpp
  git_object_test.cpp
  git_pack_index_test.cpp
  git_pack_test.cpp
  git_ref_name_test.cpp
  git_tree_test.cpp
  http_git_service_test.cpp
  http_tls_test.cpp
  lfs_batch_test.cpp
  node_caught_up_gate_test.cpp
  node_counters_test.cpp
  node_figures_test.cpp
  node_init_test.cpp
  node_ioc_check_test.cpp
  node_peer_check_test.cpp
  node_refusals_log_test.cpp
  node_service_drain_test.cpp
  node_settings_test.cpp
  node_stop_test.cpp
  protocol_pkt_line_test.cpp
  protocol_receive_pack_test.cpp
  protocol_response_test.cpp
  protocol_upload_pack_test.cpp
  protocol_v2_test.cpp
  repo_advertisement_test.cpp
  repo_bitmap_test.cpp
  repo_control_claims_test.cpp
  repo_copy_census_test.cpp
  repo_fetch_command_test.cpp
  repo_fetch_pack_test.cpp
  repo_locator_test.cpp
  repo_lfs_store_test.cpp
  repo_ls_refs_test.cpp
  repo_maintenance_test.cpp
  repo_object_reader_test.cpp
  repo_pack_store_test.cpp
  repo_progress_test.cpp
  repo_purge_test.cpp
  repo_push_command_test.cpp
  repo_push_test.cpp
  repo_reach_builder_test.cpp
  repo_reach_command_test.cpp
  repo_reach_index_test.cpp
  repo_reach_select_test.cpp
  repo_reach_view_test.cpp
  repo_readme_test.cpp
  repo_ready_check_test.cpp
  repo_spool_sweep_test.cpp
  repo_received_pack_test.cpp
  repo_records_test.cpp
  repo_refill_test.cpp
  repo_repack_run_test.cpp
  repo_repack_test.cpp
  repo_repositories_test.cpp
  repo_serve_test.cpp
  repo_shard_test.cpp
  repo_v0_fetch_command_test.cpp
  repo_walk_graph_test.cpp
  repo_walk_test.cpp
  tools_ilm_test.cpp
  tools_ilmarinend_test.cpp
  version_test.cpp
)
# The fuzz targets, smoked by fuzz_smoke_test.cpp.
foreach(format ${ILMARINEN_FUZZ_TARGETS})
  target_sources(ilmarinen_tests PRIVATE ../fuzz/${format}_fuzz.cpp)
endforeach()
target_link_libraries(ilmarinen_tests PRIVATE ilmarinen dannan::testing dagda::test_fixtures GTest::gtest_main ilmarinen_warnings)
if(ILMARINEN_LUGH)
  target_link_libraries(ilmarinen_tests PRIVATE lugh::client)
  set_property(SOURCE admin_routes_test.cpp tools_ilmarinend_test.cpp APPEND PROPERTY COMPILE_DEFINITIONS ILMARINEN_LUGH)
endif()
# The process tests run the real programs.
add_dependencies(ilmarinen_tests ilm ilmarinend)
target_compile_definitions(ilmarinen_tests PRIVATE ILM_BINARY="$<TARGET_FILE:ilm>"
  ILMARINEND_BINARY="$<TARGET_FILE:ilmarinend>"
  ILMARINEN_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
  # The IoC check reads the library's and the daemon's sources; the skill's test, the skill.
  ILMARINEN_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
  # Dannan's and Dagda's fixtures make their directories here, inside the build tree.
  DANNAN_TEST_TEMP_ROOT="${CMAKE_CURRENT_BINARY_DIR}/tmp")
