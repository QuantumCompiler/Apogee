# The Business layer (ADR 0001): what Apogee does -- the harness, the loop,
# tools, knowledge, the graph, models, training, tasks, symphonies.
#
# One static library per module -- apogee_business_<module> -- linked to
# exactly the modules cmake/modules.cmake declares for it (apogee_add_module,
# source/CMakeLists.txt). This file says what each module compiles and which
# third-party code it reaches; which modules it reaches lives in the map.

apogee_add_module(harness
    harness/roles.h
    harness/roles.cpp
    harness/context_windows.h
    harness/context_windows.cpp
    harness/harness.h
    harness/harness.cpp
    harness/lanes.h
    harness/lanes.cpp
    harness/admission.h
    harness/admission.cpp
)

apogee_add_module(agent
    agent/tool.h
    agent/tool.cpp
    agent/tool_definition.h
    agent/tool_definition.cpp
    agent/fetch_url.h
    agent/fetch_url.cpp
    agent/readable.h
    agent/readable.cpp
    agent/web_search.h
    agent/web_search.cpp
)
target_link_libraries(apogee_business_agent PRIVATE nlohmann_json::nlohmann_json)

apogee_add_module(agentloop
    agentloop/agentloop.h
    agentloop/reporter.h
    agentloop/embed_func.h
    agentloop/embed_func.cpp
    agentloop/retriever.h
    agentloop/retriever.cpp
    agentloop/rerank.h
    agentloop/rerank.cpp
    agentloop/query_rewrite.h
    agentloop/query_rewrite.cpp
    agentloop/tool_selection.h
    agentloop/tool_selection.cpp
    agentloop/tool_summary.h
    agentloop/tool_summary.cpp
    agentloop/turn_tools.h
    agentloop/turn_tools.cpp
    agentloop/reasoning_summary.h
    agentloop/reasoning_summary.cpp
    agentloop/thinking.h
    agentloop/thinking.cpp
    agentloop/recall.h
    agentloop/recall.cpp
    agentloop/side_call.h
    agentloop/side_call.cpp
    agentloop/member_call.h
    agentloop/member_call.cpp
    agentloop/validate.h
    agentloop/validate.cpp
    agentloop/rag.h
    agentloop/rag.cpp
    agentloop/graph_context.h
    agentloop/graph_context.cpp
    agentloop/loop.h
    agentloop/loop.cpp
    agentloop/content.h
    agentloop/content.cpp
    agentloop/budget.h
    agentloop/budget.cpp
    agentloop/attachments.h
    agentloop/attachments.cpp
    agentloop/media.h
    agentloop/media.cpp
    agentloop/question.h
    agentloop/question.cpp
    agentloop/structured.h
    agentloop/structured.cpp
    agentloop/review_context.h
    agentloop/review_context.cpp
)
target_link_libraries(apogee_business_agentloop PUBLIC nlohmann_json::nlohmann_json
                      PRIVATE nlohmann_json_schema_validator::validator)

# The knowledge layer: records, the capture clerk, and the store over the
# chunk store. Never a surface: its own rule is in tests/scripts/cmake/layering.cmake.
apogee_add_module(knowledge
    knowledge/record.h
    knowledge/record.cpp
    knowledge/clerk.h
    knowledge/clerk.cpp
    knowledge/store.h
    knowledge/store.cpp
    knowledge/query.h
    knowledge/query.cpp
    knowledge/refine.h
    knowledge/refine.cpp
    knowledge/export.h
    knowledge/export.cpp
)
target_link_libraries(apogee_business_knowledge PUBLIC nlohmann_json::nlohmann_json)

