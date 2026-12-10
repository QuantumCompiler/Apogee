# The CLI application's tests. Directory layout mirrors source/'s packages.
#
# Note what these targets link: the modules and Catch2 -- NOT the `apogee`
# executable. That is the library-first split doing its job, and
# apogee_assert_link_policy() in the top-level CMakeLists fails the configure
# step if it ever stops being true.
#
# Tests must stay hermetic: no network, no models, no writes outside the test's
# own temp directory. A test that needs a live provider is not a unit test.

include(Catch)

# The suites, one OBJECT library per layer (Architecture A4, ADR 0004): a
# layer's tests link that layer's modules and the layers below, so a test that
# includes a header from above its layer does not compile -- a behavior that
# spans layers is tested in the highest layer it touches. The support files
# each sit with the lowest layer whose headers they include.
#
# One executable still runs them all, under its old name and with every test
# name unchanged: the libraries are how the suites COMPILE, not how they run.

add_library(apogee_tests_infrastructure OBJECT
    infrastructure/platform/platform_test.cpp
    infrastructure/platform/current_user_test.cpp
    infrastructure/platform/replace_binary_test.cpp
    infrastructure/platform/pid_lock_test.cpp
    infrastructure/platform/launchd_test.cpp
    infrastructure/platform/file_lock_test.cpp
    infrastructure/platform/network_test.cpp
    infrastructure/platform/child_process_test.cpp
    infrastructure/platform/ffmpeg_test.cpp
    infrastructure/platform/ffmpeg_assembly_test.cpp
    infrastructure/platform/system_info_test.cpp
    infrastructure/platform/termination_test.cpp
    infrastructure/platform/xcode_test.cpp
    infrastructure/ansi/ansi_test.cpp
    infrastructure/ansi/inert_test.cpp
    infrastructure/events/bus_test.cpp
    support/git_http_server.h
    support/git_http_server.cpp
    support/env_guard.h
    support/env_guard.cpp
    support/file_time.h
    support/file_time.cpp
    support/file_link.h
    support/file_link.cpp
    support/temp_mode_watch.h
    support/temp_mode_watch.cpp
    support/fake_child.h
    support/memory_pipe.h
    support/fake_mlx_driver.h
    support/fake_ffmpeg.h
    support/fake_xcode.h
    support/fake_launchd.h
    support/gguf_builder.h
    support/mlx_model.h
    support/pipeline_model.h
    support/voice_model.h
    support/terminal_model.h
    support/terminal_model.cpp
    support/terminal_output.h
    support/terminal_output.cpp
    support/embedding_fixtures.h
    support/towered_configs.h
    support/draft_head_configs.h
    support/text_edits.h
    support/printed_command.h
    support/printed_command.cpp
    support/hermetic_stdin.cpp
    support/hermetic_home.cpp
)
target_link_libraries(apogee_tests_infrastructure PRIVATE apogee_infrastructure Catch2::Catch2)

add_library(apogee_tests_data OBJECT
    data/contracts/config_test.cpp
    data/contracts/config_edit_test.cpp
    data/contracts/config_edit_observer_test.cpp
    data/contracts/config_diff_test.cpp
    data/contracts/jsonc_test.cpp
    data/contracts/config_migrate_test.cpp
    data/contracts/config_jsonc_test.cpp
    data/contracts/symphony_spec_test.cpp
    data/contracts/symphony_walk_test.cpp
    data/contracts/host_test.cpp
    data/contracts/collection_name_test.cpp
    data/contracts/suggested_command_test.cpp
    data/contracts/backend_door_test.cpp
    data/contracts/server_tools_test.cpp
    data/contracts/mcp_serve_test.cpp
    data/contracts/config_adapters_test.cpp
    data/contracts/review_skill_test.cpp
    data/contracts/review_targets_test.cpp
    data/contracts/utf8_test.cpp
    data/contracts/captions_test.cpp
    data/contracts/video_project_test.cpp
    data/contracts/todo_test.cpp
    data/contracts/text_diff_test.cpp
    data/contracts/layout_test.cpp
    data/contracts/paths_test.cpp
    data/contracts/types_test.cpp
    support/channel_guard.h
    support/channel_guard.cpp
    data/backends/mock_test.cpp
    data/transport/sse_parser_test.cpp
    data/transport/http_client_test.cpp
    data/backends/anthropic_test.cpp
    data/backends/model_roster_test.cpp
    data/backends/factory_test.cpp
    data/backends/openai_test.cpp
    data/backends/google_test.cpp
    data/backends/openai_embed_test.cpp
    data/backends/google_embed_test.cpp
    data/backends/embedding_batch_test.cpp
    data/backends/llamacpp_embed_test.cpp
    data/backends/llamacpp_test.cpp
    data/backends/llamacpp_prompt_cache_test.cpp
    data/backends/llamacpp_adapters_test.cpp
    data/backends/llama_bases_test.cpp
    data/backends/media_batch_test.cpp
    data/backends/adapters_test.cpp
    data/backends/prompt_cache_test.cpp
    data/backends/sampling_test.cpp
    data/backends/claude_cli_events_test.cpp
    data/backends/claude_cli_test.cpp
    data/backends/ollama_cli_test.cpp
    data/backends/codex_cli_test.cpp
    data/backends/gemini_cli_test.cpp
    data/backends/mlx_protocol_test.cpp
    data/backends/channel_provider_test.cpp
    data/backends/mlx_local_test.cpp
    data/backends/mlx_driver_test.cpp
    data/backends/mlx_embed_test.cpp
    data/backends/mlx_embed_driver_test.cpp
    data/modelstore/gguf_inspect_test.cpp
    data/modelstore/kv_cache_test.cpp
    data/modelstore/footprint_test.cpp
    data/modelstore/mlx_info_test.cpp
    data/modelstore/pipeline_info_test.cpp
    data/modelstore/voice_info_test.cpp
    data/modelstore/base_model_test.cpp
    data/contracts/sha256_test.cpp
    data/contracts/converter_support_test.cpp
    data/modelstore/store_test.cpp
    data/modelstore/sidecar_test.cpp
    data/transport/jsonl_framer_test.cpp
    data/backends/think_filter_test.cpp
    data/backends/markup_filter_test.cpp
    data/backends/native_tool_calls_test.cpp
    data/backends/model_profile_test.cpp
    data/backends/chat_template_test.cpp
    data/backends/provider_probe_test.cpp
    support/fake_existence_view.h
    data/embedstore/store_test.cpp
    data/embedstore/vector_test.cpp
    data/embedstore/fts_query_test.cpp
    data/embedstore/chunk_test.cpp
    data/embedstore/ingest_test.cpp
    data/logger/session_test.cpp
    data/secrets/store_test.cpp
    data/secrets/devices_test.cpp
    data/secrets/people_test.cpp
    data/secrets/grants_test.cpp
    data/tls/identity_test.cpp
    data/runtime/serve_record_test.cpp
    data/audit/audit_test.cpp
    data/usage/ledger_test.cpp
    data/secrets/resolve_test.cpp
    data/contracts/assets_test.cpp
    data/embedstore/metadata_test.cpp
    data/embedstore/graph_test.cpp
    data/embedstore/graph_search_test.cpp
    data/embedstore/graph_communities_test.cpp
    data/embedstore/graph_dedupe_test.cpp
    data/embedstore/graph_multi_test.cpp
    data/embedstore/graph_code_test.cpp
    data/embedstore/graph_navigate_test.cpp
    support/graph_fixture.h
    support/graph_fixture.cpp
    support/fake_transport.h
    support/fake_llama.h
    support/fake_transport.cpp
    support/media_fakes.h
    support/wan_original.h
)
target_link_libraries(apogee_tests_data PRIVATE apogee_data apogee_infrastructure Catch2::Catch2)

