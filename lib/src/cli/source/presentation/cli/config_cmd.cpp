#include "cli/config_cmd.h"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "cli/config_suites.h"
#include "cli/graph.h"
#include "cli/helpers.h"
#include "cli/notes.h"
#include "cli/video_generate.h"
#include "contracts/behavior.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/config_migrate.h"
#include "contracts/host.h"
#include "contracts/jsonc.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/server_tools.h"
#include "contracts/suggested_command.h"
#include "graph/code_languages.h"
#include "httpserver/http_types.h"
#include "machine/json_reporter.h"
#include "modelstore/base_model.h"
#include "modelstore/mlx_info.h"
#include "modelstore/store.h"
#include "operations/backend_fields.h"
#include "operations/graph_sources.h"
#include "operations/read_views.h"
#include "operations/renames.h"
#include "operations/serve_settings.h"
#include "operations/store_references.h"
#include "tools/toolsets.h"

namespace apogee::commands {
namespace {

using harness::BackendConfig;
using harness::Config;
using harness::ConfigEditError;
using harness::ConfigError;

/// Prints `message` to stderr and returns the process exit code to use.
///
/// Config failures are user errors, not crashes: a wrong key name or a missing
/// file should read as a sentence, never as a stack trace. SPEC.md -> "fail
/// loud on install/parity, degrade gracefully at runtime".
[[noreturn]] void fail(const std::string& message) {
    std::cerr << "apogee config: " << message << "\n";
    throw CLI::RuntimeError(1);
}

std::filesystem::path config_path_for(const RootContext& context) {
    try {
        return harness::resolve_config_path(context.config_path);
    } catch (const std::exception& e) {
        fail(e.what());
    }
}

/// Applies a pure transform to the config file, reporting either failure mode
/// in the user's terms.
template <typename Transform>
void apply_edit(const std::filesystem::path& path, Transform&& transform) {
    try {
        harness::edit_config_file(path, std::forward<Transform>(transform));
    } catch (const ConfigEditError& e) {
        fail(e.what());
    } catch (const ConfigError& e) {
        fail(e.what());
    }
}

/// Confirms a role pointer names a real backend before writing it -- and,
/// since 55d, one that runs what it names (`kind_refusal`), and since M33 one
/// of the kind the role `field` uses (`role_refusal`).
///
/// Without this, `set-default typo` writes a config that loads fine and then
/// fails on the next request with a far less obvious message.
void require_backend_exists(const std::filesystem::path& path, const std::string& name,
                            std::string_view field) {
    try {
        const Config config = harness::load_config(path);
        if (config.find_backend(name) == nullptr) {
            std::string known;
            for (const std::string& candidate : config.backend_names()) {
                known += known.empty() ? "" : ", ";
                known += candidate;
            }
            fail("no backend named '" + name + "' in this config" +
                 (known.empty() ? " (it has no backends yet -- add one with '" +
                                      harness::printed_program() + " config add-backend')"
                                : " (known backends: " + known + ")"));
        }
        // A role names an entry that runs what it names (55d), of the kind
        // the role uses (M33): the kind of the set an mlx entry is over
        // decides, the embedding role taking what embeds and every other
        // what chats.
        if (const std::string refused = role_refusal(name, *config.find_backend(name), field);
            !refused.empty()) {
            fail("backend '" + name + "' cannot take a role: " + refused);
        }
    } catch (const ConfigError& e) {
        fail(e.what());
    }
}

/// Renders one value for `config get`.
std::string render(const std::string& value) {
    return value;
}

/// api_key values are redacted unless the user explicitly asks for them.
///
/// `config get` output lands in terminals, screenshots, and shell history.
/// SPEC.md keeps secrets out of logs and off HTTP; printing one on a bare
/// `get` would be the same mistake with a shorter path.
std::string render_secret(const std::string& value, bool reveal) {
    if (value.empty()) {
        return {};
    }
    return reveal ? value : "<redacted -- pass --reveal to print it>";
}

/// A boolean as `config get` prints it.
std::string flag_word(bool value) {
    return value ? "true" : "false";
}

/// `delete-allowed-host`'s line (CLI-M40): the host, or the entry as written
/// and that it allowed nothing -- never `*canonical_host`, which a malformed
/// entry has none of -- and how many entries went when there were several.
/// Every entry `argument` names is that host, or that very spelling
/// (`allowed_host_matches`), so the argument says what they were.
std::string removed_hosts_line(const std::string& argument, std::size_t removed) {
    const std::optional<std::string> host = harness::canonical_host(argument);
    std::string line = "removed " + (host.has_value() ? *host : "'" + argument + "'") +
                       " from tools.allowed_hosts";
    if (removed > 1) {
        line += " (" + std::to_string(removed) + " entries)";
    }
    if (!host.has_value()) {
        line += " -- it was not a host name, so it allowed nothing";
    }
    return line;
}

/// A list as `config get` prints it: one item per line.
std::string one_per_line(const std::vector<std::string>& items) {
    std::string out;
    for (const std::string& item : items) {
        out += out.empty() ? "" : "\n";
        out += item;
    }
    return out;
}

/// `serve:` as it takes effect (62c): each key unset read as its default,
/// no flag in play -- what a bare `serve` would start with.
operations::ServeSettings stored_serve(const Config& config) {
    return operations::resolve_serve_settings(config.serve, {}, {});
}

/// One `serve` value as `config get` prints it: a boolean as its word, a
/// number in digits, text as written (an unset path empty).
std::string serve_text(const nlohmann::json& value) {
    if (value.is_null()) {
        return {};
    }
    if (value.is_string()) {
        return value.get<std::string>();
    }
    return value.dump();
}

/// `config get serve`: every key, one per line, as an entry prints.
std::string serve_lines(const Config& config) {
    const nlohmann::json values = operations::serve_values_json(stored_serve(config));
    std::string out;
    for (const std::string_view key : harness::serve_keys()) {
        out += (out.empty() ? "" : "\n") + std::string{key} + ": " +
               serve_text(values.at(std::string{key}));
    }
    return out;
}

/// One key `config get` reads off the config as a whole, and how its value
/// prints (55g): the one table `lookup` reads and `config_keys` offers, so
/// neither can name a key the other does not. The entries under a section --
/// a backend's fields, a server's, a collection's, a suite's -- are read
/// after it.
struct FixedRead {
    std::string_view key{};
    std::string (*read)(const Config&) = nullptr;
};

const std::vector<FixedRead>& fixed_reads() {
    static const std::vector<FixedRead> reads{
        {"status_mode",
         [](const Config& c) { return std::string{harness::to_string(c.status_mode)}; }},
        {"color", [](const Config& c) { return flag_word(c.color); }},
        {"auto_rag", [](const Config& c) { return render(c.auto_rag); }},
        {"models.default", [](const Config& c) { return render(c.models.default_backend); }},
        {"models.default_embedding",
         [](const Config& c) { return render(c.models.default_embedding); }},
        {"models.default_extraction",
         [](const Config& c) { return render(c.models.default_extraction); }},
        {"models.default_vision", [](const Config& c) { return render(c.models.default_vision); }},
        {"models.default_transcription",
         [](const Config& c) { return render(c.models.default_transcription); }},
        {"models.default_utility",
         [](const Config& c) { return render(c.models.default_utility); }},
        {"models.default_video", [](const Config& c) { return render(c.models.default_video); }},
        {"paths.gguf_dir", [](const Config& c) { return render(c.paths.gguf_dir); }},
        {"paths.hf_dir", [](const Config& c) { return render(c.paths.hf_dir); }},
        {"paths.mcp_dir", [](const Config& c) { return render(c.paths.mcp_dir); }},
        {"paths.embeddings_dir", [](const Config& c) { return render(c.paths.embeddings_dir); }},
        {"tools.fs_root", [](const Config& c) { return render(c.tools.fs_root); }},
        {"tools.disabled", [](const Config& c) { return one_per_line(c.tools.disabled); }},
        // What `config add-allowed-host` and a website's `always` write (M33).
        {"tools.allowed_hosts",
         [](const Config& c) { return one_per_line(c.tools.allowed_hosts); }},
        // What `config set` moves (52e), each read back as it is written.
        {"memory.recall", [](const Config& c) { return flag_word(c.memory.recall); }},
        {"update.check", [](const Config& c) { return flag_word(c.update.check); }},
        // How many days the audit log keeps (62f).
        {"audit.keep_days", [](const Config& c) { return std::to_string(c.audit.keep_days); }},
        {"usage.currency", [](const Config& c) { return c.usage.currency; }},
        {"tasks.owner_slots", [](const Config& c) { return std::to_string(c.tasks.owner_slots); }},
        {"tasks.member_slots",
         [](const Config& c) { return std::to_string(c.tasks.member_slots); }},
        {"tasks.per_member", [](const Config& c) { return std::to_string(c.tasks.per_member); }},
        {"tasks.queue_per_member",
         [](const Config& c) { return std::to_string(c.tasks.queue_per_member); }},
        // How clients connect to serve (62c): every key and its value, one
        // per line; each `serve.<key>` is read after the table.
        {"serve", [](const Config& c) { return serve_lines(c); }},
        {"knowledge.auto_capture",
         [](const Config& c) { return flag_word(c.knowledge.auto_capture); }},
        {"ui.markdown", [](const Config& c) { return flag_word(c.ui.markdown); }},
        {"ui.thinking_display",
         [](const Config& c) { return std::string{harness::to_string(c.ui.thinking_display)}; }},
        // Unset is each surface's built-in (27p), which no one word names.
        {"attachments.graph",
         [](const Config& c) {
             return c.attachments.graph.has_value()
                        ? std::string{harness::to_string(*c.attachments.graph)}
                        : std::string{};
         }},
        {"tools.search.provider", [](const Config& c) { return render(c.tools.search.provider); }},
        {"tools.search.url", [](const Config& c) { return render(c.tools.search.url); }},
        {"tools.search.results",
         [](const Config& c) { return std::to_string(c.tools.search.results); }},
        {"training.python", [](const Config& c) { return render(c.training.python); }},
        {"training.trainer",
         [](const Config& c) {
             return render(c.training.trainer.empty() ? std::string{"auto"} : c.training.trainer);
         }},
        {"training.judge_backend",
         [](const Config& c) { return render(c.training.judge_backend); }},
        {"training.eval_suite_path",
         [](const Config& c) { return render(c.training.eval_suite_path); }},
        {"training.retain_versions",
         [](const Config& c) { return std::to_string(c.training.retain_versions); }},
        {"training.gate_mode",
         [](const Config& c) { return std::string{c.training.effective_gate_mode()}; }},
        {"training.cycle.pipeline",
         [](const Config& c) { return render(c.training.cycle.pipeline); }},
        {"training.cycle.backend",
         [](const Config& c) { return render(c.training.cycle.backend); }},
        {"training.cycle.anchor_version",
         [](const Config& c) { return std::to_string(c.training.cycle.anchor_version); }},
        {"training.cycle.regression_threshold",
         [](const Config& c) { return std::to_string(c.training.cycle.regression_threshold); }},
        {"training.cycle.circuit_breaker_k",
         [](const Config& c) { return std::to_string(c.training.cycle.circuit_breaker_k); }},
        {"training.cycle.judge_backend",
         [](const Config& c) { return render(c.training.cycle.judge_backend); }},
        {"permissions",
         [](const Config& c) {
             std::vector<std::string> levels;
             for (const auto& [tool, level] : c.permissions.levels) {
                 levels.push_back(tool + ": " + std::string{harness::to_string(level)});
             }
             return one_per_line(levels);
         }},
        {"mcp_servers", [](const Config& c) { return one_per_line(c.mcp_server_names()); }},
        {"embeddings", [](const Config& c) { return one_per_line(c.embedding_names()); }},
        {"backends", [](const Config& c) { return one_per_line(c.backend_names()); }},
    };
    return reads;
}

/// One field of a backend entry, and how `config get
/// backends.<name>.<field>` prints it (55g), unset as empty: a row for each
/// of `backend_entry_keys()` but `api_key`, whose reading redacts. A field
/// declared with no row here is `no such config key` -- which the derived
/// test fails the day it happens.
struct FieldRead {
    std::string_view field{};
    std::string (*read)(const BackendConfig&) = nullptr;
};

std::string real(const std::optional<double>& value) {
    return value.has_value() ? std::to_string(*value) : std::string{};
}

std::string whole(const std::optional<std::int64_t>& value) {
    return value.has_value() ? std::to_string(*value) : std::string{};
}

/// The adapters one per line as `config set-backend --adapters` takes each
/// (53a): `<path>[:<scale>]`, the scale left out at 1. The pins are the
/// editor's to record; `check`'s Adapters rows say whether each holds.
std::string adapter_lines(const std::vector<harness::AdapterConfig>& adapters) {
    std::vector<std::string> lines;
    for (const harness::AdapterConfig& adapter : adapters) {
        std::ostringstream scale;
        scale << adapter.scale;
        lines.push_back(adapter.path + (adapter.scale == 1.0 ? "" : ":" + scale.str()));
    }
    return one_per_line(lines);
}

const std::vector<FieldRead>& backend_field_reads() {
    static const std::vector<FieldRead> reads{
        {"type", [](const BackendConfig& b) { return std::string{harness::to_string(b.type)}; }},
        {"model", [](const BackendConfig& b) { return render(b.model); }},
        {"model_path", [](const BackendConfig& b) { return render(b.model_path); }},
        {"mmproj_path", [](const BackendConfig& b) { return render(b.mmproj_path); }},
        {"embedding_model", [](const BackendConfig& b) { return render(b.embedding_model); }},
        {"system_prompt", [](const BackendConfig& b) { return render(b.system_prompt); }},
        {"context_size", [](const BackendConfig& b) { return whole(b.context_size); }},
        {"cache_type",
         [](const BackendConfig& b) {
             return b.cache_type.has_value() ? std::string{harness::to_string(*b.cache_type)}
                                             : std::string{};
         }},
        {"max_tokens", [](const BackendConfig& b) { return whole(b.max_tokens); }},
        {"temperature", [](const BackendConfig& b) { return real(b.temperature); }},
        {"top_p", [](const BackendConfig& b) { return real(b.top_p); }},
        {"top_k", [](const BackendConfig& b) { return whole(b.top_k); }},
        {"min_p", [](const BackendConfig& b) { return real(b.min_p); }},
        {"repeat_penalty", [](const BackendConfig& b) { return real(b.repeat_penalty); }},
        {"presence_penalty", [](const BackendConfig& b) { return real(b.presence_penalty); }},
        {"seed", [](const BackendConfig& b) { return whole(b.seed); }},
        {"thinking",
         [](const BackendConfig& b) {
             return b.thinking.has_value() ? std::string{harness::to_string(*b.thinking)}
                                           : std::string{};
         }},
        {"thinking_budget", [](const BackendConfig& b) { return whole(b.thinking_budget); }},
        {"binary", [](const BackendConfig& b) { return render(b.binary); }},
        {"mode", [](const BackendConfig& b) { return render(b.mode); }},
        {"host", [](const BackendConfig& b) { return render(b.host); }},
        {"idle_unload_seconds",
         [](const BackendConfig& b) { return whole(b.idle_unload_seconds); }},
        {"server_tools", [](const BackendConfig& b) { return one_per_line(b.server_tools); }},
        {"mcp_serve", [](const BackendConfig& b) { return one_per_line(b.mcp_serve); }},
        {"adapters", [](const BackendConfig& b) { return adapter_lines(b.adapters); }},
        {"draft", [](const BackendConfig& b) { return render(b.draft); }},
        {"draft_block_size", [](const BackendConfig& b) { return whole(b.draft_block_size); }},
        {"price",
         [](const BackendConfig& b) {
             return b.price.has_value()
                        ? real(b.price->input_per_million) + "/" + real(b.price->output_per_million)
                        : std::string{};
         }},
    };
    return reads;
}

/// Resolves a dotted key against a loaded config.
/// Returns nullopt when the key does not name anything.
std::optional<std::string> lookup(const Config& config, std::string_view key, bool reveal) {
    if (std::optional<std::string> suite = suite_lookup(config, key); suite.has_value()) {
        return suite;
    }
    for (const FixedRead& fixed : fixed_reads()) {
        if (fixed.key == key) {
            return fixed.read(config);
        }
    }
    if (key.starts_with("serve.")) {
        const std::string field{key.substr(std::string_view{"serve."}.size())};
        const nlohmann::json values = operations::serve_values_json(stored_serve(config));
        return values.contains(field) ? std::optional<std::string>{serve_text(values.at(field))}
                                      : std::nullopt;
    }
    if (key.starts_with("permissions.")) {
        const std::string_view tool = key.substr(std::string_view{"permissions."}.size());
        // Unlisted is `ask`, which is an answer, not a missing key.
        return std::string{harness::to_string(config.permissions.level(tool))};
    }
    if (key.starts_with("mcp_servers.")) {
        const std::string_view rest = key.substr(std::string_view{"mcp_servers."}.size());
        const std::size_t dot = rest.find('.');
        const harness::McpServerConfig* server = config.find_mcp_server(rest.substr(0, dot));
        if (server == nullptr) {
            return std::nullopt;
        }
        if (dot == std::string_view::npos) {
            return render(server->command);
        }
        const std::string_view field = rest.substr(dot + 1);
        if (field == "command") {
            return render(server->command);
        }
        if (field == "enabled") {
            return flag_word(server->enabled);
        }
        if (field == "args" || field == "env") {
            return one_per_line(field == "args" ? server->args : server->env);
        }
        return std::nullopt;
    }
    if (key.starts_with("embeddings.")) {
        const std::string_view rest = key.substr(std::string_view{"embeddings."}.size());
        const std::size_t dot = rest.find('.');
        const std::string_view name = rest.substr(0, dot);
        const harness::EmbeddingConfig* collection = config.find_embedding(name);
        if (collection == nullptr) {
            return std::nullopt;
        }
        if (dot == std::string_view::npos) {
            // The entry itself: its fields, one per line, like a backend.
            std::string out;
            if (collection->chunk_size.has_value()) {
                out += "chunk_size: " + std::to_string(*collection->chunk_size) + "\n";
            }
            if (collection->chunk_overlap.has_value()) {
                out += "chunk_overlap: " + std::to_string(*collection->chunk_overlap) + "\n";
            }
            if (!collection->description.empty()) {
                out += "description: " + collection->description + "\n";
            }
            if (!collection->backend.empty()) {
                out += "backend: " + collection->backend + "\n";
            }
            if (!collection->retriever.empty()) {
                out += "retriever: " + collection->retriever + "\n";
            }
            if (!collection->rerank.empty()) {
                out += "rerank: " + collection->rerank + "\n";
            }
            if (!collection->mcp_serve.empty()) {
                out += "mcp_serve: " + one_per_line(collection->mcp_serve) + "\n";
            }
            if (!out.empty()) {
                out.pop_back();
            }
            return out;
        }
        const std::string_view field = rest.substr(dot + 1);
        if (field == "chunk_size") {
            return collection->chunk_size.has_value() ? std::to_string(*collection->chunk_size)
                                                      : std::string{};
        }
        if (field == "chunk_overlap") {
            return collection->chunk_overlap.has_value()
                       ? std::to_string(*collection->chunk_overlap)
                       : std::string{};
        }
        if (field == "description") {
            return render(collection->description);
        }
        if (field == "mcp_serve") {
            // The refresh a host may run on it (58d), one per line.
            return one_per_line(collection->mcp_serve);
        }
        if (field == "backend") {
            return render(collection->backend);
        }
        if (field == "retriever") {
            return render(collection->retriever);
        }
        if (field == "rerank") {
            return render(collection->rerank);
        }
        return std::nullopt;
    }

    constexpr std::string_view kBackendsPrefix = "backends.";
    if (key.substr(0, kBackendsPrefix.size()) != kBackendsPrefix) {
        return std::nullopt;
    }

    const std::string_view rest = key.substr(kBackendsPrefix.size());
    const std::size_t dot = rest.rfind('.');
    if (dot == std::string_view::npos) {
        // `backends.<name>` -- summarize the entry as its type.
        const BackendConfig* backend = config.find_backend(rest);
        return backend == nullptr
                   ? std::nullopt
                   : std::optional<std::string>{std::string{harness::to_string(backend->type)}};
    }

    const std::string_view backend_name = rest.substr(0, dot);
    const std::string_view field = rest.substr(dot + 1);
    const BackendConfig* backend = config.find_backend(backend_name);
    if (backend == nullptr) {
        return std::nullopt;
    }

    // The one declaration of what an entry holds (55g): a key outside it is
    // no field of a backend, and every key in it reads.
    if (const std::span<const std::string_view> keys = harness::backend_entry_keys();
        std::ranges::find(keys, field) == keys.end()) {
        return std::nullopt;
    }
    if (field == "api_key") {
        return render_secret(backend->api_key, reveal);
    }
    for (const FieldRead& read : backend_field_reads()) {
        if (read.field == field) {
            return read.read(*backend);
        }
    }
    return std::nullopt;
}

/// Flags for `add-backend`, kept alive for the life of the app so CLI11's
/// callbacks can read them.
struct AddBackendFlags {
    std::string name;
    std::string type;
    std::string api_key;
    std::string model;
    std::string model_path;
    std::string mmproj_path;
    std::string embedding_model;
    std::string system_prompt;
    std::string cache_type;
    std::int64_t context_size = 0;
    std::int64_t max_tokens = 0;
    double temperature = 0.0;
    double top_p = 0.0;
    std::int64_t top_k = 0;
    double min_p = 0.0;
    double repeat_penalty = 0.0;
    double presence_penalty = 0.0;
    std::int64_t seed = 0;
    std::string thinking;
    std::int64_t thinking_budget = 0;
    bool force = false;