# The knowledge-graph layer over collections: the extraction contract
# (prompt and schema compiled in, validation in host code) and the
# resumable build with the record pass. Model-free: generation and
# embedding arrive as closures (tests/scripts/cmake/layering.cmake holds it to that).
#
# The code graph (27k) rides the same module: tree-sitter parses a source
# tree with no model at all. `code_parser` is the one boundary over its C API
# -- the grammars and the runtime are linked PRIVATE, so their headers reach
# that file and nothing that includes the graph's own.
apogee_add_module(graph
    graph/extract.h
    graph/extract.cpp
    graph/build.h
    graph/build.cpp
    graph/communities.h
    graph/communities.cpp
    graph/code_languages.h
    graph/code_languages.cpp
    graph/code_parser.h
    graph/code_parser.cpp
    graph/code_extract.h
    graph/code_extract.cpp
    graph/code_resolve.h
    graph/code_resolve.cpp
    graph/code_build.h
    graph/code_build.cpp
    graph/navigate.h
    graph/navigate.cpp
    graph/report.h
    graph/report.cpp
    graph/html_template.h
    graph/html_template.cpp
    graph/export_html.h
    graph/export_html.cpp
    graph/export_graphml.h
    graph/export_graphml.cpp
    graph/export_mermaid.h
    graph/export_mermaid.cpp
)
target_link_libraries(apogee_business_graph PUBLIC nlohmann_json::nlohmann_json
                      PRIVATE apogee_tree_sitter_all)

apogee_add_module(tools
    tools/tools.h
    tools/args.h
    tools/args.cpp
    tools/process.h
    tools/process.cpp
    tools/fs.h
    tools/fs.cpp
    tools/shell.h
    tools/shell.cpp
    tools/git.h
    tools/git.cpp
    tools/notes.h
    tools/notes.cpp
    tools/todo.h
    tools/todo.cpp
    tools/delegate.h
    tools/delegate.cpp
    tools/rag_query.h
    tools/rag_query.cpp
    tools/graph_nav.h
    tools/graph_nav.cpp
    tools/environment.h
    tools/environment.cpp
    tools/toolsets.h
    tools/toolsets.cpp
    tools/consult.h
    tools/consult.cpp
)
target_link_libraries(apogee_business_tools PUBLIC nlohmann_json::nlohmann_json)

apogee_add_module(mcp
    mcp/types.h
    mcp/types.cpp
    mcp/transport.h
    mcp/transport.cpp
    mcp/client.h
    mcp/client.cpp
    mcp/registry.h
    mcp/registry.cpp
    mcp/serve_stdio.h
    mcp/serve_stdio.cpp
    mcp/mcp.h
)
target_link_libraries(apogee_business_mcp PUBLIC nlohmann_json::nlohmann_json)

apogee_add_module(models
    models/lineage.h
    models/lineage.cpp
    models/acquire.h
    models/acquire.cpp
    models/source_ollama.h
    models/source_ollama.cpp
    models/source_hf.h
    models/source_hf.cpp
    models/quantize.h
    models/quantize.cpp
    models/convert.h
    models/convert.cpp
    models/migrate.h
    models/migrate.cpp
)
target_link_libraries(apogee_business_models PRIVATE nlohmann_json::nlohmann_json)

# The quantizer is llama.cpp's own (models/quantize.cpp), so this module links
# it under the same switch; without it, a quantization answers that the build
# has no llama.cpp in it.
if(APOGEE_ENABLE_LLAMA)
    target_link_libraries(apogee_business_models PRIVATE llama)
    target_compile_definitions(apogee_business_models PRIVATE APOGEE_ENABLE_LLAMA=1)
endif()

# Releases (64a): `apogee update`'s lookup, staging and unpacking, and the
# notifier's rules. The archive is unpacked in the binary through the zlib
# libcurl already links on every target (cmake/ApogeeDependencies.cmake), so
# no new dependency joins the build for it.
apogee_add_module(releases
    releases/release.h
    releases/release.cpp
    releases/host.h
    releases/host.cpp
    releases/unpack.h
    releases/unpack.cpp
    releases/stage.h
    releases/stage.cpp
    releases/notifier.h
    releases/notifier.cpp
)
target_link_libraries(apogee_business_releases PRIVATE nlohmann_json::nlohmann_json ZLIB::ZLIB)

