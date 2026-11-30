# The Presentation layer (ADR 0001): how Apogee is shown and driven -- the
# command line, the views, machine mode, the HTTP server.
#
# One static library per module -- apogee_presentation_<module> -- linked to
# exactly the modules cmake/modules.cmake declares for it (apogee_add_module,
# source/CMakeLists.txt). This file says what each module compiles and which
# third-party code it reaches; which modules it reaches lives in the map.

apogee_add_module(markdown
    markdown/types.h
    markdown/inline.h
    markdown/inline.cpp
    markdown/layout.h
    markdown/layout.cpp
    markdown/stream_renderer.h
    markdown/stream_renderer.cpp
)

apogee_add_module(render
    render/json_report.h
    render/json_report.cpp
    render/graph_report.h
    render/graph_report.cpp
)
target_link_libraries(apogee_presentation_render PUBLIC nlohmann_json::nlohmann_json)

apogee_add_module(views
    views/ask_prompt.h
    views/ask_prompt.cpp
    views/terminal.h
    views/terminal.cpp
    views/status_line.h
    views/status_line.cpp
    views/download_progress.h
    views/download_progress.cpp
    views/thinking_view.h
    views/thinking_view.cpp
    views/answer_view.h
    views/answer_view.cpp
    views/cli_reporter.h
    views/cli_reporter.cpp
    views/input_gate.h
    views/input_gate.cpp
    views/line_reader.h
    views/line_reader.cpp
)
target_link_libraries(apogee_presentation_views PRIVATE replxx::replxx)

apogee_add_module(machine
    machine/json_reporter.h
    machine/json_reporter.cpp
    machine/driver_input.h
    machine/driver_input.cpp
    machine/protocol.h
    machine/protocol.cpp
)
target_link_libraries(apogee_presentation_machine PUBLIC nlohmann_json::nlohmann_json)

# `apogee acp` (56a): the Agent Client Protocol on stdio, each session a
# captured child of the binary's own execute in machine mode.
apogee_add_module(acp
    acp/jsonrpc.h
    acp/jsonrpc.cpp
    acp/translate.h
    acp/translate.cpp
    acp/session.h
    acp/session.cpp
    acp/server.h
    acp/server.cpp
    acp/host_servers.h
    acp/host_servers.cpp
)
target_link_libraries(apogee_presentation_acp PUBLIC nlohmann_json::nlohmann_json)

apogee_add_module(operations
    operations/backend_fields.h
    operations/backend_fields.cpp
    operations/backend_names.h
    operations/backend_names.cpp
    operations/collections.h
    operations/credential_views.h
    operations/credential_views.cpp
    operations/collections.cpp
    operations/dataset_core.h
    operations/dataset_core.cpp
    operations/graph_dedupe_pass.h
    operations/graph_dedupe_pass.cpp
    operations/graph_members.h
    operations/graph_members.cpp
    operations/graph_notes.h
    operations/graph_notes.cpp
    operations/graph_sources.h
    operations/graph_sources.cpp
    operations/knowledge_core.h
    operations/knowledge_core.cpp
    operations/acp_registration.h
    operations/acp_registration.cpp
    operations/code_exec_server.h
    operations/code_exec_server.cpp
    operations/mcp_presets.h
    operations/mcp_presets.cpp
    operations/read_views.h
    operations/renames.h
    operations/renames.cpp
    operations/read_views.cpp
    operations/retrieval.h
    operations/retrieval.cpp
    operations/run_settings.h
    operations/run_settings.cpp
    operations/store_references.h
    operations/store_references.cpp
    operations/suites.h
    operations/suites.cpp
    operations/system_view.h
    operations/system_view.cpp
    operations/training_reads.h
    operations/training_reads.cpp
)
target_link_libraries(apogee_presentation_operations PUBLIC nlohmann_json::nlohmann_json)