    CLI::Option* type_option = nullptr;
    CLI::Option* context_size_option = nullptr;
    CLI::Option* max_tokens_option = nullptr;
    CLI::Option* temperature_option = nullptr;
    CLI::Option* top_p_option = nullptr;
    CLI::Option* top_k_option = nullptr;
    CLI::Option* min_p_option = nullptr;
    CLI::Option* repeat_penalty_option = nullptr;
    CLI::Option* presence_penalty_option = nullptr;
    CLI::Option* seed_option = nullptr;
    CLI::Option* thinking_budget_option = nullptr;
};

/// A name the model store knows fills what the flags leave open (M7): a
/// stored GGUF named `<name>.gguf`, or a stored MLX model of that name
/// (`stored_mlx_name`, 27b), gives the type its format runs as, its file or
/// directory and its projector -- the arguments a hand-typed `add-backend`
/// would carry, said as such. A flag given always wins; a model path given
/// means nothing is filled. Two stored models of that name are refused,
/// listed.
void fill_from_store(AddBackendFlags& flags) {
    const std::string_view type{models::backend_type_for_format(models::kGgufFormat)};
    const std::string_view mlx_type{models::backend_type_for_format(models::kMlxFormat)};
    const bool typed = flags.type_option->count() > 0;
    if (!flags.model_path.empty() || (typed && flags.type != type && flags.type != mlx_type)) {
        return;
    }
    const models::StoreRoots roots = models::StoreRoots::at(harness::models_dir());
    std::vector<models::StoredGguf> named;
    if (!typed || flags.type == type) {
        named = models::stored_ggufs_named(models::list_store_ggufs(roots), flags.name);
    }
    std::vector<models::StoredMlx> named_mlx;
    if (!typed || flags.type == mlx_type) {
        named_mlx = models::stored_mlx_named(models::list_store_mlx(roots), flags.name);
    }
    if (named.size() + named_mlx.size() > 1) {
        std::string files;
        for (const models::StoredGguf& stored : named) {
            files += "\n  " + stored.file.string();
        }
        for (const models::StoredMlx& stored : named_mlx) {
            files += "\n  " + stored.dir.string();
        }
        std::string kind = " stored models";
        if (named_mlx.empty()) {
            kind = " stored GGUFs";
        } else if (named.empty()) {
            kind = " stored MLX models";
        }
        fail("'" + flags.name + "' is the name of " +
             std::to_string(named.size() + named_mlx.size()) + kind +
             " -- pass --model-path with one of:" + files);
    }
    if (!named_mlx.empty()) {
        const models::StoredMlx& stored = named_mlx.front();
        flags.type = mlx_type;
        flags.model_path = stored.dir.string();
        std::cout << "filled from the store: "
                  << models::weights_handle(stored.model, models::kMlxFormat, stored.id)
                  << "\n  --type " << flags.type << " --model-path " << flags.model_path << "\n";
        return;
    }
    if (named.empty()) {
        return;
    }
    const models::StoredGguf& stored = named.front();
    flags.type = type;
    flags.model_path = stored.file.string();
    std::string said = "--type " + flags.type + " --model-path " + flags.model_path;
    if (flags.mmproj_path.empty() && !stored.projector.empty()) {
        flags.mmproj_path = stored.projector.string();
        said += " --mmproj-path " + flags.mmproj_path;
    }
    std::cout << "filled from the store: "
              << models::weights_handle(stored.model, models::kGgufFormat, stored.id) << "\n  "
              << said << "\n";
}

// --- config scan (M12): the store against this config ------------------------

/// The default backend name for a stored GGUF: the file's own stem with the
/// final dash-token's underscores removed -- the chain's registration
/// spelling (M3: `-Q4_K_M` -> `-Q4KM`, `-F16` unchanged), applied
/// mechanically to any stored file.
[[nodiscard]] std::string default_gguf_backend_name(const std::filesystem::path& file) {
    std::string stem = file.stem().string();
    const std::size_t dash = stem.rfind('-');
    if (dash == std::string::npos) {
        return stem;
    }
    std::string tail = stem.substr(dash + 1);
    std::erase(tail, '_');
    return stem.substr(0, dash + 1) + tail;
}

/// One stored model's standing against the config: its default name, what
/// `--register` would write, and why it would not.
struct StoreScanRow {
    std::string name;
    std::string type;
    std::filesystem::path path;       ///< the file (gguf) or directory (mlx)
    std::filesystem::path projector;  ///< beside a gguf, when one is
    std::string registered_as;        ///< backends already on this path
    std::string skip;                 ///< why --register leaves it alone
    bool embeds = false;              ///< an embedding model's directory (53h)
    bool base_model = false;          ///< no chat template (APG-28)
};

/// The note a door says when it adds an entry over a base model (APG-28):
/// what it is, in the one wording, its instruction-tuned release's
/// candidates named from the store's layout -- registered all the same,
/// since training starts from one, and never made the chat default.
[[nodiscard]] std::string base_entry_note(std::string_view name,
                                          const std::filesystem::path& model) {
    return "note: '" + std::string{name} + "' is " +
           harness::base_model_words(models::stored_repo(model)) +
           " -- registered all the same (a base model is what fine-tuning starts from), never "
           "made the chat default";
}

[[nodiscard]] bool scan_registerable(const StoreScanRow& row) {
    return row.registered_as.empty() && row.skip.empty();
}

/// A config field's path, comparable with the store's own.
[[nodiscard]] std::filesystem::path scan_configured_path(const std::string& field) {
    return field.empty()
               ? std::filesystem::path{}
               : std::filesystem::path{harness::expand_env_and_home(field)}.lexically_normal();
}

/// Every runnable stored model -- GGUF files, MLX directories; snapshots are
/// weights, not runnable, and stay out -- against `config` (null: none
/// exists). The standing rules: a backend already on the path says so; a
/// default name the config holds for another path, or one two stored models
/// share, is skipped and said, never guessed past (the fill's own refusal,
/// M7, as a row). An MLX directory of a kind no mlx backend runs -- a
/// drafter, a video or voice model, a word this build does not know -- is
/// skipped too, its kind and what uses it said (53e). An embedding model
/// mlx-embeddings built registers as an `mlx` entry the embedding role can
/// name (53h): it embeds, and chats with nothing.
[[nodiscard]] std::vector<StoreScanRow> scan_store_rows(const models::StoreRoots& roots,
                                                        const harness::Config* config) {
    std::vector<StoreScanRow> rows;
    for (const models::StoredGguf& stored : models::list_store_ggufs(roots)) {
        StoreScanRow row;
        row.name = default_gguf_backend_name(stored.file);
        row.type = std::string{models::backend_type_for_format(models::kGgufFormat)};
        row.path = stored.file.lexically_normal();
        row.projector = stored.projector;
        row.base_model = models::is_base_model(stored.file);
        rows.push_back(std::move(row));
    }
    for (const models::StoredMlx& stored : models::list_store_mlx(roots)) {
        StoreScanRow row;
        row.name = models::stored_mlx_name(stored);
        row.type = std::string{models::backend_type_for_format(models::kMlxFormat)};
        row.path = stored.dir.lexically_normal();
        // Only a kind an mlx backend runs registers as one -- one it chats
        // with (53e), or embeds with (53h); any other is said apart with
        // what uses it.
        if (const models::MlxKind kind = models::read_mlx_kind(stored.dir); !kind.registers()) {
            row.skip = models::describe_mlx_kind(kind.word);
        } else {
            row.embeds = kind.embeds();
            row.base_model = models::is_base_model(stored.dir);
        }
        rows.push_back(std::move(row));
    }
    // A default name is contested only by what would register under it.
    std::map<std::string, std::size_t> names;
    for (const StoreScanRow& row : rows) {
        names[row.name] += row.skip.empty() ? 1U : 0U;
    }
    for (StoreScanRow& row : rows) {
        if (config != nullptr) {
            // An entry already runs it when its weights -- by the one walk
            // (`store_references`, 55d) -- are this row's.
            std::string last;
            for (const StoreReference& reference : store_references(*config)) {
                // A backend's references come together: it is named once.
                if (reference.weights && reference.backend != last &&
                    scan_configured_path(reference.value) == row.path) {
                    row.registered_as +=
                        (row.registered_as.empty() ? "" : ", ") + reference.backend;
                    last = reference.backend;
                }
            }
            if (!row.registered_as.empty() || !row.skip.empty()) {
                continue;
            }
            if (config->backends.contains(row.name)) {
                row.skip = "its default name belongs to a backend on another model -- '" +
                           harness::printed_program() +
                           " config add-backend' registers it by hand under another";
                continue;
            }
        }
        if (row.skip.empty() && names[row.name] > 1) {
            row.skip = std::to_string(names[row.name]) +
                       " stored models share this default name -- '" + harness::printed_program() +
                       " config add-backend' registers each by hand";
        }
    }
    return rows;
}

/// `snapshots` counts the SafeTensors sets a conversion makes runnable;
/// `draft_heads` names the ones none does (2026-10-21).
void render_store_scan(const std::vector<StoreScanRow>& rows, std::size_t snapshots,
                       const std::vector<std::string>& draft_heads) {
    std::size_t width = 0;
    for (const StoreScanRow& row : rows) {
        width = std::max(width, row.name.size());
    }
    for (const StoreScanRow& row : rows) {
        std::string state = "not registered";
        if (!row.registered_as.empty()) {
            state = "backend: " + row.registered_as;
        } else if (!row.skip.empty()) {
            state = "not registered -- " + row.skip;
        }
        if (row.base_model) {
            state += " (a base model)";  // APG-28: said where it is listed
        }
        std::string line = row.name;
        line.append(width + 2 - row.name.size(), ' ');
        std::cout << line << state << "\n";
        std::cout << std::string(width + 2, ' ') << row.path.string()
                  << (row.projector.empty() ? std::string{}
                                            : std::string{"  (projector beside it)"})
                  << "\n";
    }
    if (snapshots > 0) {
        std::cout << snapshots
                  << " SafeTensors snapshot(s) not listed -- weights, not runnable; each "
                     "registers when converted\n";
    }
    if (!draft_heads.empty()) {
        std::string names;
        for (const std::string& name : draft_heads) {
            names += (names.empty() ? "" : ", ") + name;
        }
        std::cout << draft_heads.size()
                  << " draft head(s) not listed -- each runs beside its base model, never "
                     "alone: "
                  << names << "\n";
    }
    if (rows.empty() && snapshots == 0 && draft_heads.empty()) {
        std::cout << "the model store is empty -- '" + harness::printed_program() +
                         " models pull' fills it\n";
    }
}

/// `apogee config scan [--register]` (M12): the local twin of `providers
/// scan` -- the store's runnable models against this config, and
/// `--register` writing every unregistered one under its default name
/// through the one editor, exactly as a hand-typed `add-backend` would.
void bind_scan(CLI::App& parent, const RootContext& context) {
    auto register_flag = std::make_shared<bool>(false);
    CLI::App* cmd = parent.add_subcommand(
        "scan",
        "Every stored model against this config -- registered, or registerable under its "
        "default name");
    cmd->add_flag("--register", *register_flag,
                  "Register every unregistered stored model under its default name, through the "
                  "config editor");
    cmd->callback([&context, register_flag]() {
        std::filesystem::path path;
        try {
            path = harness::resolve_config_path(context.config_path);
        } catch (const std::exception& e) {
            fail(e.what());
        }
        std::optional<harness::Config> config;
        std::error_code missing;
        if (std::filesystem::exists(path, missing)) {
            try {
                config = harness::load_config(path);
            } catch (const harness::ConfigError& e) {
                fail(e.what());
            }
        }

        const models::StoreRoots roots = models::StoreRoots::at(harness::models_dir());
        const std::vector<StoreScanRow> rows =
            scan_store_rows(roots, config.has_value() ? &*config : nullptr);
        std::size_t snapshots = 0;
        std::vector<std::string> draft_heads;
        for (const models::StoredSnapshot& stored : models::list_store_snapshots(roots)) {
            if (models::snapshot_draft_head(stored.dir).has_value()) {
                draft_heads.push_back(stored.model);
            } else {
                ++snapshots;
            }
        }
        render_store_scan(rows, snapshots, draft_heads);

        if (!config.has_value()) {
            if (*register_flag) {
                fail("no config file at " + path.string() + " -- run '" +
                     harness::printed_program() + " config init' first, then register");
            }
            std::cout << "\nno config file yet -- '" + harness::printed_program() +
                             " config init' writes one\n";
            return;
        }
        std::size_t registerable = 0;
        for (const StoreScanRow& row : rows) {
            registerable += scan_registerable(row) ? 1U : 0U;
        }
        if (!*register_flag) {
            if (registerable > 0) {
                std::cout << "\nregister the unregistered ones as backends: " +
                                 harness::printed_program() + " config scan --register\n";
            }
            return;
        }
        if (registerable == 0) {
            std::cout << "\nnothing to register -- every stored model is registered, or its row "
                         "says why not\n";
            return;
        }
        std::cout << "\n";
        for (const StoreScanRow& row : rows) {
            if (!scan_registerable(row)) {
                continue;
            }
            harness::BackendConfig backend;
            backend.type = *harness::backend_type_from_string(row.type);
            backend.model_path = row.path.string();
            if (!row.projector.empty()) {
                backend.mmproj_path = row.projector.string();
            }
            // Each entry as `add-backend` writes it (M33): the default too,
            // when none is set and the entry chats and is no base model
            // (APG-28).
            const bool chats = takes_chat_default(row.name, backend);
            bool default_set = false;
            apply_edit(path, [&row, &backend, chats, &default_set](std::string_view content) {
                AddedBackend added =
                    add_backend_text(content, row.name, backend, /*force=*/false, chats);
                default_set = added.default_set;
                return std::move(added.text);
            });
            std::cout << "added backend '" << row.name << "'"
                      << (row.embeds
                              ? " -- an embedding model, which answers no chat: '" +
                                    harness::render({.verbs = {"config", "set-default-embedding"},
                                                     .parts = {harness::operand(row.name)}}) +
                                    "' points the embedding role at it"
                              : std::string{})
                      << "\n";
            if (default_set) {
                std::cout << default_set_words(row.name) << "\n";
            }
            if (row.base_model) {
                say_note("config", base_entry_note(row.name, row.path));
            }
        }
        std::cout << "registered " << registerable << " backend(s) in " << path.string() << "\n";
    });
}

void bind_init(CLI::App& parent, const RootContext& context) {
    auto force = std::make_shared<bool>(false);
    CLI::App* cmd = parent.add_subcommand("init", "Write a starter config file");
    cmd->add_flag("-f,--force", *force, "Overwrite an existing config file");
    cmd->callback([&context, force]() {
        const std::filesystem::path path = config_path_for(context);
        // An install still on the older YAML has its config: a config.json
        // beside it would be a second answer, and --force would write JSON
        // into the YAML file's name. Either way, migrate is the move.
        if (context.config_path.empty() && harness::is_legacy_config_path(path)) {
            fail(path.string() + " is this install's config, in the older YAML format -- '" +
                 harness::printed_program() + " config migrate' converts it to " +
                 std::string{harness::kConfigFileName} +
                 "; init writes a starter config only where there is none");
        }
        try {
            harness::save_config_template(path, *force);
        } catch (const ConfigEditError& e) {
            fail(e.what());
        }
        std::cout << "wrote " << path.string() << "\n";
    });
}

void bind_migrate(CLI::App& parent, const RootContext& context) {
    CLI::App* cmd = parent.add_subcommand(
        "migrate",
        "Convert a YAML config to JSON (JSONC): every key, value and comment carried over, the "
        "original kept beside it as <file>.bak -- or nothing written, and the line it cannot carry "
        "named");
    cmd->callback([&context]() {
        const std::filesystem::path path = config_path_for(context);
        std::error_code code;
        if (!std::filesystem::exists(path, code)) {
            fail("no config file at " + path.string() + " -- nothing to migrate; '" +
                 harness::printed_program() + " config init' writes a new one");
        }
        try {
            if (harness::jsonc::looks_like_jsonc(harness::read_config_file(path))) {
                std::cout << path.string() << " is already JSON -- nothing to migrate\n";
                return;
            }
            const harness::MigrationReport report = harness::migrate_config_file(path);
            std::cout << "migrated " << report.from.string() << " -> " << report.to.string()
                      << "\n  " << report.keys << (report.keys == 1 ? " section, " : " sections, ")
                      << report.comments << (report.comments == 1 ? " comment" : " comments")
                      << " carried; ${ENV} references kept as written\n  the original is at "
                      << report.backup.string() << "\n";
        } catch (const ConfigEditError& e) {
            fail(e.what());
        } catch (const ConfigError& e) {
            fail(e.what());
        }
    });
}

void bind_upgrade(CLI::App& parent, const RootContext& context) {
    CLI::App* cmd = parent.add_subcommand(
        "upgrade",
        "Add the options this release's starter config has and yours does not, each with the "
        "comments that explain it; nothing already there changes");
    cmd->callback([&context]() {
        const std::filesystem::path path = config_path_for(context);
        const std::string yaml =
            path.string() + " is in the older YAML format -- '" + harness::printed_program() +
            " config migrate' converts it to JSON first; upgrade adds options to a JSON config";
        const std::string current =
            path.string() +
            " is current -- it has every option this release's starter config has\n";
        try {
            // A first read answers the read-only cases -- a YAML config, a
            // broken one, one that is current -- and takes no lock.
            const std::string content = harness::read_config_file(path);
            if (!harness::jsonc::looks_like_jsonc(content)) {
                fail(yaml);
            }
            (void)harness::parse_config(content, path.string());
            if (harness::upgrade_config_text(content, harness::config_template()).added.empty()) {
                std::cout << current;
                return;
            }
            // What is written is computed from the text read under the lock
            // (57f): an edit that landed while this waited for it -- a
            // backend added from Settings or the admin plane -- is upgraded
            // with the rest, never written over with the first read's text.
            std::vector<std::string> added;
            harness::edit_config_file(path, [&yaml, &added](std::string_view locked) {
                if (!harness::jsonc::looks_like_jsonc(locked)) {
                    throw ConfigEditError(yaml);
                }
                harness::Upgrade upgrade =
                    harness::upgrade_config_text(locked, harness::config_template());
                added = std::move(upgrade.added);
                return std::move(upgrade.text);
            });
            if (added.empty()) {
                // Another upgrade landed first: the file came back as it was.
                std::cout << current;
                return;
            }
            std::cout << "added " << added.size() << (added.size() == 1 ? " option" : " options")
                      << " to " << path.string() << ":\n";
            for (const std::string& option : added) {
                std::cout << "  " << option << "\n";
            }
        } catch (const ConfigEditError& e) {
            fail(e.what());
        } catch (const ConfigError& e) {
            fail(e.what());
        }
    });
}

void bind_path(CLI::App& parent, const RootContext& context) {
    CLI::App* cmd =
        parent.add_subcommand("path", "Print the config file path this invocation would use");
    cmd->callback([&context]() { std::cout << config_path_for(context).string() << "\n"; });
}

void bind_add_backend(CLI::App& parent, const RootContext& context) {
    auto flags = std::make_shared<AddBackendFlags>();

    CLI::App* cmd = parent.add_subcommand("add-backend", "Add a backend entry");
    cmd->add_option("name", flags->name,
                    "Name for the new backend -- a stored GGUF's name fills in the rest")
        ->type_name(kNewBackendValue)
        ->required();

    std::vector<std::string> types;
    for (const std::string_view type : harness::backend_type_names()) {
        types.emplace_back(type);
    }
    // Not `->required()`: a stored GGUF's name supplies it (M7). Without one,
    // the callback refuses exactly as the parser did.
    flags->type_option =
        cmd->add_option("-t,--type", flags->type, "Backend type")->check(CLI::IsMember(types));

    cmd->add_option("--api-key", flags->api_key,
                    "API key. Prefer a ${ENV_VAR} reference, which is stored literally and "
                    "expanded on read");
    cmd->add_option("--model", flags->model, "Model name");
    cmd->add_option("--model-path", flags->model_path, "Path to a local model file")
        ->type_name(kPathValue);
    cmd->add_option("--mmproj-path", flags->mmproj_path,
                    "Path to the model's projector (an mmproj GGUF), so it can read images")
        ->type_name(kPathValue);
    cmd->add_option("--embedding-model", flags->embedding_model,
                    "Model used when this entry embeds text (cloud types; default: the "
                    "vendor's)");
    cmd->add_option("--system-prompt", flags->system_prompt, "Default system prompt");
    flags->context_size_option =
        cmd->add_option("--context-size", flags->context_size, "Context window, in tokens");
    cmd->add_option("--cache-type", flags->cache_type,
                    "How a local model keeps its attention cache: f16, q8_0 (the default) or "
                    "q4_0")
        ->check(CLI::IsMember({"f16", "q8_0", "q4_0"}));
    flags->max_tokens_option =
        cmd->add_option("--max-tokens", flags->max_tokens, "Maximum tokens to generate");
    flags->temperature_option =
        cmd->add_option("--temperature", flags->temperature, "Sampling temperature");
    // A local model's sampling beyond the temperature (26h); the config's own
    // rules check each value when the entry is written.
    flags->top_p_option =
        cmd->add_option("--top-p", flags->top_p, "Nucleus sampling: the probability mass kept");
    flags->top_k_option =
        cmd->add_option("--top-k", flags->top_k, "Sample from the k likeliest tokens (0: all)");
    flags->min_p_option =
        cmd->add_option("--min-p", flags->min_p, "Drop tokens below this share of the likeliest");
    flags->repeat_penalty_option = cmd->add_option("--repeat-penalty", flags->repeat_penalty,
                                                   "Penalty on repeated tokens (1: none)");
    flags->presence_penalty_option = cmd->add_option("--presence-penalty", flags->presence_penalty,
                                                     "Penalty on tokens already present");
    flags->seed_option =
        cmd->add_option("--seed", flags->seed, "A fixed sampling seed, so answers repeat");
    // Whether a reasoning model thinks, and for how long (26i).
    cmd->add_option("--thinking", flags->thinking,
                    "Whether a reasoning model thinks first: on (the default), off or auto")
        ->check(CLI::IsMember({"on", "off", "auto"}));
    flags->thinking_budget_option =
        cmd->add_option("--thinking-budget", flags->thinking_budget,
                        "The most tokens a reasoning model may think for before it answers");
    cmd->add_flag("-f,--force", flags->force, "Replace an existing entry with this name");

    cmd->callback([&context, flags]() {
        const std::filesystem::path path = config_path_for(context);
        fill_from_store(*flags);
        if (flags->type.empty()) {
            throw CLI::RequiredError("--type");
        }

        BackendConfig backend;
        const std::optional<harness::BackendType> type =
            harness::backend_type_from_string(flags->type);
        if (!type.has_value()) {
            fail("unknown backend type '" + flags->type + "'");
        }
        backend.type = *type;
        backend.api_key = flags->api_key;
        backend.model = flags->model;
        backend.model_path = flags->model_path;
        backend.mmproj_path = flags->mmproj_path;
        backend.embedding_model = flags->embedding_model;
        backend.system_prompt = flags->system_prompt;
        if (flags->context_size_option->count() > 0) {
            backend.context_size = flags->context_size;
        }
        if (!flags->cache_type.empty()) {
            backend.cache_type = harness::cache_type_from_string(flags->cache_type);
        }
        if (flags->max_tokens_option->count() > 0) {
            backend.max_tokens = flags->max_tokens;
        }
        if (flags->temperature_option->count() > 0) {
            backend.temperature = flags->temperature;
        }
        if (flags->top_p_option->count() > 0) {
            backend.top_p = flags->top_p;
        }
        if (flags->top_k_option->count() > 0) {
            backend.top_k = flags->top_k;
        }
        if (flags->min_p_option->count() > 0) {
            backend.min_p = flags->min_p;
        }
        if (flags->repeat_penalty_option->count() > 0) {
            backend.repeat_penalty = flags->repeat_penalty;
        }
        if (flags->presence_penalty_option->count() > 0) {
            backend.presence_penalty = flags->presence_penalty;
        }
        if (flags->seed_option->count() > 0) {
            backend.seed = flags->seed;
        }
        if (!flags->thinking.empty()) {
            backend.thinking = harness::thinking_mode_from_string(flags->thinking);
        }
        if (flags->thinking_budget_option->count() > 0) {
            backend.thinking_budget = flags->thinking_budget;
        }

        // The kind decides the role (55d): a set no mlx entry runs -- its
        // record or its files say a drafter, a video or a voice model -- is
        // refused by that kind, before anything is written.
        if (const std::string refused = kind_refusal(flags->name, backend); !refused.empty()) {
            fail(refused);
        }
        // The first entry that chats becomes the default when none is set,
        // said (M33, 28b's rule): never one over an embedding set, nor over
        // a base model (APG-28).
        const bool chats = takes_chat_default(flags->name, backend);
        bool default_set = false;
        apply_edit(path, [flags, &backend, chats, &default_set](std::string_view content) {
            AddedBackend added =
                add_backend_text(content, flags->name, backend, flags->force, chats);
            default_set = added.default_set;
            return std::move(added.text);
        });
        std::cout << "added backend '" << flags->name << "' to " << path.string() << "\n";
        if (default_set) {
            std::cout << default_set_words(flags->name) << "\n";
        }
        if (entry_is_base_model(backend)) {
            say_note("config", base_entry_note(flags->name,
                                               harness::expand_env_and_home(backend.model_path)));
        }
    });
}

void bind_delete_backend(CLI::App& parent, const RootContext& context) {
    auto name = std::make_shared<std::string>();
    CLI::App* cmd = parent.add_subcommand("delete-backend", "Remove a backend entry");
    cmd->add_option("name", *name, "Backend to remove")->type_name(kBackendValue)->required();
    cmd->callback([&context, name]() {
        std::cout << remove_backend(config_path_for(context), *name) << "\n";
    });
}

}  // namespace

std::string set_backend_flag(std::string_view field) {
    std::string spelling = "--" + std::string{field};
    std::ranges::replace(spelling, '_', '-');
    return spelling;
}

namespace {

/// One `set-backend` flag (46b): a field, how it is typed for completion,
/// and what it says.
struct FieldFlag {
    std::string_view field;
    std::string_view type;  ///< a type name; empty: free text
    std::string_view description;
    std::vector<std::string> choices{};
};

/// A validator taking `choices` or the empty word that clears the field,
/// written as the choice set completion reads.
[[nodiscard]] CLI::Validator choice_or_clear(std::vector<std::string> choices) {
    std::string set;
    for (const std::string& choice : choices) {
        set += (set.empty() ? "" : ",") + choice;
    }
    return CLI::Validator(
        [choices](std::string& value) {
            return value.empty() || std::ranges::find(choices, value) != choices.end()
                       ? std::string{}
                       : "'" + value + "' is none of them";
        },
        "{" + set + "}");
}

void bind_set_backend(CLI::App& parent, const RootContext& context) {
    auto name = std::make_shared<std::string>();
    auto values = std::make_shared<std::map<std::string, std::string>>();
    auto api_key = std::make_shared<std::string>();
    CLI::App* cmd = parent.add_subcommand(
        "set-backend", "Edit a backend's fields in place -- only the ones named; \"\" clears one");
    cmd->add_option("name", *name, "The backend to edit")->type_name(kBackendValue)->required();
    std::vector<std::string> types;
    for (const std::string_view type : harness::backend_type_names()) {
        types.emplace_back(type);
    }
    // A comma-separated list of the vendors' server-side tools (47a): the
    // loader refuses a name the entry's vendor does not run.
    static const std::string kServerToolsType = word_list_value(harness::server_tool_names());
    // One flag per editable field, spelled as `add-backend` spells it.
    const std::vector<FieldFlag> flags{
        {"type", "", "Backend type", types},
        {"model", "", "Model name"},
        {"model_path", kPathValue, "Path to a local model file"},
        {"mmproj_path", kPathValue, "Path to the model's projector (an mmproj GGUF)"},
        {"embedding_model", "", "Model used when this entry embeds text"},
        {"system_prompt", "", "Default system prompt"},
        {"context_size", "INT", "Context window, in tokens"},
        {"cache_type", "", "The attention cache: f16, q8_0 or q4_0", {"f16", "q8_0", "q4_0"}},
        {"max_tokens", "INT", "Maximum tokens to generate"},
        {"temperature", "FLOAT", "Sampling temperature"},
        {"top_p", "FLOAT", "Nucleus sampling: the probability mass kept"},
        {"top_k", "INT", "Sample from the k likeliest tokens (0: all)"},
        {"min_p", "FLOAT", "Drop tokens below this share of the likeliest"},
        {"repeat_penalty", "FLOAT", "Penalty on repeated tokens (1: none)"},
        {"presence_penalty", "FLOAT", "Penalty on tokens already present"},
        {"seed", "INT", "A fixed sampling seed, so answers repeat"},
        {"thinking", "", "Whether a reasoning model thinks first", {"on", "off", "auto"}},
        {"thinking_budget", "INT", "The most tokens a reasoning model may think for"},
        {"binary", kPathValue, "The vendor CLI's executable"},
        {"mode",
         "",
         "The vendor CLI's mode: subscription, or bare (claude-cli alone)",
         {"subscription", "bare"}},
        {"host", "", "The host the backend reaches"},
        {"idle_unload_seconds", "INT", "Seconds idle before a local model is unloaded"},
        {"server_tools", kServerToolsType,
         "The vendor's own server-side tools this entry may run, comma-separated: "
         "web_search, code_execution -- consent for that vendor to search or run code "
         "under your key, where the host gate cannot see"},
        // The model calls `apogee mcp serve` may make on the entry (54b): the
        // editor asks the entry's provider whether it may serve one, and Tab
        // asks it the same of the entry the line leaves (CLI-M64).
        {"mcp_serve", kServedBackendCallValue,
         "The model calls 'apogee mcp serve' may make on this entry for another MCP host, "
         "comma-separated: complete -- consent for a host to run this model, given only where "
         "its provider says it is local and unmetered"},
        // 53a: each adapter pinned to the base's weights as they are now.
        {"adapters", kPathValue,
         "LoRA adapters applied over model_path, never merged into it: <path>[:<scale>], "
         "comma-separated, scale 1 unless given -- GGUF LoRA files on llamacpp, one adapter "
         "directory on mlx -- each pinned to the base's weights as they are now"},
        // 53i: a drafter beside an mlx entry's model, paired before written.
        {"draft", kDrafterValue,
         "A drafter run beside an mlx entry's model through mlx-vlm's speculative path -- its "
         "MLX directory or stored handle, made by 'models convert <a draft head> --mlx'; it "
         "pairs only with a base of its family and width, the one its record names"},
        {"draft_block_size", "INT",
         "Tokens a drafting round proposes, plus one (2-16; unset: the drafter's own)"},
        // 63c: the owner's own price, what a cost estimate and a cost limit
        // read; Apogee carries no price list.
        {"price", "",
         "What you pay this entry's vendor per million tokens, input/output in usage.currency "
         "(3/15) -- the only source of an estimated cost and of a cost limit"}};
    for (const FieldFlag& flag : flags) {
        CLI::Option* option = cmd->add_option_function<std::string>(
            set_backend_flag(flag.field),
            [values, field = std::string{flag.field}](const std::string& value) {
                (*values)[field] = value;
            },
            std::string{flag.description} + " (\"\" clears it)");
        if (!flag.choices.empty()) {
            option->check(choice_or_clear(flag.choices));
        } else if (!flag.type.empty()) {
            option->type_name(std::string{flag.type});
        }
    }
    // Never a key on the command line: the flag is there only to say so.
    cmd->add_option("--api-key", *api_key, "refused: keys are stored with 'apogee auth add'")
        ->group("");
    cmd->callback([&context, name, values, api_key]() {
        std::vector<BackendFieldEdit> edits;
        if (!api_key->empty()) {
            edits.push_back({.field = "api_key", .value = *api_key});
        }
        for (const auto& [field, value] : *values) {
            edits.push_back({.field = field, .value = value});
        }
        const std::filesystem::path path = config_path_for(context);
        const BackendFieldsOutcome outcome =
            set_backend_fields(path, *name, edits, provider_metered_probe(path));
        if (!outcome.refusal.empty()) {
            fail(outcome.refusal);
        }
        std::cout << outcome.said << "\n";
    });
}

void bind_rename_backend(CLI::App& parent, const RootContext& context) {
    auto old_name = std::make_shared<std::string>();
    auto new_name = std::make_shared<std::string>();
    CLI::App* cmd = parent.add_subcommand(
        "rename-backend",
        "Rename a backend and every reference to it -- the roles, the suites, the saved chats");
    cmd->add_option("name", *old_name, "The backend to rename")
        ->type_name(kBackendValue)
        ->required();
    cmd->add_option("new-name", *new_name, "Its new name")->required();
    cmd->callback([&context, old_name, new_name]() {
        // The one core the admin plane's twin calls too (46a).
        const std::filesystem::path path = config_path_for(context);
        harness::Config config;
        try {
            config = harness::load_config(path);
        } catch (const std::exception& e) {
            fail(e.what());
        }
        const RenameOutcome outcome =
            rename_backend_everywhere(path, store_roots_of(config), *old_name, *new_name);
        if (!outcome.refusal.empty()) {
            fail(outcome.refusal);
        }
        for (const std::string& line : outcome.said) {
            std::cout << line << "\n";
        }
    });
}

/// The `set-default*` commands differ only in which key they write.
void bind_set_role(CLI::App& parent, const RootContext& context, const std::string& command_name,
                   const std::string& field, const std::string& description) {
    auto name = std::make_shared<std::string>();
    CLI::App* cmd = parent.add_subcommand(command_name, description);
    cmd->add_option("name", *name, "Backend to point this role at")
        ->type_name(kBackendValue)
        ->required();
    cmd->callback([&context, name, field]() {
        std::cout << point_role(config_path_for(context), field, *name) << "\n";
    });
}

void bind_set_default_video(CLI::App& parent, const RootContext& context) {
    auto name = std::make_shared<std::string>();
    CLI::App* cmd = parent.add_subcommand(
        "set-default-video",
        "Set the pipeline 'video generate' runs when --model names none, or off for none");
    cmd->add_option("name", *name,
                    "A stored pipeline or MLX video model -- handle, id or model -- or off")
        ->type_name(kVideoPipelineValue)
        ->required();
    cmd->callback([&context, name]() {
        std::cout << point_default_video(config_path_for(context), *name) << "\n";
    });
}

void bind_delete_mcp_server(CLI::App& parent, const RootContext& context) {
    auto name = std::make_shared<std::string>();
    CLI::App* cmd = parent.add_subcommand("delete-mcp-server",
                                          "Remove an MCP server entry (its files are left alone)");
    cmd->add_option("name", *name, "The server's name")->type_name(kServerValue)->required();
    cmd->callback([&context, name]() {
        const std::filesystem::path path = config_path_for(context);
        apply_edit(path, [name](std::string_view content) {
            return harness::delete_mcp_server(content, *name);
        });
        std::cout << "removed MCP server '" << *name << "' from " << path.string() << "\n";
    });
}

struct AddGraphFlags {
    std::string name;
    std::string collections;
    std::vector<std::string> sources;
    std::vector<std::string> languages;
    std::string extract_backend;
    int hops = 1;
    int max_entities = 8;
    bool force = false;
};

/// A named multi-collection graph's `graphs:` entry -- the config half; the
/// data is `graph build`'s. The same rules as the admin twin, decided once
/// in `validate_named_graph`.
void bind_add_graph(CLI::App& parent, const RootContext& context) {
    auto flags = std::make_shared<AddGraphFlags>();
    CLI::App* cmd = parent.add_subcommand(
        "add-graph", "Add a named knowledge graph spanning collections and, parsed, source trees");
    cmd->add_option("name", flags->name, "Name for the graph (must not be a collection's name)")
        ->required();
    cmd->add_option("--collections", flags->collections,
                    "The member collections, comma-separated (e.g. docs,meetings)")
        ->type_name(kCollectionListValue);
    cmd->add_option("--sources", flags->sources,
                    "Source trees parsed into the graph with no model (repeatable; a directory)")
        ->type_name(kPathValue);
    {
        // Each a roster name, comma-separated or repeated: the parser holds
        // every word to the vendored grammars, and completion offers them.
        std::vector<std::string> names;
        for (const graph::CodeLanguage& language : graph::code_languages()) {
            names.emplace_back(language.name);
        }
        cmd->add_option("--languages", flags->languages,
                        "Only these grammars for the source trees, comma-separated (default: all)")
            ->delimiter(',')
            ->check(CLI::IsMember(names));
    }
    cmd->add_option("--extract-backend", flags->extract_backend,
                    "The backend `graph build` extracts with (default: the extraction role)")
        ->type_name(kBackendValue);
    cmd->add_option("--hops", flags->hops, "Expansion depth at retrieval: 1 or 2 (default 1)");
    cmd->add_option("--max-entities", flags->max_entities,
                    "Neighbour entities an expansion injects, at most (default 8)");
    cmd->add_flag("-f,--force", flags->force, "Replace an existing entry with this name");
    cmd->callback([&context, flags]() {
        const std::filesystem::path path = config_path_for(context);
        harness::NamedGraphConfig graph;
        const auto comma_list = [](const std::string& text) {
            std::vector<std::string> items;
            std::size_t start = 0;
            while (start <= text.size()) {
                const std::size_t comma = text.find(',', start);
                std::string item = text.substr(
                    start, comma == std::string::npos ? std::string::npos : comma - start);
                const std::size_t first = item.find_first_not_of(" \t");
                const std::size_t last = item.find_last_not_of(" \t");
                item = first == std::string::npos ? std::string{}
                                                  : item.substr(first, last - first + 1);
                if (!item.empty()) {
                    items.push_back(item);
                }
                if (comma == std::string::npos) {
                    break;
                }
                start = comma + 1;
            }
            return items;
        };
        graph.collections = comma_list(flags->collections);
        for (const std::string& language : flags->languages) {
            if (std::ranges::find(graph.languages, language) == graph.languages.end()) {
                graph.languages.push_back(language);
            }
        }
        // A source tree is recorded absolute: a config is read from wherever
        // apogee runs, and a relative path would mean something else there.
        for (const std::string& source : flags->sources) {
            graph.sources.push_back(absolute_source_path(source));
        }
        graph.extract_backend = flags->extract_backend;
        graph.hops = flags->hops;
        graph.max_entities = flags->max_entities;
        Config config;
        try {
            config = harness::load_config(path);
        } catch (const ConfigError& e) {
            fail(e.what());
        }
        const NamedGraphValidation validation = validate_named_graph(config, flags->name, graph);
        if (!validation.error.empty()) {
            fail("add-graph: " + validation.error);
        }
        for (const std::string& warning : validation.warnings) {
            std::cerr << "apogee config: warning: " << warning << "\n";
        }
        apply_edit(path, [flags, &graph](std::string_view content) {
            return harness::append_graph(content, flags->name, graph, flags->force);
        });
        std::cout << "added graph '" << flags->name << "' to " << path.string()
                  << " -- build it with: "
                  << harness::render(
                         {.verbs = {"graph", "build"}, .parts = {harness::operand(flags->name)}})
                  << "\n";
    });
}

void bind_delete_graph(CLI::App& parent, const RootContext& context) {
    auto name = std::make_shared<std::string>();
    CLI::App* cmd = parent.add_subcommand(
        "delete-graph", "Remove a named graph's entry (its database is left alone)");
    cmd->add_option("name", *name, "The graph's name")->type_name(kNamedGraphValue)->required();
    cmd->callback([&context, name]() {
        const std::filesystem::path path = config_path_for(context);
        apply_edit(path, [name](std::string_view content) {
            return harness::delete_graph(content, *name);
        });
        std::cout << "removed graph '" << *name << "' from " << path.string()
                  << " (its database, if built, stays: `"
                  << harness::render(
                         {.verbs = {"graph", "delete"}, .parts = {harness::operand(*name)}})
                  << "` removes it while the entry exists)\n";
    });
}

void bind_set_permission(CLI::App& parent, const RootContext& context) {
    auto tool = std::make_shared<std::string>();
    auto level = std::make_shared<std::string>();
    CLI::App* cmd = parent.add_subcommand(
        "set-permission", "Set what the permission gate does for a tool: ask, allow, or deny");
    // What a level binds (57o): an MCP tool's level holds even where its
    // server calls the tool read-only; the native read tools have none.
    cmd->footer(
        "A level on an MCP tool (mcp__<server>__<tool>) binds even when its server marks it "
        "read-only: deny refuses it, ask asks (and so denies under serve), allow runs it. The "
        "native read tools (read_file, git_status, ...) never ask and take no level.");
    cmd->add_option("tool", *tool, "Tool name, e.g. write_file or run_command")
        ->type_name(kToolValue)
        ->required();
    cmd->add_option("level", *level, "ask | allow | deny")
        ->required()
        ->check(CLI::IsMember({"ask", "allow", "deny"}));
    cmd->callback([&context, tool, level]() {
        const std::filesystem::path path = config_path_for(context);
        apply_edit(path, [tool, level](std::string_view content) {
            return harness::set_permission(content, *tool, *level);
        });
        std::cout << "permissions." << *tool << " = " << *level << "\n";
    });
}

void bind_add_allowed_host(CLI::App& parent, const RootContext& context) {
    auto host = std::make_shared<std::string>();
    CLI::App* cmd = parent.add_subcommand(
        "add-allowed-host", "Let fetch_url reach a website without asking (tools.allowed_hosts)");
    cmd->add_option("host", *host, "The host alone, e.g. docs.python.org")->required();
    cmd->callback([&context, host]() {
        const std::filesystem::path path = config_path_for(context);
        apply_edit(path, [host](std::string_view content) {
            return harness::add_allowed_host(content, *host);
        });
        std::cout << "tools.allowed_hosts includes " << *harness::canonical_host(*host) << "\n";
    });
}

void bind_delete_allowed_host(CLI::App& parent, const RootContext& context) {
    auto host = std::make_shared<std::string>();
    CLI::App* cmd = parent.add_subcommand("delete-allowed-host",
                                          "Make fetch_url ask again before reaching a website");
    cmd->add_option("host", *host, "A host in tools.allowed_hosts, or an entry as written there")
        ->type_name(kAllowedHostValue)
        ->required();
    cmd->callback([&context, host]() {
        const std::filesystem::path path = config_path_for(context);
        // What went, read from the text the edit was handed (57f) by the
        // transform's own predicate -- an entry as written, or every
        // spelling of a host (CLI-M40).
        std::size_t removed = 0;
        apply_edit(path, [host, &path, &removed](std::string_view content) {
            std::string edited = harness::remove_allowed_host(content, *host);
            const auto named = [&](std::string_view text) {
                return harness::allowed_host_matches(
                           harness::parse_config(text, path.string()).tools.allowed_hosts, *host)
                    .size();
            };
            // What went, as the loader reads it before and after: an entry
            // the line editor does not see (CLI-M43) is never counted.
            const std::size_t before = named(content);
            const std::size_t after = named(edited);
            removed = before > after ? before - after : 0;
            return edited;
        });
        std::cout << removed_hosts_line(*host, removed) << "\n";
    });
}

/// `config get serve[.<key>] --output-format json` (62c): `{"key", "value",
/// "source"}` -- for the section, `value` and `source` objects by key, and
/// `problems` when the loader recorded any. nullopt for a key serve lacks.
std::optional<nlohmann::json> serve_document(const Config& config, const std::string& key) {
    const operations::ServeSettings settings = stored_serve(config);
    const nlohmann::json values = operations::serve_values_json(settings);
    const nlohmann::json sources = operations::serve_sources_json(settings);
    if (key == "serve") {
        nlohmann::json out{{"key", key}, {"value", values}, {"source", sources}};
        if (!config.serve.problems.empty()) {
            nlohmann::json problems = nlohmann::json::array();
            for (const harness::ServeProblem& problem : config.serve.problems) {
                problems.push_back({{"key", problem.key},
                                    {"message", problem.message},
                                    {"unknown", problem.unknown}});
            }
            out["problems"] = std::move(problems);
        }
        return out;
    }
    const std::string field = key.substr(std::string_view{"serve."}.size());
    if (!values.contains(field)) {
        return std::nullopt;
    }
    return nlohmann::json{{"key", key}, {"value", values.at(field)}, {"source", sources.at(field)}};
}

void bind_get(CLI::App& parent, const RootContext& context) {
    auto key = std::make_shared<std::string>();
    auto reveal = std::make_shared<bool>(false);
    CLI::App* cmd = parent.add_subcommand("get", "Print a config value by dotted key");
    cmd->add_option("key", *key,
                    "Dotted key, e.g. models.default or backends.claude.model. 'backends' "
                    "lists every backend name; 'embeddings' every registered collection")
        ->type_name(kConfigKeyValue)
        ->required();
    cmd->add_flag("--reveal", *reveal, "Print api_key values instead of redacting them");
    // A JSON face for serve's keys (62c), each value typed and its source
    // said, and (62h) for the two policy reads, the admin plane's own
    // documents: what the server window reads over pipes.
    auto format = std::make_shared<ReadFormat>(ReadFormat::Text);
    add_read_format(cmd, format);
    cmd->callback([&context, key, reveal, format]() {
        const bool policy = *key == "permissions" || *key == "tools.allowed_hosts";
        if (*format == ReadFormat::Json && *key != "serve" && !key->starts_with("serve.") &&
            !policy) {
            fail(
                "--output-format json reads the serve keys, permissions and "
                "tools.allowed_hosts alone -- '" +
                *key + "' answers as text (drop --output-format json)");
        }
        if (*format == ReadFormat::Json && *reveal) {
            // A JSON read never carries a key (62h).
            fail("--reveal is text only: a JSON read never carries a key");
        }
        const std::filesystem::path path = config_path_for(context);
        Config config;
        try {
            config = harness::load_config(path);
        } catch (const ConfigError& e) {
            fail(e.what());
        }
        if (*format == ReadFormat::Json && policy) {
            // The very bodies `GET /v1/admin/permissions` and
            // `/allowed-hosts` serve, from the one builder (62h). This reads
            // the file: what a running server serves against it is 62b's
            // `drift`, which only the server can say, so it is empty here.
            write_document(
                std::cout,
                *key == "permissions"
                    ? operations::permissions_document(config, tools::destructive_tool_names(),
                                                       nlohmann::json::array())
                    : operations::allowed_hosts_document(config, nlohmann::json::array()));
            return;
        }
        if (*format == ReadFormat::Json) {
            const std::optional<nlohmann::json> document = serve_document(config, *key);
            if (!document.has_value()) {
                fail("no such config key: '" + *key + "'");
            }
            std::cout << document->dump() << "\n";
            return;
        }
        const std::optional<std::string> value = lookup(config, *key, *reveal);
        if (!value.has_value()) {
            fail("no such config key: '" + *key + "'");
        }
        std::cout << *value << "\n";
    });
}

/// After a `serve.*` key lands (62c): what it opens up, when it widens
/// exposure, and that `serve` reads it when it starts -- a server running
/// now says itself whether it applied it (62b's notice).
void say_serve_set_notes(const std::string& key, const std::string& value) {
    if (!key.starts_with("serve.")) {
        return;
    }
    if (const std::string exposes =
            operations::serve_exposure(key, value, httpserver::is_loopback_host(value));
        !exposes.empty()) {
        say_note("config", "this exposes more: " + exposes);
    }
    say_note("config", key + " applies the next time serve starts");
}

/// `config set <key> <value>` (52e): a plain scalar with no verb of its own,
/// from the declared table, through the one editor -- the line replaced in
/// place, comments kept. Anything else is refused naming its door.
void bind_set(CLI::App& parent, const RootContext& context) {
    auto key = std::make_shared<std::string>();
    auto value = std::make_shared<std::string>();
    std::vector<std::string> keys;
    for (const harness::SettableScalar& scalar : harness::settable_scalars()) {
        keys.emplace_back(scalar.key);
    }
    CLI::App* cmd = parent.add_subcommand(
        "set",
        "Set a plain key with no verb of its own -- memory.recall, tools.search.url and "
        "the rest 'config set --help' lists; secrets go through 'apogee auth add'");
    std::string listed = "One of:";
    for (const harness::SettableScalar& scalar : harness::settable_scalars()) {
        listed += "\n  " + std::string{scalar.key} + " -- " + std::string{scalar.about};
    }
    cmd->footer(listed);
    cmd->add_option("key", *key, "The dotted key")->type_name(words_value(keys))->required();
    cmd->add_option("value", *value, "Its value (\"\" clears a text key)")->required();
    cmd->callback([&context, key, value]() {
        const std::filesystem::path path = config_path_for(context);
        apply_edit(path, [&](std::string_view content) {
            return harness::set_scalar(content, *key, *value);
        });
        std::cout << *key << " = " << *value << "\n";
        say_serve_set_notes(*key, *value);
    });
}

void bind_format(CLI::App& parent, const RootContext& context) {
    CLI::App* cmd = parent.add_subcommand(
        "format", "Tidy whitespace in the config file, preserving all comments and key order");
    cmd->callback([&context]() {
        const std::filesystem::path path = config_path_for(context);
        apply_edit(path, [](std::string_view content) { return harness::format_config(content); });
        std::cout << "formatted " << path.string() << "\n";
    });
}

}  // namespace

WrittenDefaults written_defaults(const harness::Config& config) {
    return WrittenDefaults{.backend = config.models.default_backend,
                           .suite = config.models.default_suite};
}

std::string point_role(const std::filesystem::path& path, std::string_view field,
                       const std::string& name) {
    require_backend_exists(path, name, field);
    apply_edit(path, [field, &name](std::string_view content) {
        return harness::set_models_role(content, std::string{field}, name);
    });
    return "models." + std::string{field} + " = " + name;
}

std::string point_default_video(const std::filesystem::path& path, const std::string& name) {
    std::string value;
    if (name != harness::kSuiteOff) {
        Config config;
        try {
            config = harness::load_config(path);
        } catch (const ConfigError& e) {
            fail(e.what());
        }
        ResolvedPipeline pipeline;
        if (const std::string refused =
                resolve_video_pipeline(store_roots_of(config), name, {}, pipeline);
            !refused.empty()) {
            fail(refused);
        }
        value = name;
    }
    apply_edit(path, [&value](std::string_view content) {
        return harness::set_default_video(content, value);
    });
    return "models.default_video = " + (value.empty() ? std::string{"(none)"} : value);
}

std::string remove_backend(const std::filesystem::path& path, const std::string& name) {
    // The roles that named it go with it, each said (M33).
    std::vector<std::string> cleared;
    apply_edit(path, [&name, &cleared](std::string_view content) {
        DeletedBackend deleted = delete_backend_text(content, name);
        cleared = std::move(deleted.cleared);
        return std::move(deleted.text);
    });
    std::string said = "removed backend '" + name + "' from " + path.string();
    for (const std::string& line : cleared) {
        said += "\n" + line;
    }
    return said;
}

std::vector<std::string> config_keys(const harness::Config& config) {
    // From the tables `config get` reads (55g), so completion offers every
    // key it answers and no other.
    std::vector<std::string> keys;
    for (const FixedRead& fixed : fixed_reads()) {
        keys.emplace_back(fixed.key);
    }
    // What `config set` moves is read back too (52e): offered from its own
    // table, so a new scalar is offered -- and `config get` held to it by
    // the test that asks for every key offered -- the day it is settable.
    for (const harness::SettableScalar& scalar : harness::settable_scalars()) {
        if (std::ranges::find(keys, scalar.key) == keys.end()) {
            keys.emplace_back(scalar.key);
        }
    }
    for (const std::string_view tool : tools::destructive_tool_names()) {
        keys.push_back("permissions." + std::string{tool});
    }
    const auto entry = [&keys](std::string_view section, const std::string& name,
                               std::initializer_list<std::string_view> fields) {
        const std::string prefix = std::string{section} + "." + name;
        keys.push_back(prefix);
        for (const std::string_view field : fields) {
            keys.push_back(prefix + "." + std::string{field});
        }
    };
    for (const std::string& name : config.backend_names()) {
        // Every key an entry holds, `api_key` (redacted) among them.
        keys.push_back("backends." + name);
        for (const std::string_view field : harness::backend_entry_keys()) {
            keys.push_back("backends." + name + "." + std::string{field});
        }
    }
    for (const std::string& name : config.mcp_server_names()) {
        entry("mcp_servers", name, {"command", "enabled", "args", "env"});
    }
    for (const std::string& name : config.embedding_names()) {
        entry("embeddings", name,
              {"chunk_size", "chunk_overlap", "description", "backend", "retriever", "rerank",
               "mcp_serve"});
    }
    append_suite_keys(config, keys);
    return keys;
}

std::string_view ConfigCommand::name() const noexcept {
    return "config";
}

std::string_view ConfigCommand::summary() const noexcept {
    return "Inspect and edit the config file";
}

void ConfigCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->require_subcommand(1);