add_library(apogee_tests_business OBJECT
    business/harness/harness_test.cpp
    business/harness/call_gate_test.cpp
    business/harness/lanes_test.cpp
    business/harness/admission_test.cpp
    business/harness/factory_harness_test.cpp
    business/harness/provider_capability_test.cpp
    business/harness/llamacpp_harness_test.cpp
    business/harness/roles_test.cpp
    business/harness/residency_test.cpp
    business/models/lineage_test.cpp
    business/models/acquire_test.cpp
    business/models/convert_test.cpp
    business/models/migrate_test.cpp
    business/models/quantize_test.cpp
    business/models/source_ollama_test.cpp
    business/models/source_hf_test.cpp
    business/releases/release_test.cpp
    business/releases/host_test.cpp
    business/releases/unpack_test.cpp
    business/releases/stage_test.cpp
    business/releases/notifier_test.cpp
    support/archive_builder.h
    support/archive_builder.cpp
    business/agentloop/rag_test.cpp
    business/agentloop/retrieval_test.cpp
    business/agentloop/rerank_test.cpp
    business/agentloop/query_rewrite_test.cpp
    business/agentloop/tool_selection_test.cpp
    business/agentloop/tool_summary_test.cpp
    business/agentloop/turn_tools_test.cpp
    business/agentloop/reasoning_summary_test.cpp
    business/agentloop/conformance_test.cpp
    business/agent/tool_test.cpp
    business/agent/tool_definition_test.cpp
    business/devicetools/remote_test.cpp
    business/devicetools/host_test.cpp
    business/agent/fetch_url_test.cpp
    business/agent/web_search_test.cpp
    business/agent/readable_test.cpp
    business/agentloop/loop_test.cpp
    business/agentloop/anthropic_loop_test.cpp
    business/agentloop/content_test.cpp
    business/agentloop/budget_test.cpp
    business/agentloop/attachments_test.cpp
    business/agentloop/media_test.cpp
    business/agentloop/question_test.cpp
    business/agentloop/thinking_test.cpp
    business/agentloop/recall_test.cpp
    business/agentloop/side_call_test.cpp
    business/agentloop/member_call_test.cpp
    business/agentloop/validate_test.cpp
    business/tools/fs_test.cpp
    business/tools/shell_test.cpp
    business/tools/notes_test.cpp
    business/tools/todo_test.cpp
    business/tools/delegate_test.cpp
    business/tools/git_test.cpp
    business/tools/rag_query_test.cpp
    business/tools/gate_test.cpp
    business/tools/environment_test.cpp
    business/tools/toolsets_test.cpp
    business/tools/consult_test.cpp
    business/tools/graph_nav_test.cpp
    business/tools/tool_args_validation_test.cpp
    business/mcp/types_test.cpp
    business/mcp/transport_test.cpp
    business/mcp/client_test.cpp
    business/mcp/registry_test.cpp
    business/mcp/serve_stdio_test.cpp
    business/mcp/code_exec_server_test.cpp
    business/forge/forge_test.cpp
    business/forge/gh_transport_test.cpp
    business/forge/glab_transport_test.cpp
    business/review/diff_test.cpp
    business/review/engine_test.cpp
    business/review/sweep_test.cpp
    business/video/runtime_test.cpp
    business/video/generation_test.cpp
    business/video/video_driver_test.cpp
    business/video/video_mlx_driver_test.cpp
    business/video/voice_test.cpp
    business/video/voice_driver_test.cpp
    business/video/voice_mlx_driver_test.cpp
    business/video/compose_test.cpp
    business/scaffold/mcp_server_test.cpp
    business/scaffold/agent_test.cpp
    business/scaffold/symphony_test.cpp
    business/agentloop/structured_test.cpp
    business/agentloop/review_context_test.cpp
    business/knowledge/record_test.cpp
    business/knowledge/clerk_test.cpp
    business/knowledge/store_test.cpp
    business/knowledge/query_test.cpp
    business/knowledge/refine_test.cpp
    business/knowledge/export_test.cpp
    business/graph/extract_test.cpp
    business/graph/build_test.cpp
    business/graph/records_test.cpp
    business/agentloop/graph_context_test.cpp
    business/graph/communities_test.cpp
    business/graph/graph_multi_test.cpp
    business/graph/code_extract_test.cpp
    business/graph/code_parser_test.cpp
    business/graph/code_resolve_test.cpp
    business/graph/code_build_test.cpp
    business/graph/navigate_test.cpp
    business/graph/report_test.cpp
    business/graph/export_test.cpp
    business/agentloop/graph_named_test.cpp
    business/training/script_runner_test.cpp
    business/training/python_env_test.cpp
    business/training/kit_test.cpp
    business/training/synth_test.cpp
    business/training/datasets_test.cpp
    business/training/scrub_test.cpp
    business/training/session_export_test.cpp
    business/training/prepare_script_test.cpp
    business/training/trainer_test.cpp
    business/training/progress_contract_test.cpp
    business/training/manifest_test.cpp
    business/training/store_test.cpp
    business/training/eval_test.cpp
    business/training/promote_test.cpp
    business/training/convert_test.cpp
    business/training/mlx_convert_test.cpp
    business/training/pipeline_test.cpp
    business/training/regime_test.cpp
    business/training/regime_specs_test.cpp
    business/training/role_kits_test.cpp
    business/training/protocol_assets_test.cpp
    business/training/protocol_eval_test.cpp
    business/training/protocol_suite_test.cpp
    business/training/cycle_test.cpp
    business/tasks/task_test.cpp
    business/tasks/ledger_test.cpp
    business/tasks/queue_test.cpp
    business/tasks/event_log_test.cpp
    business/tasks/policy_test.cpp
    business/tasks/unattended_test.cpp
    business/tasks/runner_test.cpp
    business/tasks/view_test.cpp
    business/tasks/recipe_test.cpp
    business/scope/scope_test.cpp
    business/scope/meter_test.cpp
    business/symphony/definition_test.cpp
    business/symphony/runner_test.cpp
    business/symphony/tools_test.cpp
    business/symphony/view_test.cpp
    support/fake_mcp_server.cpp
    support/fake_mcp_server.h
)
# zlib for the release archives the update's tests build (support/archive_builder,
# 64a): the inflater's own library, deflating what it inflates.
target_link_libraries(apogee_tests_business PRIVATE apogee_business apogee_data
                      apogee_infrastructure Catch2::Catch2 ZLIB::ZLIB)

add_library(apogee_tests_presentation OBJECT
    presentation/cli/registry_test.cpp
    presentation/cli/provider_offer_test.cpp
    presentation/cli/providers_cmd_test.cpp
    presentation/cli/read_documents_test.cpp
    presentation/cli/mcp_presets_cmd_test.cpp
    presentation/cli/mcp_serve_test.cpp
    presentation/cli/acp_cmd_test.cpp
    presentation/cli/serve_build_test.cpp
    presentation/cli/serve_cmd_test.cpp
    presentation/cli/serve_status_test.cpp
    presentation/cli/audit_cmd_test.cpp
    presentation/cli/serve_activity_cmd_test.cpp
    presentation/cli/serve_service_cmd_test.cpp
    presentation/cli/served_notice_test.cpp
    presentation/cli/host_mcp_servers_test.cpp
    presentation/acp/jsonrpc_test.cpp
    presentation/acp/server_test.cpp
    presentation/acp/host_servers_test.cpp
    presentation/acp/translate_test.cpp
    presentation/cli/review_cmd_test.cpp
    presentation/cli/review_mr_test.cpp
    presentation/cli/system_cmd_test.cpp
    presentation/cli/tui_cmd_test.cpp
    presentation/cli/line_tokens_test.cpp
    presentation/cli/suggested_command_test.cpp
    presentation/cli/tui_agents_test.cpp
    presentation/cli/tui_doctor_test.cpp
    presentation/cli/tui_knowledge_test.cpp
    presentation/cli/remote_parity_test.cpp
    presentation/cli/tui_parity_test.cpp
    presentation/cli/tui_runner_test.cpp
    presentation/cli/tui_session_test.cpp
    presentation/cli/tui_task_test.cpp
    presentation/cli/tui_training_test.cpp
    presentation/cli/tui_workbench_test.cpp
    presentation/cli/root_test.cpp
    presentation/cli/models_pull_test.cpp
    presentation/cli/models_pull_cancel_test.cpp
    presentation/cli/models_pull_projector_test.cpp
    presentation/cli/models_migrate_test.cpp
    presentation/cli/models_convert_test.cpp
    presentation/cli/models_mlx_test.cpp
    presentation/cli/models_pipeline_test.cpp
    presentation/cli/models_voice_test.cpp
    presentation/cli/models_wan_test.cpp
    presentation/cli/models_converter_support_test.cpp
    presentation/cli/video_runtime_test.cpp
    presentation/cli/video_generate_test.cpp
    presentation/cli/video_cmd_test.cpp
    presentation/cli/voice_say_test.cpp
    presentation/cli/video_compose_test.cpp
    presentation/cli/bootstrap_cmd_test.cpp
    presentation/cli/model_chain_test.cpp
    presentation/cli/job_stream_test.cpp
    presentation/cli/notes_test.cpp
    presentation/cli/complete_sources_test.cpp
    presentation/cli/complete_structured_test.cpp
    presentation/cli/models_test.cpp
    presentation/cli/suite_residency_test.cpp
    presentation/cli/config_cmd_test.cpp
    presentation/cli/config_lifecycle_test.cpp
    presentation/cli/attachment_guard_test.cpp
    presentation/operations/retrieval_test.cpp
    presentation/operations/serve_settings_test.cpp
    presentation/operations/serve_service_test.cpp
    presentation/operations/backend_names_test.cpp
    presentation/operations/suites_test.cpp
    presentation/operations/system_view_test.cpp
    presentation/tui/shell_test.cpp
    presentation/tui/session_view_test.cpp
    presentation/tui/list_view_test.cpp
    presentation/tui/progress_test.cpp
    presentation/tui/monitor_bar_test.cpp
    presentation/cli/helpers_test.cpp
    presentation/cli/interrupt_test.cpp
    presentation/cli/tool_vectors_test.cpp
    presentation/views/ask_prompt_test.cpp
    presentation/views/thinking_view_test.cpp
    presentation/views/status_line_test.cpp
    presentation/views/download_progress_test.cpp
    presentation/views/cli_reporter_test.cpp
    presentation/views/answer_view_test.cpp
    presentation/markdown/inline_test.cpp
    presentation/markdown/stream_renderer_test.cpp
    presentation/markdown/corpus_test.cpp
    presentation/cli/chat_test.cpp
    presentation/cli/chat_history_test.cpp
    presentation/cli/check_test.cpp
    presentation/cli/apps_cmd_test.cpp
    presentation/cli/capabilities_cmd_test.cpp
    presentation/cli/devices_cmd_test.cpp
    presentation/cli/people_cmd_test.cpp
    presentation/cli/usage_cmd_test.cpp
    presentation/cli/private_writers_test.cpp
    presentation/cli/lifecycle_test.cpp
    presentation/cli/reset_test.cpp
    presentation/cli/update_cmd_test.cpp
    presentation/cli/update_notice_test.cpp
    presentation/machine/machine_mode_test.cpp
    presentation/views/line_reader_test.cpp
    presentation/cli/chat_attachments_test.cpp
    presentation/cli/attachment_graph_test.cpp
    presentation/operations/graph_sources_test.cpp
    presentation/operations/graph_members_test.cpp
    presentation/operations/graph_notes_test.cpp
    presentation/operations/collections_test.cpp
    presentation/operations/renames_test.cpp
    presentation/operations/store_references_test.cpp
    presentation/operations/backend_fields_test.cpp
    presentation/operations/mcp_presets_test.cpp
    presentation/operations/training_reads_test.cpp
    presentation/operations/dataset_core_test.cpp
    presentation/operations/pipeline_events_test.cpp
    presentation/operations/capabilities_test.cpp
    presentation/operations/read_views_test.cpp
    presentation/cli/chat_completer_test.cpp
    presentation/cli/chat_roster_test.cpp
    presentation/cli/chat_session_test.cpp
    presentation/cli/execute_test.cpp
    presentation/cli/project_context_test.cpp
    presentation/cli/session_todo_test.cpp
    presentation/cli/delegate_session_test.cpp
    presentation/httpserver/handler_test.cpp
    presentation/httpserver/sse_test.cpp
    presentation/httpserver/session_test.cpp
    presentation/httpserver/serve_test.cpp
    presentation/httpserver/mux_test.cpp
    presentation/httpserver/admin_auth_test.cpp
    presentation/httpserver/admin_served_test.cpp
    presentation/httpserver/admin_status_test.cpp
    presentation/httpserver/activity_test.cpp
    presentation/httpserver/admin_activity_test.cpp
    presentation/httpserver/admin_audit_test.cpp
    presentation/httpserver/request_audit_test.cpp
    presentation/httpserver/activity_contents_test.cpp
    presentation/httpserver/admin_devices_test.cpp
    presentation/httpserver/app_scope_test.cpp
    presentation/httpserver/person_access_test.cpp
    presentation/httpserver/person_notes_test.cpp
    presentation/httpserver/person_sessions_test.cpp
    presentation/httpserver/capabilities_route_test.cpp
    presentation/httpserver/device_auth_test.cpp
    presentation/httpserver/command_door_test.cpp
    presentation/httpserver/served_tasks_test.cpp
    presentation/httpserver/command_jobs_test.cpp
    presentation/httpserver/machine_sessions_test.cpp
    presentation/httpserver/model_channel_test.cpp
    presentation/httpserver/pair_route_test.cpp
    presentation/httpserver/admin_config_test.cpp
    presentation/httpserver/admin_events_test.cpp
    presentation/httpserver/jobs_test.cpp
    presentation/httpserver/parity_test.cpp
    presentation/cli/leak_test.cpp
    presentation/httpserver/admin_auth_routes_test.cpp
    presentation/cli/permissions_test.cpp
    presentation/render/json_report_test.cpp
    presentation/render/graph_report_test.cpp
    presentation/cli/analyze_test.cpp
    presentation/cli/agents_test.cpp
    presentation/httpserver/admin_agents_test.cpp
    presentation/httpserver/admin_symphonies_test.cpp
    presentation/cli/knowledge_test.cpp
    presentation/httpserver/admin_knowledge_test.cpp
    presentation/cli/graph_test.cpp
    presentation/cli/graph_code_test.cpp
    presentation/cli/graph_navigate_test.cpp
    presentation/cli/graph_artifacts_test.cpp
    presentation/httpserver/admin_graph_test.cpp
    presentation/httpserver/admin_graphs_test.cpp
    presentation/httpserver/admin_graph_navigate_test.cpp
    presentation/httpserver/admin_suites_test.cpp
    presentation/cli/datasets_test.cpp
    presentation/cli/train_test.cpp
    presentation/cli/train_stream_test.cpp
    presentation/cli/task_test.cpp
    presentation/cli/served_task_test.cpp
    presentation/cli/symphonies_test.cpp
    presentation/httpserver/admin_datasets_test.cpp
    presentation/httpserver/admin_training_test.cpp
    presentation/httpserver/admin_tasks_test.cpp
    support/fake_command.h
    support/fake_command.cpp
    support/cli_home.h
    support/cli_home.cpp
)
target_link_libraries(apogee_tests_presentation PRIVATE apogee_presentation apogee_business
                      apogee_data apogee_infrastructure Catch2::Catch2)