apogee_add_module(httpserver
    httpserver/httpserver.h
    httpserver/http_types.h
    httpserver/http_types.cpp
    httpserver/sse_writer.h
    httpserver/sse_writer.cpp
    httpserver/sse_reporter.h
    httpserver/sse_reporter.cpp
    httpserver/session.h
    httpserver/session.cpp
    httpserver/handler.h
    httpserver/handler.cpp
    httpserver/mux.h
    httpserver/mux.cpp
    httpserver/shutdown.h
    httpserver/shutdown.cpp
    httpserver/admin_auth.h
    httpserver/admin_auth.cpp
    httpserver/jobs.h
    httpserver/jobs.cpp
    httpserver/admin_events.h
    httpserver/admin_events.cpp
    httpserver/admin_config.h
    httpserver/admin_config.cpp
    httpserver/admin_agents.h
    httpserver/admin_agents.cpp
    httpserver/admin_symphonies.h
    httpserver/admin_symphonies.cpp
    httpserver/admin_knowledge.h
    httpserver/admin_knowledge.cpp
    httpserver/admin_graph.h
    httpserver/admin_graph.cpp
    httpserver/admin_graph_navigate.h
    httpserver/admin_graph_navigate.cpp
    httpserver/admin_graphs.h
    httpserver/admin_graphs.cpp
    httpserver/admin_suites.h
    httpserver/admin_suites.cpp
    httpserver/admin_datasets.h
    httpserver/admin_datasets.cpp
    httpserver/admin_training.h
    httpserver/admin_training.cpp
    httpserver/admin_tasks.h
    httpserver/admin_tasks.cpp
    httpserver/admin.h
    httpserver/admin.cpp
    httpserver/admin_auth_routes.h
    httpserver/admin_auth_routes.cpp
    httpserver/admin_devices.h
    httpserver/admin_devices.cpp
    httpserver/device_auth.h
    httpserver/device_auth.cpp
    httpserver/machine_link.h
    httpserver/machine_link.cpp
    httpserver/scope_file.h
    httpserver/scope_file.cpp
    httpserver/command_door.h
    httpserver/command_door.cpp
    httpserver/served_tasks.h
    httpserver/served_tasks.cpp
    httpserver/machine_sessions.h
    httpserver/machine_sessions.cpp
    httpserver/model_channel.h
    httpserver/model_channel.cpp

    # The ONE translation unit that may reference listen()/accept(). The
    # no-listen symbol check allow-lists exactly this object and requires it to
    # be the only one -- see tests/scripts/cmake/no_listen_symbols.cmake.
    httpserver/serve.h
    httpserver/serve.cpp
)
target_link_libraries(apogee_presentation_httpserver PUBLIC nlohmann_json::nlohmann_json
                      PRIVATE httplib::httplib MbedTLS::mbedtls MbedTLS::mbedx509
                              MbedTLS::mbedcrypto)
# httplib's TLS server over mbedTLS (59a), in serve.cpp, the one file that
# includes it. The platform trust-store integrations are httplib's CLIENT's
# (verifying a server against the OS roots) and stay off, so the macOS
# Security framework and Windows' crypt32 are never linked: a server
# presents its own identity and verifies no peer.
target_compile_definitions(apogee_presentation_httpserver PRIVATE
    CPPHTTPLIB_MBEDTLS_SUPPORT
    CPPHTTPLIB_DISABLE_MACOSX_AUTOMATIC_ROOT_CERTIFICATES
    CPPHTTPLIB_DISABLE_WINDOWS_AUTOMATIC_ROOT_CERTIFICATES_UPDATE)

# The full-screen shell (32b): the only module that links FTXUI -- PRIVATE,
# its headers naming none of FTXUI's types -- and the link policy holds it so.
apogee_add_module(tui
    tui/theme.h
    tui/theme.cpp
    tui/view.h
    tui/view.cpp
    tui/view_body.h
    tui/shell.h
    tui/shell.cpp
    tui/shell_state.h
    tui/pump.h
    tui/pump.cpp
    tui/paint.h
    tui/paint.cpp
    tui/styled_text.h
    tui/styled_text.cpp
    tui/session_view.h
    tui/session_view.cpp
    tui/menu_item.h
    tui/completion_menu.h
    tui/completion_menu.cpp
    tui/list_view.h
    tui/list_view.cpp
    tui/progress.h
    tui/progress.cpp
    tui/runner_view.h
    tui/runner_view_state.h
    tui/runner_view.cpp
    tui/monitor_bar.h
    tui/monitor_bar.cpp
)
target_link_libraries(apogee_presentation_tui PRIVATE ftxui::component)