apogee_add_module(training
    training/python_env.h
    training/python_env.cpp
    training/script_runner.h
    training/script_runner.cpp
    training/kit.h
    training/kit.cpp
    training/synth.h
    training/synth.cpp
    training/datasets.h
    training/datasets.cpp
    training/scrub.h
    training/scrub.cpp
    training/session_export.h
    training/session_export.cpp
    training/protocol_suite.h
    training/protocol_suite.cpp
    training/protocol_eval.h
    training/protocol_eval.cpp
    training/trainer.h
    training/trainer.cpp
    training/script_trainer.h
    training/script_trainer.cpp
    training/mlx_trainer.h
    training/mlx_trainer.cpp
    training/peft_trainer.h
    training/peft_trainer.cpp
    training/mock_trainer.h
    training/mock_trainer.cpp
    training/eval.h
    training/eval.cpp
    training/manifest.h
    training/manifest.cpp
    training/store.h
    training/store.cpp
    training/promote.h
    training/promote.cpp
    training/convert.h
    training/convert.cpp
    training/mlx_convert.h
    training/mlx_convert.cpp
    training/pipeline.h
    training/pipeline.cpp
    training/regime.h
    training/regime.cpp
    training/regime_specs.h
    training/regime_specs.cpp
    training/cycle.h
    training/cycle.cpp
)
target_link_libraries(apogee_business_training PUBLIC nlohmann_json::nlohmann_json
                      PRIVATE yaml-cpp::yaml-cpp)

# The task runner (27h): the record and its transitions, the ledger and the
# one-task lock, the autonomy policy and its ceiling (27i), what a turn does
# with nobody present, and the outer loop -- a turn arrives as a closure, so
# it never names a backend or a surface. Since 40c the recipes: a named goal
# template, read from YAML (the read path only, as the kits are).
apogee_add_module(tasks
    tasks/task.h
    tasks/task.cpp
    tasks/ledger.h
    tasks/ledger.cpp
    tasks/queue.h
    tasks/queue.cpp
    tasks/event_log.h
    tasks/event_log.cpp
    tasks/policy.h
    tasks/policy.cpp
    tasks/unattended.h
    tasks/unattended.cpp
    tasks/runner.h
    tasks/runner.cpp
    tasks/view.h
    tasks/view.cpp
    tasks/recipe.h
    tasks/recipe.cpp
)
target_link_libraries(apogee_business_tasks PUBLIC nlohmann_json::nlohmann_json
                      PRIVATE yaml-cpp::yaml-cpp)

# An app's scope (59f): the one narrowing every door of `serve` asks --
# the config an app sees, the tools it is offered, the commands and tasks it
# may start -- over the registry row's plain data.
apogee_add_module(scope
    scope/scope.h
    scope/scope.cpp
    scope/meter.h
    scope/meter.cpp
)

# Symphonies (27q): a definition's sources and its validation, the stage
# walk over the one member call, and the view every surface renders -- a
# stage's call arrives through agentloop's core, never a backend or a surface.
apogee_add_module(symphony
    symphony/definition.h
    symphony/definition.cpp
    symphony/runner.h
    symphony/runner.cpp
    symphony/tools.h
    symphony/tools.cpp
    symphony/view.h
    symphony/view.cpp
)
target_link_libraries(apogee_business_symphony PUBLIC nlohmann_json::nlohmann_json)

apogee_add_module(forge
    forge/forge.h
    forge/forge.cpp
    forge/cli_call.h
    forge/cli_call.cpp
    forge/cli_forge.h
    forge/cli_forge.cpp
    forge/gh_transport.h
    forge/gh_transport.cpp
    forge/glab_transport.h
    forge/glab_transport.cpp
)
target_link_libraries(apogee_business_forge PUBLIC nlohmann_json::nlohmann_json)

apogee_add_module(review
    review/diff.h
    review/diff.cpp
    review/identity.h
    review/identity.cpp
    review/engine.h
    review/engine.cpp
    review/sweep.h
    review/sweep.cpp
)
target_link_libraries(apogee_business_review PUBLIC nlohmann_json::nlohmann_json)

apogee_add_module(video
    video/runtime.h
    video/runtime.cpp
    video/generation.h
    video/generation.cpp
    video/work_dir.h
    video/work_dir.cpp
    video/voice.h
    video/voice.cpp
    video/compose.h
    video/compose.cpp
)
target_link_libraries(apogee_business_video PUBLIC nlohmann_json::nlohmann_json)

apogee_add_module(scaffold
    scaffold/mcp_server.h
    scaffold/mcp_server.cpp
    scaffold/agent.h
    scaffold/agent.cpp
    scaffold/path_fit.h
    scaffold/path_fit.cpp
    scaffold/symphony.h
    scaffold/symphony.cpp
)

apogee_add_module(devicetools
    devicetools/remote.h
    devicetools/remote.cpp
    devicetools/host.h
    devicetools/host.cpp
)
target_link_libraries(apogee_business_devicetools PUBLIC nlohmann_json::nlohmann_json)

apogee_add_layer()