# The cross-cutting suites in crosscutting/ -- the package headers, the smoke
# test, the bundled agents -- read the whole product, so they compile against
# all of it.
add_executable(apogee_tests
    crosscutting/smoke_test.cpp
    crosscutting/packages_test.cpp
    crosscutting/bundled_agents_test.cpp
)

set(APOGEE_TEST_TARGETS apogee_tests_infrastructure apogee_tests_data apogee_tests_business
                        apogee_tests_presentation apogee_tests)
foreach(target IN LISTS APOGEE_TEST_TARGETS)
    # The template-drift test reads the checked-in sample and compares it byte
    # for byte with the template compiled into the binary. It needs to find the
    # asset without depending on the working directory ctest happens to use.
    target_compile_definitions(${target} PRIVATE
        APOGEE_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../assets"
        # Recorded vendor-CLI JSONL, replayed by the framing suite. Same reason
        # as above: found by absolute path, not by whatever directory ctest ran in.
        APOGEE_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        # The cross-surface guard scan reads the command sources themselves: the
        # assertion that survives is "every surface calls it", which needs the tree.
        APOGEE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../source"
        # The training protocol's golden fixture and the stub Python modules the
        # shipped drivers are run under.
        APOGEE_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        # The vendored converter, byte-matched to its compiled-in copy.
        APOGEE_THIRD_PARTY_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../third_party"
        # Catch2 names each test case's hidden function by __COUNTER__, which
        # clang 22 under -Wpedantic reports as a C2y extension at every
        # TEST_CASE. Standard __LINE__ names them just as uniquely here: no
        # file holds two test cases on one line.
        CATCH_CONFIG_NO_COUNTER
    )

    # So tests can `#include "support/fake_command.h"` the same way source files
    # include across packages.
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    apogee_set_target_options(${target})
endforeach()

# The migration test builds a schema-v2 database by hand, through SQLite
# itself, so the v3 migration runs against a real predecessor -- the same
# amalgamation the store uses, which `embedstore` links publicly, so it
# reaches the tests with it and is never linked twice.
target_link_libraries(apogee_tests PRIVATE
    apogee_tests_infrastructure apogee_tests_data apogee_tests_business apogee_tests_presentation
    apogee_core Catch2::Catch2WithMain)
# The executable's Windows manifest (57j): the test runs read text in the
# UTF-8 code page users get, and `platform_test` checks they do.
apogee_windows_manifest(apogee_tests)

# The shell runs a command as a child of its own binary (37f): a test of
# that runs the built `apogee`, found here -- and skips where this build made
# none (CI's unit-test job builds the test binary alone).
target_compile_definitions(apogee_tests_presentation PRIVATE
    APOGEE_EXECUTABLE="$<TARGET_FILE:apogee>")