apogee_add_module(cli
    cli/command.h
    cli/model_chain.h
    cli/model_chain.cpp
    cli/job_stream.h
    cli/job_stream.cpp
    cli/notes.h
    cli/notes.cpp
    cli/models_pull.h
    cli/models_pull.cpp
    cli/models_migrate.h
    cli/models_migrate.cpp
    cli/embed.h
    cli/embed.cpp
    cli/models.h
    cli/models.cpp
    cli/registry.h
    cli/registry.cpp
    cli/root.h
    cli/root.cpp
    cli/version_command.h
    cli/version_command.cpp
    cli/config_cmd.h
    cli/config_cmd.cpp
    cli/config_suites.h
    cli/config_suites.cpp
    cli/suite_residency.h
    cli/suite_residency.cpp
    cli/check.h
    cli/complete_protocol.h
    cli/complete_protocol.cpp
    cli/complete_sources.cpp
    cli/uninstall.h
    cli/uninstall.cpp
    cli/update_cmd.h
    cli/update_cmd.cpp
    cli/update_notice.h
    cli/update_notice.cpp
    cli/reset.h
    cli/reset.cpp
    cli/check.cpp
    cli/complete.h
    cli/complete.cpp
    cli/helpers.h
    cli/helpers.cpp
    cli/tool_vectors.h
    cli/tool_vectors.cpp
    cli/interrupt.h
    cli/interrupt.cpp
    cli/serve_cmd.h
    cli/serve_cmd.cpp
    cli/mcp_cmd.h
    cli/mcp_cmd.cpp
    cli/mcp_serve.h
    cli/mcp_serve.cpp
    cli/acp_cmd.h
    cli/acp_cmd.cpp
    cli/permissions.h
    cli/permissions.cpp
    cli/auth_cmd.h
    cli/auth_cmd.cpp
    cli/machine_schema_cmd.h
    cli/machine_schema_cmd.cpp
    cli/quantize_child_cmd.h
    cli/quantize_child_cmd.cpp
    cli/provider_offer.h
    cli/provider_offer.cpp
    cli/providers_cmd.h
    cli/providers_cmd.cpp
    cli/analyze.h
    cli/analyze.cpp
    cli/agents_cmd.h
    cli/agents_cmd.cpp
    cli/review_cmd.h
    cli/review_cmd.cpp
    cli/review_mr.h
    cli/review_mr.cpp
    cli/symphonies_cmd.h
    cli/symphonies_cmd.cpp
    cli/system_cmd.h
    cli/system_cmd.cpp
    cli/tui_cmd.h
    cli/tui_cmd.cpp
    cli/session_output.h
    cli/session_output.cpp
    cli/tui_session.h
    cli/line_tokens.h
    cli/line_tokens.cpp
    cli/tui_agents.h
    cli/tui_agents.cpp
    cli/tui_child.h
    cli/tui_child.cpp
    cli/tui_common.h
    cli/tui_common.cpp
    cli/tui_doctor.h
    cli/tui_doctor.cpp
    cli/tui_knowledge.h
    cli/tui_knowledge.cpp
    cli/remote_parity.h
    cli/remote_parity.cpp
    cli/tui_parity.h
    cli/tui_parity.cpp
    cli/tui_runner.h
    cli/tui_runner.cpp
    cli/tui_session.cpp
    cli/tui_symphonies.h
    cli/tui_symphonies.cpp
    cli/tui_task.h
    cli/tui_task.cpp
    cli/tui_training.h
    cli/tui_training.cpp
    cli/tui_workbench.h
    cli/tui_workbench.cpp
    cli/graph.h
    cli/graph.cpp
    cli/graph_navigate.h
    cli/graph_navigate.cpp
    cli/graph_artifacts.h
    cli/graph_artifacts.cpp
    cli/datasets.h
    cli/datasets.cpp
    cli/devices_cmd.h
    cli/devices_cmd.cpp
    cli/apps_cmd.h
    cli/apps_cmd.cpp
    cli/app_view.h
    cli/app_view.cpp
    cli/train.h
    cli/train.cpp
    cli/train_stream.h
    cli/train_stream.cpp
    cli/video_runtime.h
    cli/video_runtime.cpp
    cli/video_cmd.h
    cli/video_cmd.cpp
    cli/video_generate.h
    cli/video_generate.cpp
    cli/video_compose.h
    cli/video_compose.cpp
    cli/voice_cmd.h
    cli/voice_cmd.cpp
    cli/bootstrap_cmd.h
    cli/bootstrap_cmd.cpp
    cli/voice_say.h
    cli/voice_say.cpp
    cli/knowledge.h
    cli/knowledge.cpp
    cli/chat.h
    cli/chat.cpp
    cli/execute.h
    cli/execute.cpp
    cli/chat_completer.h
    cli/chat_completer.cpp
    cli/attachment_graph.h
    cli/attachment_graph.cpp
    cli/chat_attachments.h
    cli/chat_attachments.cpp
    cli/chat_history.h
    cli/chat_history.cpp
    cli/chat_play.h
    cli/chat_play.cpp
    cli/chat_recall.h
    cli/chat_recall.cpp
    cli/chat_session.h
    cli/chat_session.cpp
    cli/chat_turn.h
    cli/chat_turn.cpp
    cli/project_context.h
    cli/project_context.cpp
    cli/task_cmd.h
    cli/task_cmd.cpp
    cli/complete_sources.h
)
target_link_libraries(apogee_presentation_cli PUBLIC CLI11::CLI11 nlohmann_json::nlohmann_json
                      # `devices pair`'s terminal QR code (59a), and nothing else.
                      PRIVATE apogee_qrcodegen)

apogee_add_layer()