    bind_init(*cmd, context);
    bind_migrate(*cmd, context);
    bind_upgrade(*cmd, context);
    bind_path(*cmd, context);
    bind_add_backend(*cmd, context);
    bind_scan(*cmd, context);
    bind_delete_backend(*cmd, context);
    bind_rename_backend(*cmd, context);
    bind_set_backend(*cmd, context);
    bind_set_role(*cmd, context, "set-default", "default", "Set the default backend");
    bind_set_role(*cmd, context, "set-default-embedding", "default_embedding",
                  "Set the backend used for embeddings");
    bind_set_role(*cmd, context, "set-default-extraction", "default_extraction",
                  "Set the backend used for structured extraction");
    bind_set_role(*cmd, context, "set-default-vision", "default_vision",
                  "Set the backend that describes images for a chat model that cannot see");
    bind_set_role(*cmd, context, "set-default-transcription", "default_transcription",
                  "Set the backend that transcribes audio");
    bind_set_role(*cmd, context, "set-default-utility", "default_utility",
                  "Set the backend for chores: titles, compaction, search queries, large tool "
                  "results");
    bind_suite_verbs(*cmd, context);
    bind_set_default_video(*cmd, context);
    bind_set_permission(*cmd, context);
    bind_add_allowed_host(*cmd, context);
    bind_delete_allowed_host(*cmd, context);
    bind_delete_mcp_server(*cmd, context);
    bind_add_graph(*cmd, context);
    bind_delete_graph(*cmd, context);
    bind_get(*cmd, context);
    bind_set(*cmd, context);
    bind_format(*cmd, context);
}

}  // namespace apogee::commands