# Before the discovery, which runs the binary: an image Windows will not load
# fails here by its size rather than there as a bad format.
apogee_guard_image_size(apogee_tests)
if(CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
    # A cross-built binary cannot run where it was built (pr-ci.sh's Windows
    # build on a Mac): it lists its tests when ctest runs, on its own platform.
    catch_discover_tests(apogee_tests DISCOVERY_MODE PRE_TEST)
else()
    catch_discover_tests(apogee_tests)
endif()

# The binary's own contract, exercised the way a user meets it. These run the
# built executable as a subprocess; running a target is not linking it, so the
# link policy above still holds.
add_test(NAME cli.bare_prints_help COMMAND apogee)
set_tests_properties(cli.bare_prints_help PROPERTIES
    PASS_REGULAR_EXPRESSION "Usage: apogee")

add_test(NAME cli.version_flag COMMAND apogee --version)
set_tests_properties(cli.version_flag PROPERTIES
    PASS_REGULAR_EXPRESSION "apogee [0-9]+\\.[0-9]+\\.[0-9]+")

add_test(NAME cli.version_subcommand COMMAND apogee version)
set_tests_properties(cli.version_subcommand PROPERTIES
    PASS_REGULAR_EXPRESSION "apogee [0-9]+\\.[0-9]+\\.[0-9]+")

add_test(NAME cli.help_lists_subcommands COMMAND apogee --help)
set_tests_properties(cli.help_lists_subcommands PROPERTIES
    PASS_REGULAR_EXPRESSION "version")

add_test(NAME cli.unknown_subcommand_fails COMMAND apogee no-such-command)
set_tests_properties(cli.unknown_subcommand_fails PROPERTIES WILL_FAIL TRUE)

add_test(NAME cli.help_lists_config COMMAND apogee --help)
set_tests_properties(cli.help_lists_config PROPERTIES PASS_REGULAR_EXPRESSION "config")

# The layering scan: the module map held to the includes in both directions,
# and the named rules finer than a layer (harness never includes backends).
add_test(NAME harness.layering
    COMMAND "${CMAKE_COMMAND}"
        -DAPOGEE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/../source
        -DAPOGEE_MODULE_MAP=${CMAKE_SOURCE_DIR}/cmake/modules.cmake
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/layering.cmake"
)

# The law next to the code, held true (A5): the eight layer cards present and
# within budget, the test tree mirroring the modules, the ADR index whole, and
# ADR 0001's and ADR 0008's statement of the law equal to the module map.
add_test(NAME harness.layer_context
    COMMAND "${CMAKE_COMMAND}"
        -DAPOGEE_CLI_DIR=${CMAKE_SOURCE_DIR}
        -DAPOGEE_ADR_DIR=${CMAKE_SOURCE_DIR}/../../documentation/adrs/cli
        -DAPOGEE_MODULE_MAP=${CMAKE_SOURCE_DIR}/cmake/modules.cmake
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/layer_context.cmake"
)

# `apogee complete` end to end -- the walking skeleton, fully offline against
# the mock backend. The pattern every later CLI test reuses.
add_test(NAME cli.complete_lifecycle
    COMMAND "${CMAKE_COMMAND}"
        -DAPOGEE_BIN=$<TARGET_FILE:apogee>
        -DAPOGEE_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/complete-e2e-home
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/complete_e2e.cmake"
)

# Non-ASCII homes, prompts and paths on the real binary (57j): a root under an
# accented folder, an accented --system prompt saved byte for byte, an
# attachment named with accents. cmake -P like the case above, so it runs on
# Windows too -- where the executable's UTF-8 manifest is what makes it pass.
add_test(NAME cli.non_ascii
    COMMAND "${CMAKE_COMMAND}"
        -DAPOGEE_BIN=$<TARGET_FILE:apogee>
        -DAPOGEE_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/non-ascii-e2e-home
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/non_ascii_e2e.cmake"
)

# The interactive-never-listens invariant (SPEC.md -> Principles), test-locked
# the day the first interactive command exists. TWO checks, because neither is
# sufficient on its own -- see the header comments in each for why.
#
#   symbols: deterministic; catches code calling listen/accept, ours and any
#            static dependency's, attributed to the object that made the call.
#   runtime: catches a spawned child process holding a port.
#
# Every library the executable links THAT THIS BUILD PRODUCES is scanned --
# static archives and shared libraries alike (llama.cpp is shared under the
# llama preset, and a shared library's imports never show in the executable's
# own symbol table) -- collected by walking the link graph, so a new in-process
# dependency is covered without anyone remembering to list it. Imported system
# libraries are the platform's, not Apogee's code, and are left out. Exactly
# one object may reference listen/accept: httpserver/serve.cpp, the
# `apogee serve` listener, allow-listed by name.
function(apogee_collect_static_archives target visited_var files_var)
    set(visited ${${visited_var}})
    set(files ${${files_var}})
    if(NOT TARGET "${target}")
        return()
    endif()
    get_target_property(aliased "${target}" ALIASED_TARGET)
    if(aliased)
        set(target "${aliased}")
    endif()
    if("${target}" IN_LIST visited)
        return()
    endif()
    list(APPEND visited "${target}")
    get_target_property(type "${target}" TYPE)
    get_target_property(imported "${target}" IMPORTED)
    if(type STREQUAL "STATIC_LIBRARY")
        list(APPEND files "$<TARGET_FILE:${target}>")
    elseif((type STREQUAL "SHARED_LIBRARY" OR type STREQUAL "MODULE_LIBRARY") AND NOT imported)
        list(APPEND files "$<TARGET_FILE:${target}>")
    endif()
    set(deps "")
    # What the final link line actually carries. A static library has no link
    # step of its own: what reaches the executable is its
    # INTERFACE_LINK_LIBRARIES, where CMake records even a PRIVATE dependency
    # (as $<LINK_ONLY:...>). Its LINK_LIBRARIES are compile-time usage only,
    # and walking them scanned archives the linker never sees -- llama.cpp's
    # vendored httplib, cut from `llama-common`'s interface (third_party/
    # CMakeLists.txt, 25b), is the case. An executable or a shared library
    # links its LINK_LIBRARIES into itself, so both lists are walked there.
    set(link_properties LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    if(type STREQUAL "STATIC_LIBRARY")
        set(link_properties INTERFACE_LINK_LIBRARIES)
    endif()
    foreach(property IN LISTS link_properties)
        get_target_property(value "${target}" ${property})
        if(value)
            list(APPEND deps ${value})
        endif()
    endforeach()
    foreach(dep IN LISTS deps)
        if(dep MATCHES "^\\$<LINK_ONLY:(.+)>$")
            set(dep "${CMAKE_MATCH_1}")
        elseif(dep MATCHES "^\\$<" OR dep MATCHES "^::@")
            continue()
        endif()
        apogee_collect_static_archives("${dep}" visited files)
    endforeach()
    set(${visited_var} "${visited}" PARENT_SCOPE)
    set(${files_var} "${files}" PARENT_SCOPE)
endfunction()

set(APOGEE_LINKED_VISITED "")
set(APOGEE_LINKED_ARCHIVES "")
apogee_collect_static_archives(apogee APOGEE_LINKED_VISITED APOGEE_LINKED_ARCHIVES)
string(JOIN "|" APOGEE_LINKED_ARCHIVE_LIST ${APOGEE_LINKED_ARCHIVES})
# FTXUI (32b) reaches the executable through `tui/` and is scanned by the walk
# like any static dependency -- said once, explicitly, so a shell that stopped
# reaching the binary could not leave a compositor's code unscanned.
if(NOT "$<TARGET_FILE:component>" IN_LIST APOGEE_LINKED_ARCHIVES)
    message(FATAL_ERROR "cli.no_listen_symbols would not scan FTXUI's component library: "
                        "the link walk no longer reaches it through apogee_presentation_tui")
endif()
add_test(NAME cli.no_listen_symbols
    COMMAND "${CMAKE_COMMAND}"
        "-DAPOGEE_ARCHIVES=${APOGEE_LINKED_ARCHIVE_LIST}"
        -DAPOGEE_LISTENER_OBJECT=serve.cpp${CMAKE_CXX_OUTPUT_EXTENSION}
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/no_listen_symbols.cmake"
)

# A bare `apogee` off a terminal is the help, byte for byte (32b): the full-screen
# shell is strictly additive, and the root help is pinned beside the suite.
add_test(NAME cli.bare_help
    COMMAND "${CMAKE_COMMAND}"
        -DAPOGEE=$<TARGET_FILE:apogee>
        -DGOLDEN=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cli/root_help.txt
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/bare-help
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/bare_help.cmake"
)

# `apogee serve` exists, and its help must say what a server deployment needs
# to know: the bind policy.
add_test(NAME cli.serve_help COMMAND apogee serve --help)
set_tests_properties(cli.serve_help PROPERTIES PASS_REGULAR_EXPRESSION "allow-remote")

# The HTTP API reference, pinned to the route table in both directions.
add_test(NAME cli.http_api_conformance
    COMMAND "${CMAKE_COMMAND}"
        -DMUX_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/../source/presentation/httpserver/mux.cpp
        -DAPI_DOC=${CMAKE_CURRENT_SOURCE_DIR}/../../../documentation/reference/cli/http-api.md
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/http_api_conformance.cmake"
)

add_test(NAME cli.install_is_ours_only
    COMMAND "${CMAKE_COMMAND}"
        -DBUILD_DIR=${CMAKE_BINARY_DIR}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/install-only
        -DMAKEFILE=${CMAKE_CURRENT_SOURCE_DIR}/../Makefile
        -DEXE_NAME=$<TARGET_FILE_NAME:apogee>
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/install_is_ours_only.cmake"
)

add_test(NAME cli.no_vendor_credentials
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/../source
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/no_vendor_credentials.cmake"
)

# One role-resolution chain, and only one. See the file for the bug class.
add_test(NAME cli.one_role_resolver
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/../source
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/one_role_resolver.cmake"
)

# One JSON Schema validator, and only one (59h): every door's structured
# output is checked by agentloop/structured. See the file.
add_test(NAME cli.one_validator
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/../source
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/one_validator.cmake"
)

# One key-resolution chain, and only one: the same bug class, for secrets.
add_test(NAME cli.one_key_resolver
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/../source
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/one_key_resolver.cmake"
)

# A printed command goes through the renderer, so it names the binary and the
# root that printed it (CLI-M49), and no name is joined into it by hand
# (CLI-M61). See the file. The planted twin runs it over a fixture folder
# holding each kind of join and passes only when the failure names every one,
# file and line, and none of the house voice beside them.
add_test(NAME cli.one_suggested_command
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/../source
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/one_suggested_command.cmake"
)
add_test(NAME cli.one_suggested_command_planted
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/one_suggested_command
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/one_suggested_command.cmake"
)
set_tests_properties(cli.one_suggested_command_planted PROPERTIES
    PASS_REGULAR_EXPRESSION
    "joined by hand, on 6 line[(]s[)]:[^@]*presentation/cli/planted[.]h:11: std::string chain = [^@]*presentation/cli/planted[.]h:12: std::string chosen = fresh [?] [^@]*presentation/cli/planted[.]h:13: std::cout << [^@]*presentation/cli/planted[.]h:14: std::string mode = \"chmod 700 '\" [+] path[^@]*presentation/cli/planted[.]h:15: std::string spliced = harness::printed_program[(][)] [+] [^@]*presentation/cli/planted[.]h:16: std::string bare = ")

# Provider probes run inside `check` and `providers scan` only, never on a
# startup path (28a). See the file.
add_test(NAME cli.no_provider_probes
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/../source
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/no_provider_probes.cmake"
)

# A finished run's notes are said on stderr in the house voice, never written
# on stdout (CLI-M58). See the file. The planted twin runs it over a fixture
# folder holding two violations and passes only when the failure names both,
# file and line -- the proof that it fails, and fails naming the site.
add_test(NAME cli.no_stdout_notes
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/../source
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/no_stdout_notes.cmake"
)
add_test(NAME cli.no_stdout_notes_planted
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/no_stdout_notes
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/no_stdout_notes.cmake"
)
set_tests_properties(cli.no_stdout_notes_planted PROPERTIES
    PASS_REGULAR_EXPRESSION
    "written on stdout, on 2 line[(]s[)]:[^@]*presentation/cli/planted[.]h:7: std::cout << \"[[]graph[]] x[^@]*presentation/cli/planted[.]h:8: std::cout << \"warning: x")

add_test(NAME cli.test_names
    COMMAND "${CMAKE_COMMAND}"
        -DTEST_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/test_names.cmake"
)

if(UNIX)
    # A dev-channel build of the executable, for the parity case below (M10):
    # main.cpp over the same apogee_core, stamped through the one function
    # `apogee` is (apogee_channel_executable) -- so it is what `make install
    # MODE=dev` builds, under the name it installs as. Built on demand by the
    # fixture, never by a plain build: what CI builds stays the release
    # executable alone, and a channel costs the suite one compile and a link.
    add_executable(apogee_channel_probe EXCLUDE_FROM_ALL "${PROJECT_SOURCE_DIR}/source/main.cpp")
    target_link_libraries(apogee_channel_probe PRIVATE apogee_core)
    apogee_set_target_options(apogee_channel_probe)
    apogee_channel_executable(apogee_channel_probe dev)
    set_target_properties(apogee_channel_probe PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/channel-probe")
    add_test(NAME cli.channel_probe_build
        COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --target apogee_channel_probe)
    set_tests_properties(cli.channel_probe_build PROPERTIES
        FIXTURES_SETUP channel_probe TIMEOUT 900)

    # The install-parity gate. See tests/scripts/sh/install_parity.sh for why an exception
    # here is where the next drift hides -- and, since M10, a channel install held to the
    # same tree under its own root.
    add_test(NAME cli.install_parity
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/install_parity.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/install-parity
            $<TARGET_FILE:apogee_channel_probe>
    )
    set_tests_properties(cli.install_parity PROPERTIES
        TIMEOUT 60 FIXTURES_REQUIRED channel_probe)

    # install.sh run end to end in a sandbox, and its installs uninstalled
    # (57l): stub curl, zsh and fish on a PATH of the test's own, so the
    # shells "on the machine" are the case's call. The Makefile's
    # install-completions runs under the same stubs; install.ps1 is read.
    add_test(NAME cli.install_script
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/install_script_check.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/install-script
    )
    set_tests_properties(cli.install_script PROPERTIES TIMEOUT 180)

    # CI's `version bump` check run (57m): the real lib/scripts/version-check.sh
    # in a throwaway repository with a bare origin of its own, a stand-in gh on
    # a PATH of the test's own -- the macOS app counted, a release lookup that
    # fails never read as "not released", the tag-on-origin path's 0/2/other.
    # Needs no binary.
    add_test(NAME cli.version_check
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/version_check.sh"
            ${CMAKE_CURRENT_BINARY_DIR}/version-check
    )
    set_tests_properties(cli.version_check PROPERTIES TIMEOUT 120)

    # The completion stubs in the real shells (bash always; zsh and fish when
    # present) against the real binary -- what a stub SENDS `__complete`, which
    # the protocol's own tests cannot see. See the script for the two zsh bugs
    # that hid nested verbs there.
    add_test(NAME cli.shell_completion
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/shell_completion_check.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/shell-completion
    )
    set_tests_properties(cli.shell_completion PROPERTIES TIMEOUT 240)

    add_test(NAME cli.machine_mode
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/machine_mode_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/machine-mode
    )
    set_tests_properties(cli.machine_mode PROPERTIES TIMEOUT 120)

    # auto_rag's two shell-only properties: `--rag ""` as the off switch (CMake's
    # execute_process cannot pass an EMPTY argument at all), and the key being
    # re-read at turn build rather than at startup.
    add_test(NAME cli.auto_rag
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/auto_rag_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/auto-rag
    )
    set_tests_properties(cli.auto_rag PROPERTIES TIMEOUT 60)

    # Suites (27d) on the real binary: add-suite through the one editor, a
    # chat whose utility resolves through the suite rung (the helper titles
    # it), /suite switching the bundle and off restoring the pointers, both
    # surviving resume.
    add_test(NAME cli.suites_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/suites_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/suites
    )
    set_tests_properties(cli.suites_lifecycle PROPERTIES TIMEOUT 120)

    # The task runner (27h) on the real binary, scripted mocks and no input:
    # goal -> plan -> an incomplete round -> the corrective round -> done,
    # with the ledger's transition sequence; status and list; an ask-level
    # tool denied and recorded with stdin held open (a prompt would hang);
    # the budget and the breaker each naming the unpassed checks; the lock
    # refusing a second run by name; a task killed mid-round resumed to done
    # with no turn said twice; cancel and halt across processes; and chats
    # delete refusing a live task's conversation. Since 27i the autonomy
    # policy too: a granted write run unprompted and recorded with its
    # target, a declared answer consumed and recorded (and without one, the
    # task failing naming the question), and a grant wider than the config
    # or the agent refused naming the rule, no task made. Since 27j the
    # surfaces: a run under --output-format stream-json whose task events --
    # task_started's history, then one per transition -- are the ledger's
    # transition sequence one for one, a driver's reconstruction from the
    # stream equal to `task status --output-format json`, and a halted task
    # resumed in machine mode opening with its whole history.
    add_test(NAME cli.task_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/task_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/task-e2e
    )
    set_tests_properties(cli.task_lifecycle PROPERTIES TIMEOUT 180)

    # Symphonies (27q) on the real binary, scripted members echoing their
    # briefs: the starters seeded byte for byte; play's stages in order with
    # each request exactly its rendered template, each stage said, the JSON
    # document, --suite and stdin, a schema stage held and a miss stopping the
    # walk named; create refusing a backend at parse with the file untouched,
    # edit through $EDITOR, delete the inverse; a hand-written backend refused
    # at load; completion for the verbs and the names.
    add_test(NAME cli.symphonies_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/symphonies_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/symphonies-e2e
            ${CMAKE_CURRENT_SOURCE_DIR}/../assets/symphonies
    )
    set_tests_properties(cli.symphonies_lifecycle PROPERTIES TIMEOUT 120)

    # Execute mode (27s) on the real binary, scripted members echoing their
    # briefs and no input after the command: the suite-first refusals naming
    # the way to a suite; bare input answered and saved byte for byte as
    # `chat --suite`; `/play` threading stage one into stage two, its output
    # the answer and one exchange of the saved conversation, a play that
    # cannot run kept out of it; `/symphonies`, `/suite off` refused; resumed
    # by `execute -c` and `chat --resume` with its plays intact, and
    # compacted; machine mode carrying a play in the events it already has,
    # an `error` for one that cannot run; completion.
    add_test(NAME cli.execute_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/execute_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/execute-e2e
    )
    set_tests_properties(cli.execute_lifecycle PROPERTIES TIMEOUT 120)

    # The provider prober's other half (28a): on the real binary, with fake
    # vendor CLIs on PATH that log being run, complete, chat and machine mode
    # run none of them and write no provider cache.
    add_test(NAME cli.no_provider_probes_at_startup
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/no_provider_probes_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/no-provider-probes
    )
    set_tests_properties(cli.no_provider_probes_at_startup PROPERTIES TIMEOUT 60)

    # Provider registration (28b) on the real binary with fake vendor CLIs:
    # a scan registers nothing; --register writes two entries through the
    # editor and is a no-op the second time; a taken name is skipped and
    # said; complete, machine mode and a piped chat never offer.
    add_test(NAME cli.providers_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/providers_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/providers-e2e
    )
    set_tests_properties(cli.providers_lifecycle PROPERTIES TIMEOUT 60)

    # Provider surfacing (28c) on the real binary with fake vendor CLIs: a
    # registered claude-cli with no binary warns in `check` with the use-time
    # remedy, never ok; scanned, the tier in words; `models list` STATE and
    # VERIFIED; one turn through a fake codex (the recorded fixture) dated in
    # VERIFIED, `check` and `models info`; check and models spend nothing.
    add_test(NAME cli.provider_surfacing
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/provider_surfacing_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/provider-surfacing
            ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/codex_cli/simple_text.jsonl
    )
    set_tests_properties(cli.provider_surfacing PROPERTIES TIMEOUT 60)

    add_test(NAME cli.complete_opens_no_listening_socket
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/no_listen_check.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/no-listen-home
            # The mlx backend's phase (27a): its real driver under stubs, the
            # whole process tree sampled -- and since 27c a served mlx turn,
            # serve's own pid the only listener, its driver never one.
            ${CMAKE_CURRENT_SOURCE_DIR}/data/backends/scripts
            ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/mlx/model
    )
    set_tests_properties(cli.complete_opens_no_listening_socket PROPERTIES TIMEOUT 60)

    # The mlx backend (27a) on the real binary with its real driver under stub
    # mlx packages: check, a byte-clean complete, a tool-using chat on one
    # driver, /exit, and a refusal naming its fix -- and since 27c a vision
    # model's picture read as it is through a stub mlx-vlm (and, without it,
    # the doctor's warning and the refusal), a text model's picture described
    # by the vision role, and a run promoted with --target mlx then asked.
    # Apple silicon only.
    add_test(NAME cli.mlx_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/mlx_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/mlx-e2e-home
            ${CMAKE_CURRENT_SOURCE_DIR}/data/backends/scripts
            ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/mlx/model
    )
    set_tests_properties(cli.mlx_lifecycle PROPERTIES TIMEOUT 120)

    # MLX model operations (27b) on the real binary: `models convert --mlx`
    # through the seeded driver under the stub mlx packages -- the set landed
    # by its hash, listed and checked, a REAL Ctrl-C mid-conversion leaving the
    # store as it was, and the set deleted whole -- and since 53m a stored
    # Kokoro converted through the stub mlx-audio, recorded `voice`. Apple
    # silicon only.
    add_test(NAME cli.mlx_models_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/mlx_models_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/mlx-models-e2e-home
            ${CMAKE_CURRENT_SOURCE_DIR}/data/backends/scripts
    )
    set_tests_properties(cli.mlx_models_lifecycle PROPERTIES TIMEOUT 120)

    # The other half of that boundary: serve DOES hold a port, fails closed on a
    # non-loopback bind, streams to a real client, mints sessions the terminal
    # can resume, serves the task reads as the CLI prints them while no task
    # control answers (27j), and stops on SIGTERM. Properties of the process,
    # not a class.
    add_test(NAME cli.serve_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/serve_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/serve-e2e-home
    )
    set_tests_properties(cli.serve_lifecycle PROPERTIES TIMEOUT 120)

    # `serve` over TLS and the harness plane (59a): the pin `devices pair`
    # offers is the only trust curl is given, a device pairs by proof and
    # reaches /v1/harness/device until it is revoked, the inference plane
    # answers the same over TLS and plain HTTP, -v's log holds no secret, and
    # chat and complete never need the registry or the identity -- absent or
    # unreadable. Needs curl and python3 (skips itself without them).
    add_test(NAME cli.serve_tls
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/serve_tls.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/serve-tls-home
    )
    set_tests_properties(cli.serve_tls PROPERTIES TIMEOUT 120)

    # `serve status` (62a) on the real binary, the admin-mode spike's probe as
    # its fixture: a home that never served left byte-identical, a running
    # serve's 0600 record and its live answer (pid, the start line's port, a
    # served session counted), two servers listed, SIGTERM removing the
    # record, kill -9 leaving it stale for check to warn of and --fix to
    # remove, the next serve sweeping one, a TLS serve asked with its pin,
    # chat and complete answering with config/servers absent and unreadable,
    # and no admin token in any output or -v log. Skips (77) without curl or
    # python3.
    add_test(NAME cli.serve_status
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/serve_status.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/serve-status-home
    )
    set_tests_properties(cli.serve_status PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

    # Who is connected and what each credential is doing (62e) on the real
    # binary, the admin-mode spike's probe (wall A3) as its fixture: a paired
    # device and app and an anonymous caller chatting under a loopback serve,
    # serve activity's rows, sessions, outcomes and estimated tokens and the
    # route's own document, NAME and an unknown name, a revoked app's row
    # kept, caller on every request-caused event and usage on
    # agent.run.completed, a planted prompt and every token in no output,
    # event or log, and no server running said in 62a's words with chat and
    # complete unchanged. Skips (77) without curl or python3.
    add_test(NAME cli.serve_activity
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/serve_activity.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/serve-activity-home
    )
    set_tests_properties(cli.serve_activity PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

    # The audit log (62f) on the real binary: seven config edits as the
    # local user, a loopback serve's two chats, two refused admin requests,
    # one admin read and two admin writes, each recorded once as it happened
    # (the read not at all), the verb's document the route's, the files 0600
    # in a 0700 directory, and no prompt, token or query string in them.
    # Skips (77) without curl or python3.
    add_test(NAME cli.audit_probe
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/audit_probe.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/audit-probe-home
    )
    set_tests_properties(cli.audit_probe PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

    # Reloading a running server (62b) on the real binary, the spike's probe
    # as its fixture: the four config changes each applied on the spot with
    # the stderr notice and no drift after, a hand edit in serve status's
    # drift applied by serve reload, a broken file refused (non-zero, 409)
    # with the old set answering, a default -m holds said as held, and on
    # POSIX SIGHUP reloading a serve whose stderr is a file and stopping one
    # on a pseudo-terminal. Skips (77) without curl or python3.
    # Administering is local, plus the devices you mark (62g), on the real
    # binary: the admin-mode spike's probe as its fixture. The admin token's
    # six writes answer from loopback as before; an unmarked device's config
    # write through the command door is 403 refused_remotely with config.json
    # untouched, a mark flips it to 200 and an unmark back at the next
    # request; an app's administering is refused; check says the remote
    # administering in force; the audit names the marks and decisions, no
    # token. Loopback only. Skips (77) without curl or python3.
    add_test(NAME cli.admin_local_only
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/admin_local_only.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/admin-local-only-home
    )
    set_tests_properties(cli.admin_local_only PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)

    add_test(NAME cli.serve_reload
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/serve_reload.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/serve-reload-home
    )
    set_tests_properties(cli.serve_reload PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

    # The background service (62d) on the real binary through a FAKE launchd
    # the script writes into its sandbox (APOGEE_LAUNCHCTL), with HOME a
    # directory of its own -- a guard refuses the real home or launchctl: a
    # root with no config or a refused bind refused with no launchctl call;
    # install's plist, the server it starts answering /health at 62a's
    # address; a hand-started serve on the root refused and a second listener
    # on the port failing "address already in use"; restart's new pid and its
    # warning of an environment-only key reaching no plist, document or log;
    # stop's clean exit and "stopped"; start; uninstall; each repeat exit 0.
    # Off macOS, every verb refuses. Skips (77) without curl or python3.
    add_test(NAME cli.serve_service
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/serve_service.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/serve-service-home
    )
    set_tests_properties(cli.serve_service PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

    # A paired app held to its scope (59f) on the real binary: `apps pair
    # --print-token` saying the scope and the token once, the app over
    # `serve --tls on --devices-only` listing and reaching its own backend
    # and refused the other by name and by ?rerank=, a scope widened and
    # narrowed seen at the next request, the command door holding it to its
    # families and its child to its backends, a revoke making the next
    # request 401, and no token in -v's log. Needs curl and python3.
    add_test(NAME cli.apps_scope
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/apps_scope.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/apps-scope-home
    )
    set_tests_properties(cli.apps_scope PROPERTIES TIMEOUT 120)

    # People on one server (63a) on the real binary: a member's device paired
    # with `devices pair --for` held over the wire to their access and refused
    # past it naming the `people access` line, a change seen at the next
    # request, sessions their person's (the owner's and a member's each 404
    # to the other), a Limited member's session never written, a row naming
    # an unknown person 401 and named by `check`, `people remove` making the
    # next request 401, and no token in -v's log. Needs curl and python3.
    add_test(NAME cli.people_access
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/people_access.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/people-access-home
    )
    set_tests_properties(cli.people_access PROPERTIES TIMEOUT 120)

    # What each person may use (63c) on the real binary: a metered backend
    # refused as plain access and a cloud grant without a limit, the grant
    # said in plain words, a member's calls on a metered mock answered until
    # the day's tokens pass the limit and then 429 allowance_exhausted with
    # Retry-After, the free mock still his and the owner never refused, and
    # `usage --output-format json`, GET /v1/admin/usage and his own
    # GET /v1/harness/usage saying the same. Needs curl and python3.
    add_test(NAME cli.allowance_limits
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/allowance_limits.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/allowance-limits-home
    )
    set_tests_properties(cli.allowance_limits PROPERTIES TIMEOUT 120)

    # Sessions carry their person (63b) on the real binary: a member's served
    # chat written to people/<id>/sessions at 0600 under a 0700 root and never
    # the owner's folder, another member and the owner's device 404 on it,
    # `chats list --person` showing it as metadata with no word of it, a
    # Limited member's chat leaving no file, the owner's device ending it
    # (204), and serve's log never carrying it. Needs curl and python3.
    add_test(NAME cli.personal_sessions
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/personal_sessions.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/personal-sessions-home
    )
    set_tests_properties(cli.personal_sessions PROPERTIES TIMEOUT 120)

    # What may I use (59g) on the real binary: __capabilities listing both
    # mock backends and the ingested collections on stdout alone, an app
    # scoped to mock and resumes reading exactly those on
    # GET /v1/harness/capabilities under serve --tls on and mock alone on
    # /v1/models, 401 unpaired and after a revoke, a narrowing seen at the
    # next read, both renderings validated against $defs/capability_document
    # (with jsonschema), and no child of serve started by the reads. Needs
    # curl and python3.
    add_test(NAME cli.capabilities_discovery
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/capabilities.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/capabilities-home
    )
    set_tests_properties(cli.capabilities_discovery PROPERTIES TIMEOUT 120)

    # The command door (59d) on the real binary: a paired device's reads byte
    # for byte the local commands' over one home, a refusal's exit and stderr,
    # an edit's config byte-identical, the ground under the server refused with
    # the data directory untouched, a video generate job over the seeded driver
    # (its event types the local stream's, seq, net_exit, a reconnect after a
    # cursor, a cancel ending on 130), a train rollback job's relayed JSON
    # document (65d), no socket in a door child's tree, 401
    # unpaired on every door path, no token in the log. Skips (77) without
    # python3.
    add_test(NAME cli.command_door_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/command_door_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/command-door
            ${CMAKE_CURRENT_SOURCE_DIR}/business/video/scripts
    )
    set_tests_properties(cli.command_door_lifecycle PROPERTIES TIMEOUT 240 SKIP_RETURN_CODE 77)

    # The MCP client on the real binary: a scaffolded server created, tested
    # through the production client, connected by a tool-using run, a dying
    # one skipped with its stderr tail, and the in-binary server as one more
    # server -- since 54a `mcp serve` beside its `__mcp-tools` alias, an
    # external client (`mcp_serve_client.py`) holding both spellings to one
    # tool list and each status read to its command's JSON byte for byte.
    # Needs python3 for the scaffold (skips itself without one).
    add_test(NAME cli.mcp_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/mcp_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/mcp-e2e-home
    )
    set_tests_properties(cli.mcp_lifecycle PROPERTIES TIMEOUT 120)

    # The code-execution server (47b) on the real binary: seeded byte for byte,
    # its registration line said by the doctor, registered by hand, and a
    # model's call through the gate -- refused unasked, run under --allow with
    # its file returned as a path, refused by plan and dont-ask, never passed
    # by accept-edits -- the session directory gone after. Skips (77) without
    # python3.
    add_test(NAME cli.code_exec_server
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/code_exec_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/code-exec-e2e-home
            ${CMAKE_CURRENT_SOURCE_DIR}/../assets
    )
    set_tests_properties(cli.code_exec_server PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

    # `review mr` (48c) on the real binary: a fake gh first on PATH answering
    # from the planted fixtures, a scripted mock reviewer -- --dry-run posting
    # nothing, a piped run refused posting and naming --yes, --yes posting one
    # review with the finding and the head marker. Skips (77) without python3.
    add_test(NAME cli.review_mr
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/review_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/review-e2e
            ${CMAKE_CURRENT_SOURCE_DIR}/fixtures
    )
    set_tests_properties(cli.review_mr PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

    # `video generate` (49c) on the real binary over a fake runtime -- the
    # seeded driver under stub torch and diffusers behind the venv's shim, a
    # fake ffmpeg -- and a pipeline built in the store: the pointer, the
    # document on stdout alone, the sidecar, a given seed kept, the caps and
    # an existing output refused, a failure and a real Ctrl-C leaving
    # nothing, no listener in the tree while the driver runs, a library's
    # print on neither stream, the loop (49d: a draft, its final over the
    # same seed, a continuation, a clip with no record refused), `voice
    # say` (50a: one WAV, its sentences timed, no listener while the speech
    # driver runs, Ctrl-C), and a missing runtime refused on a pipe; and
    # since 53l, on Apple silicon, the same generation on MLX -- the seeded
    # MLX driver over the stub mlx-video, its record's engine, an engine the
    # model does not run on refused, --from replaying MLX, no socket in the
    # MLX driver's tree, Ctrl-C, mlx-video missing refused; and since 53m
    # `voice say` on MLX -- the seeded MLX speech driver over the stub
    # mlx-audio, its record's engine, its timings the WAV's, an engine the
    # model does not speak on refused, no socket in its tree, Ctrl-C, a
    # composition narrated on MLX, mlx-audio missing refused.
    # Skips (77) without python3.
    add_test(NAME cli.video_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/video_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/video-e2e
            ${CMAKE_CURRENT_SOURCE_DIR}/business/video/scripts
            ${CMAKE_CURRENT_SOURCE_DIR}/data/backends/scripts
    )
    set_tests_properties(cli.video_lifecycle PROPERTIES TIMEOUT 240 SKIP_RETURN_CODE 77)

    # `analyze` on the real binary: the bundled agents on the mock backend
    # against a fixture repository -- a ref reviewed without being checked out,
    # the refs decided by flags, the report rendered and saved, the validator's
    # retry and its honest flag, a vendor CLI refused, and chat's --branch.
    add_test(NAME cli.analyze_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/analyze_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/analyze-e2e
    )
    set_tests_properties(cli.analyze_lifecycle PROPERTIES TIMEOUT 120)

    # The knowledge layer on the real binary: capture on the scripted mock,
    # --dry-run's zero footprint, overrides, a supersede, the raw archive
    # present and the index text free of the attribution, the doctor's rows,
    # a vendor CLI refused, and chat's /capture through the same core; and,
    # first, a fresh home's empty knowledge list and cycle history answered
    # as documents that create nothing (65a).
    add_test(NAME cli.knowledge_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/knowledge_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/knowledge-e2e
    )
    set_tests_properties(cli.knowledge_lifecycle PROPERTIES TIMEOUT 120)

    # The knowledge graph on the real binary: a build over an ingested
    # collection on the scripted mock as extractor, --dry-run's zero
    # footprint, the enable write through the one editor, a --rag turn whose
    # status line counts the graph entities while the answer carries the
    # entity of a chunk the query never matched, a captured record as a
    # decision node, `knowledge query --graph`, and delete.
    add_test(NAME cli.graph_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/graph_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/graph-e2e
    )
    set_tests_properties(cli.graph_lifecycle PROPERTIES TIMEOUT 120)

    # The code graph on the real binary (27k): the model-free pass on a
    # sandbox with zero backends, no key and the network pointed at a closed
    # port -- build over a source tree (a skipped file named, a vendored one
    # left out), stats' origin split, show across files to the line, an edit
    # re-parsed alone and converging on a fresh build, communities clustered
    # with the summaries absent, dedupe's per-layer report -- then expansion
    # over code beside a collection on a scripted mock; and since 27n a chat
    # attaching the tree, its index holding the direct build's graph row for
    # row, gone with `chats delete`.
    add_test(NAME cli.code_graph_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/code_graph_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/code-graph-e2e
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    )
    set_tests_properties(cli.code_graph_lifecycle PROPERTIES TIMEOUT 120)

    # Graph navigation on the real binary (27l), with zero backends: path,
    # explain, neighbors and query over a code graph built with no model; an
    # external MCP client over stdio listing the four graph tools from
    # `__mcp-tools`, read-only, each answering with the CLI's own JSON byte
    # for byte; a tool-using turn on a pipe calling graph_path ungated; and
    # the graph's rows unchanged by all of it. Needs python3 (skips without).
    add_test(NAME cli.graph_navigation_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/graph_navigation_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/graph-navigation-e2e
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/mcp_graph_client.py"
    )
    set_tests_properties(cli.graph_navigation_lifecycle PROPERTIES TIMEOUT 120)

    # Graph artifacts on the real binary (27m), with zero backends: the
    # report printed and the same bytes at --out, its one JSON document; the
    # HTML page under its default name in the working directory with its data
    # block, its cap note and no external reference -- its own script driven
    # through layout, click-to-explain, search and the legend where node is
    # installed; GraphML read back by Python's stdlib parser and by networkx
    # where installed; a Mermaid call flow every line of which the grammar
    # reads; and a canary in the source's comments and the private layout rows
    # in no artifact, the data directory unchanged. python3 and node optional.
    add_test(NAME cli.graph_artifacts_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/graph_artifacts_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/graph-artifacts-e2e
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/js/graph_html_check.js"
    )
    set_tests_properties(cli.graph_artifacts_lifecycle PROPERTIES TIMEOUT 120)

    # The datasets floor on the real binary: the seeded kits, create, synth
    # through the scripted mock, the Python boundary (the refusal on a pipe,
    # `train setup` against the host's python3, `prepare` through the seeded
    # script under the environment's interpreter), list, info, delete. Skips
    # (77) where the host has no python3.
    add_test(NAME cli.datasets_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/datasets_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/datasets-e2e
    )
    set_tests_properties(cli.datasets_lifecycle PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)

    # The run on the real binary with the mock trainer -- no Python at all:
    # a template dataset, `train run` writing a manifest with the status
    # line seen, a GGUF and a backend name refused, `train eval --suite`
    # with substring items passing against the mock's echo, `promote --as`
    # registering the entry byte-exactly and writing v1.gguf, a second
    # promote to v2 and `rollback` to v1 deleting nothing, retention,
    # `versions`, `status`, `check` green throughout, and no training route
    # on the served admin plane beyond the reads.
    add_test(NAME cli.train_lifecycle
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/sh/train_e2e.sh"
            $<TARGET_FILE:apogee>
            ${CMAKE_CURRENT_BINARY_DIR}/train-e2e
    )
    set_tests_properties(cli.train_lifecycle PROPERTIES TIMEOUT 180)
endif()

# Startup output discipline, under a real pseudo-terminal.
#
# A pipe-based test proves nothing here: `apogee` asks whether stdout is a
# terminal before rendering anything, so piping exercises the branch that
# deliberately emits nothing. The PTY is the only way to see what the user sees.
# POSIX only -- `pty` has no Windows equivalent (a recorded per-item skip).
if(UNIX)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME cli.startup_speaks_on_one_line
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/pty_startup_check.py"
                $<TARGET_FILE:apogee>
        )
        set_tests_properties(cli.startup_speaks_on_one_line PROPERTIES TIMEOUT 60)

        # Typeahead and crash-safety. The first needs a real terminal (tcflush
        # applies to a terminal input queue, and on a pipe the buffered bytes
        # ARE the input); the second needs a real SIGKILL. Neither reproduces
        # in a unit test.
        # A noisy, dying MCP server under a PTY: its stderr never paints the
        # terminal, the failure carries its tail, and startup does not wait
        # out the connect timeout. Since 47b also a noisy run through the
        # code-execution server: none of the code's output reaches the screen.
        add_test(NAME cli.mcp_server_stderr_stays_off_the_terminal
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/pty_mcp_check.py"
                $<TARGET_FILE:apogee>
        )
        set_tests_properties(cli.mcp_server_stderr_stays_off_the_terminal PROPERTIES TIMEOUT 120)

        # ffmpeg under a PTY (26e): audio and video are decoded by a child
        # whose banner, mapping and progress never reach the terminal.
        add_test(NAME cli.ffmpeg_stays_off_the_terminal
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/pty_ffmpeg_check.py"
                $<TARGET_FILE:apogee>
        )
        set_tests_properties(cli.ffmpeg_stays_off_the_terminal PROPERTIES TIMEOUT 120)

        # The busy line (M1): a slow sweep -- held by a named pipe, never a
        # seam in the product -- speaks on one repainted stderr line that is
        # gone before the results, and stdout stays the answer on a pipe.
        add_test(NAME cli.busy_line
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/pty_busy_check.py"
                $<TARGET_FILE:apogee>
        )
        set_tests_properties(cli.busy_line PROPERTIES TIMEOUT 120)

        # The unit suite from a terminal (2026-10-07): the files that drive the
        # command tree in-process, with all three standard streams on a PTY,
        # finish and pass exactly as on ctest's pipe -- no test waits on the
        # keyboard, none is painted into.
        add_test(NAME cli.unit_suite_under_a_tty
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/pty_unit_suite_check.py"
                $<TARGET_FILE:apogee_tests>
        )
        set_tests_properties(cli.unit_suite_under_a_tty PROPERTIES TIMEOUT 300)

        # The full-screen shell (32b) on a real terminal: entered and left on the
        # alternate screen, the terminal's modes exactly as they were after a
        # quit, Ctrl-C, SIGINT, SIGTERM and a planted crash's SIGABRT; views
        # switched by Tab and F1; a pipe and TERM=dumb given the help instead.
        add_test(NAME cli.tui_shell
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/pty_tui_check.py"
                $<TARGET_FILE:apogee>
        )
        set_tests_properties(cli.tui_shell PROPERTIES TIMEOUT 180)

        # Every classified door reached on a fresh install (44d, ADR 0012): the
        # parity table's view rows, read from the source the binary is built
        # from, each walked to through the Go-to menu on a real terminal over
        # a data directory `check --fix` seeded and nothing else.
        add_test(NAME cli.tui_doors
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/pty_door_check.py"
                $<TARGET_FILE:apogee>
                "${PROJECT_SOURCE_DIR}/source/presentation/cli/tui_parity.cpp"
        )
        set_tests_properties(cli.tui_doors PROPERTIES TIMEOUT 300)

        add_test(NAME cli.chat_typeahead_and_crash_safety
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/pty_chat_check.py"
                $<TARGET_FILE:apogee>
        )
        set_tests_properties(cli.chat_typeahead_and_crash_safety PROPERTIES TIMEOUT 180)

        # Line editing. replxx engages only when stdin AND stdout are both
        # terminals, so none of this reproduces on a pipe -- which is the point:
        # before it was wired, an arrow key arrived in the message as a literal
        # escape sequence. Since item 24 it also holds the suggestion rows to
        # the screen: drawn, taken by Tab, never at the last column, never left
        # behind -- and a pipe given none of it. Since 27p, Tab after
        # `/attach <path> ` takes `--graph=` and then its value.
        # The first-launch registration offer (28b): only a terminal can
        # answer it, so only a PTY can show it -- asked once, a no leaving the
        # config byte-identical and never asked again, a yes registering.
        add_test(NAME cli.provider_offer
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/pty_provider_offer_check.py"
                $<TARGET_FILE:apogee>
        )
        set_tests_properties(cli.provider_offer PROPERTIES TIMEOUT 120)

        add_test(NAME cli.chat_line_editing
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/pty_lineedit_check.py"
                $<TARGET_FILE:apogee>
        )
        set_tests_properties(cli.chat_line_editing PROPERTIES TIMEOUT 120)

        # The reference driver: machine mode's worked example AND its
        # test-lock. It reconstructs the conversation from the JSONL and
        # checks it against what the terminal renderer printed, so the two
        # surfaces cannot drift apart unnoticed.
        add_test(NAME cli.reference_driver
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/reference_driver.py"
                --transport stdio
                $<TARGET_FILE:apogee>
                ${CMAKE_CURRENT_BINARY_DIR}/reference-driver-home
        )
        set_tests_properties(cli.reference_driver PROPERTIES TIMEOUT 120)

        # One protocol, two transports (59b): the same scenario driven over
        # stdio and over a paired device's WebSocket to `serve`, the same
        # events in the same order, `seq` and the network's own lines aside.
        add_test(NAME cli.reference_driver_network
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/reference_driver.py"
                --transport network
                $<TARGET_FILE:apogee>
                ${CMAKE_CURRENT_BINARY_DIR}/reference-driver-network-home
        )
        set_tests_properties(cli.reference_driver_network PROPERTIES TIMEOUT 120)

        # The machine mode over the network (59b) on the real binary: serve
        # --port 0, paired test devices, a stdlib WebSocket client -- a turn,
        # a drop mid-turn and the cursor's replay, permission cards answered
        # yes and no as over stdio, an unattended question listed and answered
        # later, two devices, the unpaired 401, a revoke while attached, the
        # tokens in nothing said, and wss:// under --tls on.
        add_test(NAME cli.machine_network
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/machine_network_check.py"
                $<TARGET_FILE:apogee>
                ${CMAKE_CURRENT_BINARY_DIR}/machine-network-home
        )
        set_tests_properties(cli.machine_network PROPERTIES TIMEOUT 180)

        # Consent goes to the session's person (63d) on the real binary: a
        # member's card offers always for her, her always lands in her own
        # grants (0600) and never the shared config, her next call is
        # answered by it, the owner's listing names no target, and the owner
        # reads and clears her grants at the prompt, each audited.
        add_test(NAME cli.consent_per_person
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/consent_per_person_check.py"
                $<TARGET_FILE:apogee>
                ${CMAKE_CURRENT_BINARY_DIR}/consent-per-person-home
        )
        set_tests_properties(cli.consent_per_person PROPERTIES TIMEOUT 120)

        # Device tools (60b) on the real binary: two homes, serve --port 0, a
        # paired device whose bridge carries `__device-tools --grant` over a
        # stdlib WebSocket -- the device's file read, its folder written and
        # the server's untouched, the device's own person asked and `always`
        # in its config alone, the device killed mid-call failing the call
        # with its outcome unknown and the session alive, a stdio driver
        # playing the device, and no token or key in anything said.
        add_test(NAME cli.device_tools
            COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/device_tools_check.py"
                $<TARGET_FILE:apogee>
                ${CMAKE_CURRENT_BINARY_DIR}/device-tools-home
        )
        set_tests_properties(cli.device_tools PROPERTIES TIMEOUT 180)

        # An app's own tools (60c) on the real binary, never run on Apogee's
        # side: a stdio driver declaring and answering `search_postings`, its
        # cancel sending tool_cancel; the OpenAI door under serve --port 0
        # handing a call back (streamed and not, then continued) with a
        # planted marker untouched; a paired app over 59b killed mid-call,
        # the outcome said unknown and the next turn alive; a task the app
        # started calling its tool, then going on with the server's once the
        # app is gone; and the app's token in nothing anyone saw.
        add_test(NAME cli.client_tools
            COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/client_tools_check.py"
                $<TARGET_FILE:apogee>
                ${CMAKE_CURRENT_BINARY_DIR}/client-tools-home
        )
        set_tests_properties(cli.client_tools PROPERTIES TIMEOUT 180)

        # The app builders' guide (60d), reference/cli/apps.md, run against
        # the real binary: every example it marks runs in a throwaway home on
        # the mock backend -- the local ones with no device registry or TLS
        # identity, then with both unreadable; the remote ones against serve
        # on loopback --port 0 with an app paired in the sandbox -- and its
        # output is held to the expected block beside it. The Swift example
        # is held to its file byte for byte; a token-shaped string in the
        # guide, a chapter with no example, or serve outliving it fails.
        add_test(NAME cli.apps_guide_conformance
            COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/apps_guide_conformance.py"
                $<TARGET_FILE:apogee>
                ${CMAKE_CURRENT_BINARY_DIR}/apps-guide-home
                ${CMAKE_CURRENT_SOURCE_DIR}/../../../documentation/reference/cli/apps.md
        )
        set_tests_properties(cli.apps_guide_conformance PROPERTIES TIMEOUT 180)

        # `apogee acp` (56a) driven as an ACP host drives it -- Xcode's Add an
        # Agent -- over pipes: the protocol, a session in a project folder,
        # prompts, cancel, every permission answer, repeated call ids, a mode
        # chosen mid-sheet, switching, bad input, a dying child, notices, and
        # the protocol's own examples replayed.
        add_test(NAME cli.acp_conformance
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/acp_host_check.py"
                $<TARGET_FILE:apogee>
                ${CMAKE_CURRENT_BINARY_DIR}/acp-conformance-home
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/acp"
        )
        set_tests_properties(cli.acp_conformance PROPERTIES TIMEOUT 300)

        # The protocol document, pinned to the code that implements it. A GUI
        # author trusts that document and debugs Apogee for faults that are
        # actually in the prose, so it is not allowed to drift.
        add_test(NAME cli.machine_schema_conformance
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/schema_conformance.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/../source/presentation/machine/json_reporter.cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../../documentation/reference/cli/machine-mode.md"
                # The schema this build prints (28g), held to both.
                $<TARGET_FILE:apogee>
        )
        set_tests_properties(cli.machine_schema_conformance PROPERTIES TIMEOUT 60)

        # lib/scripts/required-checks.py against a fake GitHub (57m): --verify
        # failing on a missing, disabled, bypassable, not-up-to-date or
        # mismatched "Stable: CI must pass" ruleset and passing on a match, and
        # the dry run's and --apply's 2026-10-03 cases, over documents recorded
        # from the real repository. Reads and writes nothing outside its own
        # directory; needs no binary.
        add_test(NAME cli.required_checks
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/py/required_checks_check.py"
                ${CMAKE_CURRENT_BINARY_DIR}/required-checks
        )
        set_tests_properties(cli.required_checks PROPERTIES TIMEOUT 120)
    endif()
endif()

# `apogee config` end to end against the real binary, under a throwaway
# APOGEE_HOME. Driven by cmake -P so it runs on every target, Windows included.
add_test(NAME cli.config_lifecycle
    COMMAND "${CMAKE_COMMAND}"
        -DAPOGEE_BIN=$<TARGET_FILE:apogee>
        -DAPOGEE_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/config-e2e-home
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake/config_e2e.cmake"
)

# The update notifier is off for every case here (64a): each script, the PTY
# checks among them, runs the release-channel `apogee` -- at a pseudo-terminal
# too -- and the notifier is the one automatic network read Apogee makes.
# Beside the scripts' scratch homes and the suite's own guard
# (support/hermetic_home.cpp), the variable rides in every case's
# environment, so no test can look a release up whatever it starts.
get_property(apogee_registered_tests DIRECTORY PROPERTY TESTS)
if(apogee_registered_tests)
    set_property(TEST ${apogee_registered_tests} APPEND PROPERTY ENVIRONMENT
                 "APOGEE_NO_UPDATE_CHECK=1")
endif()
