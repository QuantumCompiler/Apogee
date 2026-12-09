#include "contracts/config.h"

#include <nlohmann/json.hpp>

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <utility>

#include "contracts/jsonc.h"
#include "contracts/mcp_serve.h"
#include "contracts/server_tools.h"
#include "contracts/suggested_command.h"
#include "contracts/symphony_walk.h"
#include "platform/platform.h"

namespace apogee::harness {
namespace {

/// ASCII-only case folding.
///
/// Deliberately not locale-aware: config keys are identifiers, and a
/// locale-sensitive fold would make the same file load differently on two
/// machines -- the Turkish dotless-i problem, which is a real class of bug in
/// config loaders that reach for tolower() with the default locale.
char fold(char c) noexcept {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

/// The one place a backend type name is spelled.
///
/// Widening the enum is a row here plus a case in the switch below -- the
/// loader dispatches through this table, so no other file learns the new name.
constexpr std::array<std::pair<std::string_view, BackendType>, 10> kBackendTypeNames{{
    {"anthropic", BackendType::Anthropic},
    {"openai", BackendType::OpenAI},
    {"google", BackendType::Google},
    {"llamacpp", BackendType::LlamaCpp},
    {"claude-cli", BackendType::ClaudeCli},
    {"codex-cli", BackendType::CodexCli},
    {"gemini-cli", BackendType::GeminiCli},
    {"ollama-cli", BackendType::OllamaCli},
    {"mlx", BackendType::Mlx},
    {"mock", BackendType::Mock},
}};

constexpr std::array<std::pair<std::string_view, StatusMode>, 3> kStatusModeNames{{
    {"line", StatusMode::Line},
    {"verbose", StatusMode::Verbose},
    {"quiet", StatusMode::Quiet},
}};

constexpr std::array<std::pair<std::string_view, AgentToolPolicy>, 3> kAgentToolPolicyNames{{
    {"read-only", AgentToolPolicy::ReadOnly},
    {"all", AgentToolPolicy::All},
    {"none", AgentToolPolicy::None},
}};

constexpr std::array<std::pair<std::string_view, AgentOutputFormat>, 3> kAgentOutputFormatNames{{
    {"auto", AgentOutputFormat::Auto},
    {"json", AgentOutputFormat::Json},
    {"markdown", AgentOutputFormat::Markdown},
}};

/// The one declaration of what a backend entry holds (55g): its type and its
/// `api_key`, then the rest of the fields `config set-backend` writes, in the
/// order `config get` completes them. A field added to the loader is a row
/// here, or `check` names it as a key no backend reads.
constexpr std::array<std::string_view, 29> kBackendEntryKeys{
    "type",
    "api_key",
    "model",
    "model_path",
    "mmproj_path",
    "embedding_model",
    "system_prompt",
    "context_size",
    "cache_type",
    "max_tokens",
    "temperature",
    "top_p",
    "top_k",
    "min_p",
    "repeat_penalty",
    "presence_penalty",
    "seed",
    "thinking",
    "thinking_budget",
    "binary",
    "mode",
    "host",
    "idle_unload_seconds",
    "server_tools",
    "mcp_serve",
    "adapters",
    "draft",
    "draft_block_size",
    "price",
};

/// The edits between `a` and `b` when a character may be added, dropped,
/// changed, or swapped with its neighbour (the optimal string alignment
/// distance), each costing one.
[[nodiscard]] std::size_t edits_between(std::string_view a, std::string_view b) {
    std::vector<std::vector<std::size_t>> d(a.size() + 1, std::vector<std::size_t>(b.size() + 1));
    for (std::size_t i = 0; i <= a.size(); ++i) {
        d[i][0] = i;
    }
    for (std::size_t j = 0; j <= b.size(); ++j) {
        d[0][j] = j;
    }
    for (std::size_t i = 1; i <= a.size(); ++i) {
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t change = a[i - 1] == b[j - 1] ? 0 : 1;
            d[i][j] = std::min({d[i - 1][j] + 1, d[i][j - 1] + 1, d[i - 1][j - 1] + change});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) {
                d[i][j] = std::min(d[i][j], d[i - 2][j - 2] + 1);
            }
        }
    }
    return d[a.size()][b.size()];
}

constexpr std::array<std::pair<std::string_view, KvCacheType>, 3> kCacheTypeNames{{
    {"f16", KvCacheType::F16},
    {"q8_0", KvCacheType::Q8_0},
    {"q4_0", KvCacheType::Q4_0},
}};

std::string accepted_backend_types() {
    std::string out;
    for (const auto& [name, unused] : kBackendTypeNames) {
        if (!out.empty()) {
            out += ", ";
        }
        out += name;
    }
    return out;
}

[[noreturn]] void fail(std::string_view origin, std::string_view message) {
    std::ostringstream out;
    out << origin << ": " << message;
    throw ConfigError(out.str());
}

/// Reads a scalar as a string, expanding ${ENV} references.
/// Returns "" for a null/missing node so an empty key is not an error.
std::string scalar(const YAML::Node& node, std::string_view origin, std::string_view key) {
    if (!node.IsDefined() || node.IsNull()) {
        return {};
    }
    if (!node.IsScalar()) {
        fail(origin, std::string{key} + ": expected a single value");
    }
    return expand_env(node.Scalar());
}

std::optional<std::int64_t> integer(const YAML::Node& node, std::string_view origin,
                                    std::string_view key) {
    if (!node.IsDefined() || node.IsNull()) {
        return std::nullopt;
    }
    try {
        return node.as<std::int64_t>();
    } catch (const YAML::Exception&) {
        fail(origin, std::string{key} + ": expected a whole number, got '" + node.Scalar() + "'");
    }
}

std::optional<double> number(const YAML::Node& node, std::string_view origin,
                             std::string_view key) {
    if (!node.IsDefined() || node.IsNull()) {
        return std::nullopt;
    }
    try {
        return node.as<double>();
    } catch (const YAML::Exception&) {
        fail(origin, std::string{key} + ": expected a number, got '" + node.Scalar() + "'");
    }
}

/// A number at `node` within a range, unset when absent. `range` is how the
/// rule reads in the failure ("between 0 and 1"), since a bound may be open.
template <typename Accept>
std::optional<double> number_in(const YAML::Node& node, std::string_view origin,
                                const std::string& key, Accept accept, std::string_view range) {
    const std::optional<double> value = number(node, origin, key);
    if (value.has_value() && !accept(*value)) {
        fail(origin, key + ": must be " + std::string{range});
    }
    return value;
}

/// A whole number at `node` in `[low, high]`, unset when absent.
std::optional<std::int64_t> integer_in(const YAML::Node& node, std::string_view origin,
                                       const std::string& key, std::int64_t low,
                                       std::int64_t high) {
    const std::optional<std::int64_t> value = integer(node, origin, key);
    if (value.has_value() && (*value < low || *value > high)) {
        fail(origin,
             key + ": must be between " + std::to_string(low) + " and " + std::to_string(high));
    }
    return value;
}

std::vector<std::string> string_list(const YAML::Node& node, std::string_view origin,
                                     std::string_view key, bool paths);

/// Whether `text` is a sha256 in hex: 64 hex digits, either case.
[[nodiscard]] bool sha256_digest(std::string_view text) noexcept {
    return text.size() == 64 && std::ranges::all_of(text, [](char c) {
               return std::isxdigit(static_cast<unsigned char>(c)) != 0;
           });
}

/// An entry's `adapters:` (53a): a list of `{path, scale, base_sha256}`, a
/// path named once, a scale in (0, kMaxAdapterScale] -- on an mlx entry one
/// adapter at the scale its training wrote -- and only on a type that applies
/// them. Empty when absent.
std::vector<AdapterConfig> parse_adapters(const YAML::Node& node, std::string_view origin,
                                          const std::string& where, BackendType type) {
    std::vector<AdapterConfig> out;
    if (!node.IsDefined() || node.IsNull()) {
        return out;
    }
    if (!node.IsSequence()) {
        fail(origin, where + ": expected a list of adapters, each {path, scale}");
    }
    std::size_t index = 0;
    for (const YAML::Node& item : node) {
        const std::string at = where + "[" + std::to_string(index++) + "]";
        if (!item.IsMap()) {
            fail(origin, at + ": expected {path, scale}");
        }
        for (const auto& field : item) {
            const std::string key = field.first.Scalar();
            if (key != "path" && key != "scale" && key != "base_sha256") {
                fail(origin, at + ": unknown key '" + key +
                                 "' (an adapter's are path, scale and base_sha256)");
            }
        }
        AdapterConfig adapter;
        adapter.path = expand_env_and_home(scalar(item["path"], origin, at + ".path"));
        if (adapter.path.empty()) {
            fail(origin, at + ": an adapter needs a path");
        }
        if (const std::optional<double> scale = number(item["scale"], origin, at + ".scale");
            scale.has_value()) {
            if (!std::isfinite(*scale) || *scale <= 0.0 || *scale > kMaxAdapterScale) {
                fail(origin, at + ".scale: must be above 0 and at most 2");
            }
            adapter.scale = *scale;
        }
        adapter.base_sha256 = scalar(item["base_sha256"], origin, at + ".base_sha256");
        if (!adapter.base_sha256.empty() && !sha256_digest(adapter.base_sha256)) {
            fail(origin, at + ".base_sha256: '" + adapter.base_sha256 +
                             "' is not a sha256 (64 hex digits)");
        }
        std::ranges::transform(adapter.base_sha256, adapter.base_sha256.begin(), fold);
        if (std::ranges::any_of(out, [&adapter](const AdapterConfig& listed) {
                return listed.path == adapter.path;
            })) {
            fail(origin, at + ".path: " + adapter.path +
                             " is already in the list -- an adapter is applied once");
        }
        out.push_back(std::move(adapter));
    }
    if (out.empty()) {
        return out;
    }
    if (!takes_adapters(type)) {
        fail(origin, where + ": a backend of type " + std::string{to_string(type)} +
                         " applies no adapters -- only llamacpp and mlx entries take them");
    }
    if (type == BackendType::Mlx) {
        if (out.size() > 1) {
            fail(origin, where +
                             ": an mlx entry applies one adapter -- mlx-lm loads one adapter "
                             "directory over its base");
        }
        if (out.front().scale != 1.0) {
            fail(origin, where +
                             "[0].scale: mlx-lm applies an adapter at the scale its training "
                             "wrote (adapter_config.json) -- leave scale at 1");
        }
    }
    return out;
}

BackendConfig parse_backend(const YAML::Node& node, std::string_view origin,
                            const std::string& name) {
    const std::string where = "backends." + name;
    if (!node.IsMap()) {
        fail(origin, where + ": expected a block of settings");
    }

    BackendConfig backend;
    // A key no backend reads is kept for `check` to name (55g), never
    // refused: an older binary still loads a newer release's entry.
    for (const auto& field : node) {
        const std::string key = field.first.Scalar();
        if (std::ranges::find(kBackendEntryKeys, key) == kBackendEntryKeys.end()) {
            backend.unknown_keys.push_back(key);
        }
        backend.written_keys.push_back(key);
    }

    const std::string type_name = scalar(node["type"], origin, where + ".type");
    if (type_name.empty()) {
        fail(origin,
             where + ": missing required 'type' (one of: " + accepted_backend_types() + ")");
    }
    const std::optional<BackendType> type = backend_type_from_string(type_name);
    if (!type.has_value()) {
        fail(origin, where + ": unknown type '" + type_name +
                         "' (accepted types: " + accepted_backend_types() + ")");
    }
    backend.type = *type;

    backend.api_key = scalar(node["api_key"], origin, where + ".api_key");
    backend.model = scalar(node["model"], origin, where + ".model");
    backend.model_path = scalar(node["model_path"], origin, where + ".model_path");
    backend.embedding_model = scalar(node["embedding_model"], origin, where + ".embedding_model");

    backend.mmproj_path = scalar(node["mmproj_path"], origin, where + ".mmproj_path");
    backend.system_prompt = scalar(node["system_prompt"], origin, where + ".system_prompt");
    backend.context_size = integer(node["context_size"], origin, where + ".context_size");
    if (const std::string cache = scalar(node["cache_type"], origin, where + ".cache_type");
        !cache.empty()) {
        const std::optional<KvCacheType> parsed = cache_type_from_string(cache);
        if (!parsed.has_value()) {
            fail(origin, where + ".cache_type: '" + cache +
                             "' is not a cache type (accepted: f16, q8_0, q4_0)");
        }
        backend.cache_type = parsed;
    }
    backend.max_tokens = integer(node["max_tokens"], origin, where + ".max_tokens");
    backend.temperature = number(node["temperature"], origin, where + ".temperature");
    backend.top_p = number_in(
        node["top_p"], origin, where + ".top_p", [](double p) { return p > 0.0 && p <= 1.0; },
        "above 0 and at most 1");
    backend.top_k = integer_in(node["top_k"], origin, where + ".top_k", 0, kMaxTopK);
    backend.min_p = number_in(
        node["min_p"], origin, where + ".min_p", [](double p) { return p >= 0.0 && p <= 1.0; },
        "between 0 and 1");
    backend.repeat_penalty = number_in(
        node["repeat_penalty"], origin, where + ".repeat_penalty", [](double p) { return p > 0.0; },
        "above 0 (1 is no penalty)");
    backend.presence_penalty = number_in(
        node["presence_penalty"], origin, where + ".presence_penalty",
        [](double p) { return p >= -2.0 && p <= 2.0; }, "between -2 and 2");
    backend.seed = integer_in(node["seed"], origin, where + ".seed", 0, kMaxSeed);
    if (const std::string thinking = scalar(node["thinking"], origin, where + ".thinking");
        !thinking.empty()) {
        backend.thinking = thinking_mode_from_string(thinking);
        if (!backend.thinking.has_value()) {
            fail(origin, where + ".thinking: '" + thinking +
                             "' is not a thinking mode (accepted: on, off, auto)");
        }
    }
    backend.thinking_budget = integer_in(node["thinking_budget"], origin,
                                         where + ".thinking_budget", 0, kMaxThinkingBudget);
    backend.binary = scalar(node["binary"], origin, where + ".binary");
    backend.mode = scalar(node["mode"], origin, where + ".mode");
    backend.host = scalar(node["host"], origin, where + ".host");
    backend.idle_unload_seconds =
        integer(node["idle_unload_seconds"], origin, where + ".idle_unload_seconds");
    for (std::string& tool :
         string_list(node["server_tools"], origin, where + ".server_tools", false)) {
        if (std::ranges::find(backend.server_tools, tool) == backend.server_tools.end()) {
            backend.server_tools.push_back(std::move(tool));
        }
    }
    if (const std::string refusal = server_tools_refusal(backend.type, backend.server_tools);
        !refusal.empty()) {
        fail(origin, where + ".server_tools: " + refusal);
    }
    // The model calls a host may run on this entry (54b), each once, in order;
    // whether the entry may serve one is its provider's to say, asked by the
    // editor and the server, never by type here.
    for (std::string& tool : string_list(node["mcp_serve"], origin, where + ".mcp_serve", false)) {
        if (std::ranges::find(backend.mcp_serve, tool) == backend.mcp_serve.end()) {
            backend.mcp_serve.push_back(std::move(tool));
        }
    }
    if (const std::string refusal = mcp_serve_refusal(backend.mcp_serve); !refusal.empty()) {
        fail(origin, where + ".mcp_serve: " + refusal);
    }
    backend.adapters = parse_adapters(node["adapters"], origin, where + ".adapters", backend.type);
    // A drafter beside the model (53i): an mlx entry's alone, mlx-vlm's
    // speculative path being the one Apogee runs.
    backend.draft = scalar(node["draft"], origin, where + ".draft");
    backend.draft_block_size =
        integer_in(node["draft_block_size"], origin, where + ".draft_block_size",
                   kMinDraftBlockSize, kMaxDraftBlockSize);
    if ((!backend.draft.empty() || backend.draft_block_size.has_value()) &&
        backend.type != BackendType::Mlx) {
        fail(origin, where + (backend.draft.empty() ? ".draft_block_size" : ".draft") +
                         ": a backend of type " + std::string{to_string(backend.type)} +
                         " drafts with nothing -- a drafter runs beside an mlx entry's model, "
                         "through mlx-vlm's speculative path");
    }
    // The owner's own price for the entry (63c): what a cost estimate and a
    // cost limit read. Both halves, each finite and not negative.
    if (const YAML::Node price = node["price"]; price.IsDefined() && !price.IsNull()) {
        if (!price.IsMap()) {
            fail(origin, where + ".price: expected {input_per_million: N, output_per_million: M}");
        }
        const auto half = [&](const char* key) {
            const std::optional<double> value = number_in(
                price[key], origin, where + ".price." + key,
                [](double v) { return std::isfinite(v) && v >= 0.0; }, "a number, 0 or more");
            if (!value.has_value()) {
                fail(origin, where + ".price." + key + ": required beside the other half");
            }
            return *value;
        };
        backend.price = BackendPrice{.input_per_million = half("input_per_million"),
                                     .output_per_million = half("output_per_million")};
    }

    return backend;
}

/// A `true`/`false` scalar, or a load failure naming the key.
bool boolean(const YAML::Node& node, std::string_view origin, std::string_view key, bool fallback) {
    if (!node.IsDefined() || node.IsNull()) {
        return fallback;
    }
    const std::string value = scalar(node, origin, key);
    if (value == "true") {
        return true;
    }
    if (value == "false") {
        return false;
    }
    fail(origin, std::string{key} + ": '" + value + "' is not true or false");
}

/// `serve:` (62c), every problem recorded rather than thrown: a key the
/// section does not have, a value its key does not take, a section that is
/// not a mapping. What a key takes is what its flag takes.
ServeConfig parse_serve(const YAML::Node& serve, std::string_view origin) {
    ServeConfig out;
    if (!serve.IsMap()) {
        out.problems.push_back({.key = "serve", .message = "expected a mapping of keys"});
        return out;
    }
    const auto record = [&](std::string_view key, const std::function<void()>& read) {
        try {
            read();
        } catch (const ConfigError& e) {
            std::string message = e.what();
            const std::string prefix = std::string{origin} + ": " + std::string{key} + ": ";
            if (message.starts_with(prefix)) {
                message.erase(0, prefix.size());
            }
            out.problems.push_back({.key = std::string{key}, .message = std::move(message)});
        }
    };
    const auto flag = [&](std::string_view field, std::optional<bool>& into) {
        const std::string key = "serve." + std::string{field};
        record(key, [&] {
            if (const YAML::Node node = serve[std::string{field}];
                node.IsDefined() && !node.IsNull()) {
                into = boolean(node, origin, key, false);
            }
        });
    };
    const auto whole = [&](std::string_view field, std::optional<int>& into, int high) {
        const std::string key = "serve." + std::string{field};
        record(key, [&] {
            if (const std::optional<std::int64_t> value =
                    integer_in(serve[std::string{field}], origin, key, 0, high)) {
                into = static_cast<int>(*value);
            }
        });
    };
    for (const auto& pair : serve) {
        const std::string name = pair.first.Scalar();
        const std::string key = "serve." + name;
        if (name == "bind") {
            record(key, [&] {
                if (std::string bind = scalar(pair.second, origin, key); !bind.empty()) {
                    out.bind = std::move(bind);
                }
            });
        } else if (name == "port") {
            whole(name, out.port, 65535);
        } else if (name == "allow_remote") {
            flag(name, out.allow_remote);
        } else if (name == "tls") {
            record(key, [&] {
                std::string tls = scalar(pair.second, origin, key);
                if (tls.empty()) {
                    return;
                }
                if (tls != "auto" && tls != "on" && tls != "off") {
                    fail(origin, key + ": takes auto, on or off, not '" + tls + "'");
                }
                out.tls = std::move(tls);
            });
        } else if (name == "tls_cert") {
            record(key, [&] { out.tls_cert = scalar(pair.second, origin, key); });
        } else if (name == "tls_key") {
            record(key, [&] { out.tls_key = scalar(pair.second, origin, key); });
        } else if (name == "devices_only") {
            flag(name, out.devices_only);
        } else if (name == "openai_door") {
            flag(name, out.openai_door);
        } else if (name == "tools") {
            flag(name, out.tools);
        } else if (name == "session_ttl") {
            whole(name, out.session_ttl, kServeSessionTtlMax);
        } else {
            out.problems.push_back(
                {.key = key,
                 .message = "not a key of serve -- perhaps a newer release's; this one reads " +
                            [] {
                                std::string keys;
                                for (const std::string_view known : serve_keys()) {
                                    keys += (keys.empty() ? "" : ", ") + std::string{known};
                                }
                                return keys;
                            }(),
                 .unknown = true});
        }
    }
    return out;
}

/// A list of strings at `node`, each read through `expand_env_and_home`
/// when `paths`, else through `expand_env`.
std::vector<std::string> string_list(const YAML::Node& node, std::string_view origin,
                                     std::string_view key, bool paths) {
    std::vector<std::string> out;
    if (!node.IsDefined() || node.IsNull()) {
        return out;
    }
    if (!node.IsSequence()) {
        fail(origin, std::string{key} + ": expected a list of strings");
    }
    for (const YAML::Node& item : node) {
        const std::string value = scalar(item, origin, std::string{key} + "[]");
        out.push_back(paths ? expand_env_and_home(value) : value);
    }
    return out;
}

/// A whole number at `node` that must be zero or positive; `fallback` when
/// absent.
int non_negative(const YAML::Node& node, std::string_view origin, const std::string& key,
                 int fallback) {
    const std::optional<std::int64_t> value = integer(node, origin, key);
    if (!value.has_value()) {
        return fallback;
    }
    if (*value < 0) {
        fail(origin, key + ": must be 0 or positive");
    }
    return static_cast<int>(*value);
}

/// A number in `[low, high]` at `node`; `fallback` when absent.
double bounded(const YAML::Node& node, std::string_view origin, const std::string& key, double low,
               double high, double fallback) {
    const std::optional<double> value = number(node, origin, key);
    if (!value.has_value()) {
        return fallback;
    }
    if (*value < low || *value > high) {
        fail(origin,
             key + ": must be between " + std::to_string(low) + " and " + std::to_string(high));
    }
    return *value;
}

PipelineStageSpec parse_pipeline_stage(const YAML::Node& node, std::string_view origin,
                                       const std::string& where) {
    if (!node.IsMap()) {
        fail(origin, where + ": expected a block of settings");
    }
    PipelineStageSpec stage;
    stage.name = scalar(node["name"], origin, where + ".name");
    if (stage.name.empty()) {
        fail(origin, where + ": a stage needs a name");
    }
    stage.dataset = expand_env_and_home(scalar(node["dataset"], origin, where + ".dataset"));
    if (stage.dataset.empty()) {
        fail(origin, where + " ('" + stage.name + "'): a stage needs a dataset");
    }
    stage.eval_suite =
        expand_env_and_home(scalar(node["eval_suite"], origin, where + ".eval_suite"));
    if (stage.eval_suite.empty()) {
        fail(origin, where + " ('" + stage.name +
                         "'): a stage needs an eval_suite -- the cumulative gate is the "
                         "pipeline's contract");
    }
    stage.method = scalar(node["method"], origin, where + ".method");
    if (!stage.method.empty() &&
        std::ranges::find(lora_methods(), std::string_view{stage.method}) == lora_methods().end()) {
        fail(origin,
             where + ".method: unknown value '" + stage.method + "' (accepted: lora, qlora)");
    }
    stage.iters = non_negative(node["iters"], origin, where + ".iters", 0);
    stage.batch_size = non_negative(node["batch_size"], origin, where + ".batch_size", 0);
    stage.num_layers = non_negative(node["num_layers"], origin, where + ".num_layers", 0);
    stage.grad_checkpoint =
        boolean(node["grad_checkpoint"], origin, where + ".grad_checkpoint", false);
    stage.mask_prompt = boolean(node["mask_prompt"], origin, where + ".mask_prompt", false);
    stage.rehearsal_fraction =
        bounded(node["rehearsal_fraction"], origin, where + ".rehearsal_fraction", 0.0, 1.0, 0.0);
    return stage;
}

PipelineSpec parse_pipeline_node(const YAML::Node& node, std::string_view origin,
                                 const std::string& where, std::string_view fallback_name) {
    if (!node.IsDefined() || node.IsNull() || !node.IsMap()) {
        fail(origin, where + ": expected a block of settings");
    }
    PipelineSpec spec;
    spec.name = scalar(node["name"], origin, where + ".name");
    if (spec.name.empty()) {
        spec.name = std::string{fallback_name};
    }
    spec.student = expand_env_and_home(scalar(node["student"], origin, where + ".student"));
    const YAML::Node stages = node["stages"];
    if (!stages.IsDefined() || stages.IsNull() || !stages.IsSequence() || stages.size() == 0) {
        fail(origin, where + ": a pipeline needs at least one stage under 'stages'");
    }
    int index = 0;
    for (const YAML::Node& stage : stages) {
        spec.stages.push_back(
            parse_pipeline_stage(stage, origin, where + ".stages[" + std::to_string(index) + "]"));
        ++index;
    }
    return spec;
}

RegimeSpec parse_regime_node(const YAML::Node& node, std::string_view origin,
                             const std::string& where, std::string_view fallback_name) {
    if (!node.IsDefined() || node.IsNull() || !node.IsMap()) {
        fail(origin, where + ": expected a block of settings");
    }
    RegimeSpec spec;
    spec.name = scalar(node["name"], origin, where + ".name");
    if (spec.name.empty()) {
        spec.name = std::string{fallback_name};
    }
    spec.description = scalar(node["description"], origin, where + ".description");
    spec.teacher = scalar(node["teacher"], origin, where + ".teacher");
    spec.student = expand_env_and_home(scalar(node["student"], origin, where + ".student"));
    spec.kits = string_list(node["kits"], origin, where + ".kits", false);
    for (const std::string& kit : spec.kits) {
        if (kit.empty()) {
            fail(origin, where + ".kits: an empty kit name");
        }
    }
    spec.count = non_negative(node["count"], origin, where + ".count", 0);
    spec.promote_as = scalar(node["promote_as"], origin, where + ".promote_as");
    spec.iters = non_negative(node["iters"], origin, where + ".iters", 0);
    spec.temperature = bounded(node["temperature"], origin, where + ".temperature", 0.0, 2.0, 0.0);
    spec.dataset = scalar(node["dataset"], origin, where + ".dataset");
    spec.protocol_suite = scalar(node["protocol_suite"], origin, where + ".protocol_suite");
    spec.guard_suites = string_list(node["guard_suites"], origin, where + ".guard_suites", false);
    for (const std::string& guard : spec.guard_suites) {
        if (guard.empty()) {
            fail(origin, where + ".guard_suites: an empty suite name");
        }
    }
    spec.mask_prompt = boolean(node["mask_prompt"], origin, where + ".mask_prompt", false);
    spec.regression_threshold = bounded(node["regression_threshold"], origin,
                                        where + ".regression_threshold", 0.0, 1.0, 0.0);
    return spec;
}

CycleSourceConfig parse_cycle_source(const YAML::Node& node, std::string_view origin,
                                     const std::string& where) {
    if (!node.IsMap()) {
        fail(origin, where + ": expected a block with a 'type'");
    }
    CycleSourceConfig source;
    source.type = scalar(node["type"], origin, where + ".type");
    if (source.type != "directory" && source.type != "sessions") {
        fail(origin,
             where + ".type: unknown value '" + source.type + "' (accepted: directory, sessions)");
    }
    source.dir = expand_env_and_home(scalar(node["dir"], origin, where + ".dir"));
    source.log_consent = boolean(node["log_consent"], origin, where + ".log_consent", false);
    source.backend = scalar(node["backend"], origin, where + ".backend");
    source.since = scalar(node["since"], origin, where + ".since");
    source.person = scalar(node["person"], origin, where + ".person");
    if (!source.person.empty() && source.type != "sessions") {
        fail(origin, where + ".person: only a 'sessions' source reads a person's chats");
    }
    if (source.type == "sessions" && !source.log_consent) {
        // The refusal names the key and the two risks, at load rather than
        // at 3 a.m. under a scheduler.
        fail(origin, where +
                         ": a 'sessions' source needs 'log_consent: true' -- your chat "
                         "sessions are your own data (privacy), and training a model on its "
                         "own answers reinforces its mistakes (self-reinforcement); set the "
                         "key only once you have read both");
    }
    if (!source.since.empty()) {
        const bool shaped = source.since.size() == 10 && source.since[4] == '-' &&
                            source.since[7] == '-' &&
                            std::all_of(source.since.begin(), source.since.end(),
                                        [](char c) { return c == '-' || (c >= '0' && c <= '9'); });
        if (!shaped) {
            fail(origin, where + ".since: '" + source.since + "' is not a YYYY-MM-DD date");
        }
    }
    return source;
}

CycleConfig parse_cycle(const YAML::Node& node, std::string_view origin) {
    const std::string where = "training.cycle";
    if (!node.IsMap()) {
        fail(origin, where + ": expected a block of settings");
    }
    CycleConfig cycle;
    cycle.pipeline = expand_env_and_home(scalar(node["pipeline"], origin, where + ".pipeline"));
    cycle.backend = scalar(node["backend"], origin, where + ".backend");
    cycle.anchor_version =
        non_negative(node["anchor_version"], origin, where + ".anchor_version", 0);
    cycle.regression_threshold = bounded(node["regression_threshold"], origin,
                                         where + ".regression_threshold", 0.0, 1.0, 0.0);
    cycle.circuit_breaker_k =
        non_negative(node["circuit_breaker_k"], origin, where + ".circuit_breaker_k",
                     CycleConfig::kDefaultCircuitBreakerK);
    cycle.judge_backend = scalar(node["judge_backend"], origin, where + ".judge_backend");
    if (const YAML::Node sources = node["sources"]; sources.IsDefined() && !sources.IsNull()) {
        if (!sources.IsSequence()) {
            fail(origin, where + ".sources: expected a list of sources");
        }
        int index = 0;
        for (const YAML::Node& source : sources) {
            cycle.sources.push_back(parse_cycle_source(
                source, origin, where + ".sources[" + std::to_string(index) + "]"));
            ++index;
        }
    }
    return cycle;
}

/// The roles `suites.<name>.members` accepts, in listing order (27d).
constexpr std::array<std::string_view, 6> kSuiteRoles{"chat",   "embedding",     "extraction",
                                                      "vision", "transcription", "utility"};

/// The words `toolset:` accepts (27d).
constexpr std::array<std::string_view, 8> kSuiteToolsets{"fs",  "shell", "git", "notes",
                                                         "rag", "graph", "web", "mcp"};

/// The roles `consultable:` accepts (27f): not the root's own, not the
/// embedder's.
constexpr std::array<std::string_view, 4> kConsultableRoles{"extraction", "vision", "transcription",
                                                            "utility"};

/// The keys `consult_caps:` accepts (27f), in writing order.
constexpr std::array<std::string_view, 3> kConsultCaps{"per_turn", "brief_tokens", "answer_tokens"};

/// The seams `validate:` switches (27g), in writing order.
constexpr std::array<std::string_view, 3> kValidateSeams{"tool_args", "extraction", "answers"};

/// What `validate.answers` takes (27g).
constexpr std::array<std::string_view, 2> kAnswerChecks{"request", "always"};

/// The accepted roles, joined for a message.
std::string accepted_suite_roles() {
    std::string out;
    for (const std::string_view role : kSuiteRoles) {
        out += out.empty() ? "" : ", ";
        out += role;
    }
    return out;
}

bool same_folded(std::string_view lhs, std::string_view rhs) noexcept {
    const CaseInsensitiveLess less;
    return !less(lhs, rhs) && !less(rhs, lhs);
}

/// One member: a backend key, or a mapping with `backend` and the knobs.
SuiteMember parse_suite_member(const YAML::Node& node, std::string_view origin,
                               const std::string& where) {
    SuiteMember member;
    if (node.IsDefined() && node.IsMap()) {
        member.backend = scalar(node["backend"], origin, where + ".backend");
        if (const std::optional<std::int64_t> window =
                integer(node["context_size"], origin, where + ".context_size");
            window.has_value()) {
            if (*window < 1) {
                fail(origin, where + ".context_size: must be a positive number of tokens");
            }
            member.context_size = window;
        }
        if (const YAML::Node toolset = node["toolset"]; toolset.IsDefined() && !toolset.IsNull()) {
            member.toolset = string_list(toolset, origin, where + ".toolset", false);
            for (const std::string& word : *member.toolset) {
                if (std::ranges::find(kSuiteToolsets, std::string_view{word}) ==
                    kSuiteToolsets.end()) {
                    std::string accepted;
                    for (const std::string_view name : kSuiteToolsets) {
                        accepted += accepted.empty() ? "" : ", ";
                        accepted += name;
                    }
                    fail(origin, where + ".toolset: '" + word +
                                     "' is not a toolset (accepted: " + accepted + ")");
                }
            }
        }
    } else {
        member.backend = scalar(node, origin, where);
    }
    const auto first = member.backend.find_first_not_of(" \t");
    if (first == std::string::npos) {
        fail(origin, where + ": names no backend");
    }
    return member;
}

/// `names` joined for a message.
std::string joined_names(std::span<const std::string_view> names) {
    std::string out;
    for (const std::string_view name : names) {
        out += out.empty() ? "" : ", ";
        out += name;
    }
    return out;
}

/// A suite's `consultable:` and `consult_caps:` (27f), read into `suite`
/// once its members are. A consultable role must be one that can answer and
/// must have a member here -- config-internal facts, so a typo fails the load
/// as a default suite naming nothing does; whether that member is local and
/// unmetered is its provider's to say, asked where one can be built.
void parse_consult(const YAML::Node& node, std::string_view origin, const std::string& where,
                   SuiteConfig& suite) {
    const std::string key = where + ".consultable";
    for (std::string& role : string_list(node["consultable"], origin, key, false)) {
        if (std::ranges::find(kConsultableRoles, std::string_view{role}) ==
            kConsultableRoles.end()) {
            if (role == "chat") {
                fail(origin, key +
                                 ": 'chat' is the root itself -- a suite's chat model "
                                 "consults its members, never itself");
            }
            if (role == "embedding") {
                fail(origin, key +
                                 ": 'embedding' turns text into vectors and answers nothing "
                                 "-- consult a member that generates (accepted: " +
                                 joined_names(kConsultableRoles) + ")");
            }
            fail(origin, key + ": '" + role + "' is not a role a suite can consult (accepted: " +
                             joined_names(kConsultableRoles) + ")");
        }
        if (std::ranges::find(suite.consultable, role) != suite.consultable.end()) {
            fail(origin, key + ": '" + role + "' is listed twice");
        }
        if (!suite.members.contains(role)) {
            fail(origin, key + ": '" + role +
                             "' has no member in this suite -- name its "
                             "backend under members: first");
        }
        suite.consultable.push_back(std::move(role));
    }

    const YAML::Node caps = node["consult_caps"];
    if (!caps.IsDefined() || caps.IsNull()) {
        return;
    }
    const std::string caps_key = where + ".consult_caps";
    if (!caps.IsMap()) {
        fail(origin, caps_key + ": expected a mapping of " + joined_names(kConsultCaps));
    }
    for (const auto& entry : caps) {
        const std::string name = entry.first.Scalar();
        if (std::ranges::find(kConsultCaps, std::string_view{name}) == kConsultCaps.end()) {
            fail(origin, caps_key + "." + name +
                             ": not a cap (accepted: " + joined_names(kConsultCaps) + ")");
        }
        const std::optional<std::int64_t> value =
            integer(entry.second, origin, caps_key + "." + name);
        if (!value.has_value() || *value < 1) {
            fail(origin, caps_key + "." + name + ": must be a positive whole number");
        }
        if (name == "per_turn") {
            suite.consult_caps.per_turn = value;
        } else if (name == "brief_tokens") {
            suite.consult_caps.brief_tokens = value;
        } else {
            suite.consult_caps.answer_tokens = value;
        }
    }
}

/// `on` or `off` -- `true`/`false` and `yes`/`no` read the same -- for a
/// `validate:` seam (27g).
bool parse_switch(const YAML::Node& node, std::string_view origin, const std::string& key) {
    std::string word = scalar(node, origin, key);
    std::ranges::transform(word, word.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (word == "on" || word == "true" || word == "yes") {
        return true;
    }
    if (word == "off" || word == "false" || word == "no") {
        return false;
    }
    fail(origin, key + ": expected on or off, not '" + word + "'");
}

/// A suite's `validate:` block (27g), read once its members are. The
/// verifier -- named, or the utility member by default -- must be a role
/// that can answer and must have a member here: config-internal facts, so a
/// typo fails the load; whether that member is local and unmetered is its
/// provider's to say, asked where one can be built.
void parse_validate(const YAML::Node& node, std::string_view origin, const std::string& where,
                    SuiteConfig& suite) {
    const YAML::Node block = node["validate"];
    if (!block.IsDefined() || block.IsNull()) {
        return;
    }
    const std::string key = where + ".validate";
    if (!block.IsMap()) {
        fail(origin, key + ": expected a mapping of verifier, " + joined_names(kValidateSeams));
    }
    for (const auto& entry : block) {
        const std::string name = entry.first.Scalar();
        const std::string field = key + "." + name;
        if (name == "verifier") {
            std::string role = scalar(entry.second, origin, field);
            if (std::ranges::find(kConsultableRoles, std::string_view{role}) ==
                kConsultableRoles.end()) {
                if (role == "chat") {
                    fail(origin, field +
                                     ": 'chat' is the root itself -- its work is what a member "
                                     "checks, so it cannot be the one checking");
                }
                fail(origin, field + ": '" + role + "' is not a role that can check (accepted: " +
                                 joined_names(kConsultableRoles) + ")");
            }
            suite.validate.verifier = std::move(role);
        } else if (name == "tool_args") {
            suite.validate.tool_args = parse_switch(entry.second, origin, field);
        } else if (name == "extraction") {
            suite.validate.extraction = parse_switch(entry.second, origin, field);
        } else if (name == "answers") {
            const std::string when = scalar(entry.second, origin, field);
            if (std::ranges::find(kAnswerChecks, std::string_view{when}) == kAnswerChecks.end()) {
                fail(origin, field + ": '" + when + "' is not when to check answers (accepted: " +
                                 joined_names(kAnswerChecks) + ")");
            }
            suite.validate.answers = when;
        } else {
            fail(origin, field + ": not a validate key (accepted: verifier, " +
                             joined_names(kValidateSeams) + ")");
        }
    }
    const std::string verifier = validate_policy(suite.validate).verifier;
    if (!suite.members.contains(verifier)) {
        fail(origin, key + ": the verifier is the " + verifier +
                         " member, and this suite has none -- name its backend under members:, "
                         "or name another verifier");
    }
}

/// One `suites:` entry. Two members pinning one backend two ways fail: one
/// backend is one model with one window, so the pins could not both hold.
SuiteConfig parse_suite(const YAML::Node& node, std::string_view origin, const std::string& name) {
    const std::string where = "suites." + name;
    SuiteConfig suite;
    if (!node.IsDefined() || node.IsNull()) {
        return suite;
    }
    if (!node.IsMap()) {
        fail(origin, where + ": expected a mapping with members:");
    }
    suite.description = scalar(node["description"], origin, where + ".description");
    const YAML::Node members = node["members"];
    // Whether an execute session offers the root the symphonies as tools
    // (27t): a switch, like a `validate:` seam.
    if (const YAML::Node orchestrate = node["orchestrate"];
        orchestrate.IsDefined() && !orchestrate.IsNull()) {
        suite.orchestrate = parse_switch(orchestrate, origin, where + ".orchestrate");
    }
    if (!members.IsDefined() || members.IsNull()) {
        parse_consult(node, origin, where, suite);
        parse_validate(node, origin, where, suite);
        return suite;
    }
    if (!members.IsMap()) {
        fail(origin, where + ".members: expected a mapping of role -> backend");
    }
    for (const auto& entry : members) {
        const std::string role = entry.first.Scalar();
        if (std::ranges::find(kSuiteRoles, std::string_view{role}) == kSuiteRoles.end()) {
            fail(origin, where + ".members." + role +
                             ": not a role (accepted: " + accepted_suite_roles() + ")");
        }
        suite.members[role] = parse_suite_member(entry.second, origin, where + ".members." + role);
    }
    for (auto first = suite.members.begin(); first != suite.members.end(); ++first) {
        for (auto second = std::next(first); second != suite.members.end(); ++second) {
            const SuiteMember& a = first->second;
            const SuiteMember& b = second->second;
            if (!same_folded(a.backend, b.backend)) {
                continue;
            }
            const bool windows = a.context_size.has_value() && b.context_size.has_value() &&
                                 *a.context_size != *b.context_size;
            const bool toolsets =
                a.toolset.has_value() && b.toolset.has_value() && *a.toolset != *b.toolset;
            if (windows || toolsets) {
                fail(origin, where + ": '" + a.backend + "' is pinned two ways, by " +
                                 first->first + " and " + second->first +
                                 " -- one backend runs at one " + (windows ? "window" : "toolset") +
                                 ", so give the pin to one member or name two backends");
            }
        }
    }
    parse_consult(node, origin, where, suite);
    parse_validate(node, origin, where, suite);
    return suite;
}

AgentConfig parse_agent(const YAML::Node& node, std::string_view origin, const std::string& name) {
    const std::string where = "agents." + name;
    AgentConfig agent;
    if (!node.IsDefined() || node.IsNull()) {
        return agent;
    }
    if (!node.IsMap()) {
        fail(origin, where + ": expected a mapping of settings");
    }
    agent.description = scalar(node["description"], origin, where + ".description");
    agent.model = scalar(node["model"], origin, where + ".model");
    agent.prompts = string_list(node["prompts"], origin, where + ".prompts", true);
    agent.schemas = string_list(node["schemas"], origin, where + ".schemas", true);
    agent.mcp = string_list(node["mcp"], origin, where + ".mcp", false);
    agent.questions = boolean(node["questions"], origin, where + ".questions", false);
    agent.collection = scalar(node["collection"], origin, where + ".collection");
    agent.save_dir = expand_env_and_home(scalar(node["save_dir"], origin, where + ".save_dir"));
    agent.save_filename = scalar(node["save_filename"], origin, where + ".save_filename");
    agent.save_subdir = scalar(node["save_subdir"], origin, where + ".save_subdir");

    // Every enum is validated at load: a typo that silently meant `all` would
    // be the wrong kind of forgiving for the field that IS the permission
    // model.
    if (const std::string value = scalar(node["tools"], origin, where + ".tools"); !value.empty()) {
        const std::optional<AgentToolPolicy> policy = agent_tool_policy_from_string(value);
        if (!policy.has_value()) {
            fail(origin, where + ".tools: '" + value +
                             "' is not a tool policy (accepted: read-only, all, none)");
        }
        agent.tools = *policy;
    }
    if (const std::string value = scalar(node["output_format"], origin, where + ".output_format");
        !value.empty()) {
        const std::optional<AgentOutputFormat> format = agent_output_format_from_string(value);
        if (!format.has_value()) {
            fail(origin, where + ".output_format: '" + value +
                             "' is not an output format (accepted: auto, json, markdown)");
        }
        agent.output_format = *format;
    }
    return agent;
}

// ---- Symphonies (27q) ---------------------------------------------------------

/// The roles a stage may play: every suite role that answers a prompt.
constexpr std::array<std::string_view, 5> kSymphonyRoles{"chat", "extraction", "vision",
                                                         "transcription", "utility"};

/// The keys a definition, its input and a stage accept. Anything else is a
/// typo, refused by name -- a `promt:` read as no prompt would play nothing.
constexpr std::array<std::string_view, 4> kSymphonyKeys{"name", "description", "input", "stages"};
constexpr std::array<std::string_view, 2> kSymphonyInputKeys{"description", "image"};
constexpr std::array<std::string_view, 9> kSymphonyStageKeys{
    "name", "role", "play", "prompt", "input", "schema", "image", "brief_tokens", "answer_tokens"};
/// The keys `symphony_caps:` accepts (27r), in writing order.
constexpr std::array<std::string_view, 3> kSymphonyCapKeys{"depth", "stage_calls", "answer_tokens"};

template <std::size_t N>
std::string joined(const std::array<std::string_view, N>& words) {
    std::string out;
    for (const std::string_view word : words) {
        out += out.empty() ? "" : ", ";
        out += word;
    }
    return out;
}

/// A scalar read exactly as written -- a prompt's `${...}` is the author's
/// text, never an environment reference.
std::string raw_scalar(const YAML::Node& node, std::string_view origin, std::string_view key) {
    if (!node.IsDefined() || node.IsNull()) {
        return {};
    }
    if (!node.IsScalar()) {
        fail(origin, std::string{key} + ": expected a single value");
    }
    return node.Scalar();
}

template <std::size_t N>
void refuse_unknown_keys(const YAML::Node& node, std::string_view origin, const std::string& where,
                         const std::array<std::string_view, N>& known) {
    for (const auto& entry : node) {
        const std::string key = entry.first.Scalar();
        if (std::ranges::find(known, std::string_view{key}) == known.end()) {
            fail(origin, (where.empty() ? std::string{"the symphony"} : where) + ": unknown key '" +
                             key + "' (accepted: " + joined(known) + ")");
        }
    }
}

/// `where.key`, or `key` alone at a spec file's top level.
std::string at_key(const std::string& where, std::string_view key) {
    return where.empty() ? std::string{key} : where + "." + std::string{key};
}

/// A positive whole number, or unset.
std::optional<std::int64_t> positive(const YAML::Node& node, std::string_view origin,
                                     const std::string& key) {
    const std::optional<std::int64_t> value = integer(node, origin, key);
    if (value.has_value() && *value < 1) {
        fail(origin, key + ": must be at least 1");
    }
    return value;
}

/// Whether `node` has `key` set to something.
bool has_key(const YAML::Node& node, std::string_view key) {
    const YAML::Node value = node[std::string{key}];
    return value.IsDefined() && !value.IsNull();
}

/// A stage that plays a symphony (27r): `play:` and optionally `input:` --
/// nothing a role stage's call carries, since the played symphony's own
/// stages make the calls.
void parse_play_stage(const YAML::Node& node, std::string_view origin, const std::string& where,
                      SymphonyStage& stage) {
    if (has_key(node, "role")) {
        fail(origin, at_key(where, "role") +
                         ": a stage plays a role or a symphony, never both -- remove 'role:' "
                         "or 'play:'");
    }
    if (has_key(node, "prompt")) {
        fail(origin, at_key(where, "prompt") +
                         ": a play stage has no prompt of its own -- 'input:' is what the "
                         "symphony it plays is given as its {{input}}");
    }
    if (has_key(node, "schema")) {
        fail(origin, at_key(where, "schema") +
                         ": a play stage's answer is the played symphony's output -- its own "
                         "stages hold their answers to their schemas");
    }
    for (const std::string_view key :
         {std::string_view{"brief_tokens"}, std::string_view{"answer_tokens"}}) {
        if (has_key(node, key)) {
            fail(origin, at_key(where, key) +
                             ": a play stage makes no call of its own -- the played symphony's "
                             "stages carry their caps");
        }
    }
    stage.play = raw_scalar(node["play"], origin, at_key(where, "play"));
    if (!is_symphony_name(stage.play)) {
        fail(origin, at_key(where, "play") + ": '" + stage.play +
                         "' is not a symphony name (letters, digits, '_' and '-')");
    }
    if (has_key(node, "input")) {
        stage.input = raw_scalar(node["input"], origin, at_key(where, "input"));
        if (stage.input.find_first_not_of(" \t\r\n") == std::string::npos) {
            fail(origin, at_key(where, "input") +
                             ": empty -- leave it out and the played symphony is given the "
                             "previous stage's answer");
        }
    }
    stage.image = boolean(node["image"], origin, at_key(where, "image"), false);
}

/// A stage that plays a role (27q): the role, its prompt, and optionally a
/// schema, the image and caps.
void parse_role_stage(const YAML::Node& node, std::string_view origin, const std::string& where,
                      const std::vector<std::string>& backends, SymphonyStage& stage) {
    const std::string at = where + " ('" + stage.name + "')";
    if (has_key(node, "input")) {
        fail(origin, at_key(where, "input") +
                         ": a role stage's brief is its 'prompt' -- 'input:' is what a play "
                         "stage gives the symphony it plays");
    }
    stage.role = raw_scalar(node["role"], origin, at_key(where, "role"));
    if (stage.role.empty()) {
        fail(origin, at + ": a stage needs a role (one of " + joined(kSymphonyRoles) +
                         ") or a symphony to play (play: <name>)");
    }
    if (std::ranges::find(kSymphonyRoles, std::string_view{stage.role}) == kSymphonyRoles.end()) {
        if (stage.role == "embedding") {
            fail(origin, at_key(where, "role") +
                             ": 'embedding' answers no prompt -- a stage plays one of " +
                             joined(kSymphonyRoles));
        }
        const bool backend = std::ranges::any_of(
            backends, [&](const std::string& name) { return same_folded(name, stage.role); });
        if (backend) {
            fail(origin, at_key(where, "role") + ": '" + stage.role +
                             "' is a backend -- a stage names the role it plays (one of " +
                             joined(kSymphonyRoles) +
                             "), and the suite decides which backend plays it");
        }
        fail(origin, at_key(where, "role") + ": '" + stage.role +
                         "' is not a role (accepted: " + joined(kSymphonyRoles) + ")");
    }
    stage.prompt = raw_scalar(node["prompt"], origin, at_key(where, "prompt"));
    if (stage.prompt.find_first_not_of(" \t\r\n") == std::string::npos) {
        fail(origin, at + ": a stage needs a prompt -- the whole brief its member sees");
    }
    stage.schema = raw_scalar(node["schema"], origin, at_key(where, "schema"));
    if (!stage.schema.empty()) {
        const nlohmann::json parsed = nlohmann::json::parse(stage.schema, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) {
            fail(origin, at_key(where, "schema") +
                             ": not a JSON object -- write the JSON Schema the "
                             "answer is held to as JSON text");
        }
    }
    stage.image = boolean(node["image"], origin, at_key(where, "image"), false);
    stage.brief_tokens = positive(node["brief_tokens"], origin, at_key(where, "brief_tokens"));
    stage.answer_tokens = positive(node["answer_tokens"], origin, at_key(where, "answer_tokens"));
}

SymphonyStage parse_symphony_stage(const YAML::Node& node, std::string_view origin,
                                   const std::string& where,
                                   const std::vector<std::string>& backends) {
    if (!node.IsMap()) {
        fail(origin, (where.empty() ? std::string{"a stage"} : where) +
                         ": expected a block of settings (name, role, prompt)");
    }
    // Roles, never backends: the suite owns placement, so one definition
    // serves every suite and machine (the 27d contract).
    for (const std::string_view key : {std::string_view{"backend"}, std::string_view{"model"}}) {
        if (node[std::string{key}].IsDefined()) {
            fail(origin, at_key(where, key) +
                             ": a stage names the role it plays, never a backend -- the "
                             "suite decides which backend plays it (role: one of " +
                             joined(kSymphonyRoles) + ")");
        }
    }
    refuse_unknown_keys(node, origin, where, kSymphonyStageKeys);
    SymphonyStage stage;
    stage.name = raw_scalar(node["name"], origin, at_key(where, "name"));
    if (stage.name.empty()) {
        fail(origin, where + ": a stage needs a name");
    }
    if (!is_symphony_name(stage.name)) {
        fail(origin, at_key(where, "name") + ": '" + stage.name +
                         "' is not a stage name (letters, digits, '_' and '-')");
    }
    if (same_folded(stage.name, "input")) {
        fail(origin, at_key(where, "name") +
                         ": 'input' is the symphony's input, {{input}} -- name the "
                         "stage something else");
    }
    if (has_key(node, "play")) {
        parse_play_stage(node, origin, where, stage);
    } else {
        parse_role_stage(node, origin, where, backends, stage);
    }
    return stage;
}

/// A definition's `stages:`, read into `spec` -- each through the stage
/// parser, then held to the rules across stages.
void parse_symphony_stages(const YAML::Node& stages, std::string_view origin,
                           const std::string& where, const std::vector<std::string>& backends,
                           SymphonySpec& spec) {
    if (!stages.IsDefined() || stages.IsNull() || !stages.IsSequence() || stages.size() == 0) {
        fail(origin, (where.empty() ? std::string{"a symphony"} : where) +
                         ": needs at least one stage under 'stages'");
    }
    std::size_t index = 0;
    for (const YAML::Node& stage : stages) {
        const std::string at = at_key(where, "stages[" + std::to_string(index) + "]");
        SymphonyStage parsed = parse_symphony_stage(stage, origin, at, backends);
        for (const SymphonyStage& earlier : spec.stages) {
            if (same_folded(earlier.name, parsed.name)) {
                fail(origin, at + ".name: '" + parsed.name +
                                 "' names an earlier stage too -- each stage's name is how a "
                                 "later one reads its answer, so each is unique");
            }
        }
        if (parsed.image && !spec.input.image) {
            fail(origin, at + ".image: the stage takes the input's image, and the input takes "
                              "none -- set 'image: true' under input:");
        }
        spec.stages.push_back(std::move(parsed));
        ++index;
    }
}

SymphonySpec parse_symphony_node(const YAML::Node& node, std::string_view origin,
                                 const std::string& where, std::string_view name,
                                 bool name_from_key, const std::vector<std::string>& backends) {
    if (!node.IsDefined() || node.IsNull() || !node.IsMap()) {
        fail(origin, (where.empty() ? std::string{"a symphony"} : where) +
                         ": expected a block of settings (description, input, stages)");
    }
    refuse_unknown_keys(node, origin, where, kSymphonyKeys);
    SymphonySpec spec;
    const std::string written = raw_scalar(node["name"], origin, at_key(where, "name"));
    if (name_from_key && !written.empty() && !same_folded(written, name)) {
        fail(origin, at_key(where, "name") + ": '" + written +
                         "' -- an entry's name is its key ('" + std::string{name} +
                         "'); remove the line");
    }
    spec.name = name_from_key || written.empty() ? std::string{name} : written;
    if (spec.name.empty()) {
        fail(origin, "a symphony needs a name");
    }
    if (!is_symphony_name(spec.name)) {
        fail(origin, at_key(where, "name") + ": '" + spec.name +
                         "' is not a symphony name (letters, digits, '_' and '-')");
    }
    spec.description = raw_scalar(node["description"], origin, at_key(where, "description"));
    if (const YAML::Node input = node["input"]; input.IsDefined() && !input.IsNull()) {
        if (!input.IsMap()) {
            fail(origin, at_key(where, "input") + ": expected a block (description, image)");
        }
        refuse_unknown_keys(input, origin, at_key(where, "input"), kSymphonyInputKeys);
        spec.input.description =
            raw_scalar(input["description"], origin, at_key(where, "input.description"));
        spec.input.image = boolean(input["image"], origin, at_key(where, "input.image"), false);
    }
    parse_symphony_stages(node["stages"], origin, where, backends, spec);
    // The one loop a definition alone shows: playing its own name (27r). The
    // rest wait for a lookup that knows the other definitions -- the load's
    // walk over every entry, the catalog's at create and at play.
    const SymphonyWalk walk = walk_symphony(
        spec,
        [&spec](std::string_view played) {
            return same_folded(played, spec.name) ? &spec : nullptr;
        },
        std::numeric_limits<std::int64_t>::max(), false);
    if (!walk.ok()) {
        fail(origin, where.empty() ? walk.problem : where + ": " + walk.problem);
    }
    return spec;
}

/// `symphony_caps:` (27r): positive whole numbers, an unknown key refused by
/// name.
SymphonyCaps parse_symphony_caps(const YAML::Node& node, std::string_view origin) {
    SymphonyCaps caps;
    if (!node.IsDefined() || node.IsNull()) {
        return caps;
    }
    if (!node.IsMap()) {
        fail(origin, "symphony_caps: expected a mapping (" + joined(kSymphonyCapKeys) + ")");
    }
    refuse_unknown_keys(node, origin, "symphony_caps", kSymphonyCapKeys);
    caps.depth = positive(node["depth"], origin, "symphony_caps.depth");
    caps.stage_calls = positive(node["stage_calls"], origin, "symphony_caps.stage_calls");
    caps.answer_tokens = positive(node["answer_tokens"], origin, "symphony_caps.answer_tokens");
    return caps;
}

}  // namespace

bool CaseInsensitiveLess::operator()(std::string_view lhs, std::string_view rhs) const noexcept {
    return std::lexicographical_compare(lhs.begin(), lhs.end(), rhs.begin(), rhs.end(),
                                        [](char a, char b) noexcept { return fold(a) < fold(b); });
}

std::string_view to_string(BackendType value) noexcept {
    for (const auto& [name, type] : kBackendTypeNames) {
        if (type == value) {
            return name;
        }
    }
    return "unknown";
}

std::optional<BackendType> backend_type_from_string(std::string_view name) noexcept {
    for (const auto& [candidate, type] : kBackendTypeNames) {
        if (candidate == name) {
            return type;
        }
    }
    return std::nullopt;
}

std::string_view to_string(KvCacheType value) noexcept {
    for (const auto& [name, type] : kCacheTypeNames) {
        if (type == value) {
            return name;
        }
    }
    return "unknown";
}

std::optional<KvCacheType> cache_type_from_string(std::string_view name) noexcept {
    for (const auto& [candidate, type] : kCacheTypeNames) {
        if (candidate == name) {
            return type;
        }
    }
    return std::nullopt;
}

bool is_vendor_cli(BackendType type) noexcept {
    switch (type) {
        case BackendType::ClaudeCli:
        case BackendType::CodexCli:
        case BackendType::GeminiCli:
        case BackendType::OllamaCli:
            return true;
        case BackendType::Anthropic:
        case BackendType::OpenAI:
        case BackendType::Google:
        case BackendType::LlamaCpp:
        case BackendType::Mlx:
        case BackendType::Mock:
            return false;
    }
    return false;
}

bool names_its_model(BackendType type) noexcept {
    switch (type) {
        case BackendType::Anthropic:
        case BackendType::OpenAI:
        case BackendType::Google:
        case BackendType::ClaudeCli:
        case BackendType::CodexCli:
        case BackendType::GeminiCli:
        case BackendType::OllamaCli:
        case BackendType::Mock:
            return true;
        case BackendType::LlamaCpp:
        case BackendType::Mlx:
            return false;
    }
    return false;
}

bool takes_adapters(BackendType type) noexcept {
    return type == BackendType::LlamaCpp || type == BackendType::Mlx;
}

std::span<const std::string_view> serve_keys() noexcept {
    static constexpr std::array<std::string_view, 10> keys{
        "bind",    "port",         "allow_remote", "tls",   "tls_cert",
        "tls_key", "devices_only", "openai_door",  "tools", "session_ttl"};
    return keys;
}

std::span<const std::string_view> backend_entry_keys() noexcept {
    return kBackendEntryKeys;
}

std::string_view nearest_backend_key(std::string_view key) {
    std::string_view nearest;
    std::size_t fewest = std::max<std::size_t>(2, key.size() / 4) + 1;
    for (const std::string_view known : kBackendEntryKeys) {
        if (const std::size_t edits = edits_between(key, known); edits < fewest) {
            fewest = edits;
            nearest = known;
        }
    }
    return nearest;
}

std::string_view to_string(AgentToolPolicy policy) noexcept {
    for (const auto& [name, candidate] : kAgentToolPolicyNames) {
        if (candidate == policy) {
            return name;
        }
    }
    return "read-only";
}

std::optional<AgentToolPolicy> agent_tool_policy_from_string(std::string_view name) noexcept {
    for (const auto& [candidate, policy] : kAgentToolPolicyNames) {
        if (candidate == name) {
            return policy;
        }
    }
    return std::nullopt;
}

std::string_view to_string(AgentOutputFormat format) noexcept {
    for (const auto& [name, candidate] : kAgentOutputFormatNames) {
        if (candidate == format) {
            return name;
        }
    }
    return "auto";
}

std::optional<AgentOutputFormat> agent_output_format_from_string(std::string_view name) noexcept {
    for (const auto& [candidate, format] : kAgentOutputFormatNames) {
        if (candidate == name) {
            return format;
        }
    }
    return std::nullopt;
}

std::vector<std::string_view> agent_tool_policy_names() {
    std::vector<std::string_view> out;
    for (const auto& [name, policy] : kAgentToolPolicyNames) {
        out.push_back(name);
    }
    return out;
}

std::vector<std::string_view> agent_output_format_names() {
    std::vector<std::string_view> out;
    for (const auto& [name, format] : kAgentOutputFormatNames) {
        out.push_back(name);
    }
    return out;
}

std::span<const std::string_view> lora_methods() noexcept {
    static constexpr std::array<std::string_view, 2> kMethods{"lora", "qlora"};
    return kMethods;
}

const NamedGraphConfig* Config::find_graph(std::string_view name) const noexcept {
    const CaseInsensitiveLess less;
    for (const auto& [key, graph] : graphs) {
        if (!less(key, name) && !less(name, key)) {
            return &graph;
        }
    }
    return nullptr;
}

std::vector<std::string> Config::graph_names() const {
    std::vector<std::string> names;
    names.reserve(graphs.size());
    for (const auto& [name, unused] : graphs) {
        names.push_back(name);
    }
    return names;
}

const SuiteConfig* Config::find_suite(std::string_view name) const noexcept {
    const auto it = suites.find(name);
    return it == suites.end() ? nullptr : &it->second;
}

std::vector<std::string> Config::suite_names() const {
    std::vector<std::string> names;
    names.reserve(suites.size());
    for (const auto& [name, unused] : suites) {
        names.push_back(name);
    }
    return names;
}

std::span<const std::string_view> suite_role_names() noexcept {
    return kSuiteRoles;
}

std::span<const std::string_view> suite_toolset_names() noexcept {
    return kSuiteToolsets;
}

std::span<const std::string_view> symphony_role_names() noexcept {
    return kSymphonyRoles;
}

bool is_symphony_name(std::string_view name) noexcept {
    // A word YAML reads as a boolean or a null is no name: written plain, it
    // would not read back as the string.
    for (const std::string_view word :
         {"true", "false", "null", "yes", "no", "on", "off", "y", "n"}) {
        if (same_folded(name, word)) {
            return false;
        }
    }
    return !name.empty() && std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-';
    });
}

const SymphonySpec* Config::find_symphony(std::string_view name) const noexcept {
    const auto it = symphonies.find(name);
    return it == symphonies.end() ? nullptr : &it->second;
}

std::span<const std::string_view> consultable_role_names() noexcept {
    return kConsultableRoles;
}

std::span<const std::string_view> consult_cap_names() noexcept {
    return kConsultCaps;
}

std::span<const std::string_view> validate_seam_names() noexcept {
    return kValidateSeams;
}

std::span<const std::string_view> answer_check_names() noexcept {
    return kAnswerChecks;
}

ValidatePolicy validate_policy(const ValidateConfig& validate) {
    ValidatePolicy policy;
    if (validate.verifier.has_value()) {
        policy.verifier = *validate.verifier;
    }
    policy.tool_args = validate.tool_args.value_or(false);
    policy.extraction = validate.extraction.value_or(false);
    policy.answers_always = validate.answers.value_or("request") == "always";
    return policy;
}

ConsultLimits consult_limits(const ConsultCaps& caps) noexcept {
    return ConsultLimits{.per_turn = caps.per_turn.value_or(kConsultsPerTurn),
                         .brief_tokens = caps.brief_tokens.value_or(kConsultBriefTokens),
                         .answer_tokens = caps.answer_tokens.value_or(kConsultAnswerTokens)};
}

const SuiteConfig* active_suite(const Config& config) {
    std::string_view name = config.models.default_suite;
    const std::size_t first = name.find_first_not_of(" \t");
    if (first == std::string_view::npos) {
        return nullptr;
    }
    name = name.substr(first, name.find_last_not_of(" \t") - first + 1);
    return config.find_suite(name);
}

MemberPins suite_pins(const Config& config, std::string_view backend) {
    MemberPins pins;
    const SuiteConfig* suite = active_suite(config);
    if (suite == nullptr || backend.empty()) {
        return pins;
    }
    // Every member naming the backend contributes its knobs; the load refused
    // two that disagree, so taking the first set of each is taking the one.
    for (const auto& [role, member] : suite->members) {
        if (!same_folded(member.backend, backend)) {
            continue;
        }
        if (!pins.context_size.has_value()) {
            pins.context_size = member.context_size;
        }
        if (!pins.toolset.has_value()) {
            pins.toolset = member.toolset;
        }
    }
    return pins;
}

std::vector<SuiteBackend> suite_backends(const SuiteConfig& suite) {
    std::vector<SuiteBackend> out;
    for (const std::string_view role : suite_role_names()) {
        const auto member = suite.members.find(role);
        if (member == suite.members.end() || member->second.backend.empty()) {
            continue;
        }
        const auto seen = std::ranges::find_if(out, [&member](const SuiteBackend& backend) {
            return same_folded(backend.backend, member->second.backend);
        });
        if (seen != out.end()) {
            seen->roles.emplace_back(role);
            continue;
        }
        out.push_back(
            SuiteBackend{.backend = member->second.backend, .roles = {std::string{role}}});
    }
    return out;
}

BackendConfig backend_as_run(const Config& config, std::string_view name) {
    const BackendConfig* entry = config.find_backend(name);
    BackendConfig run = entry != nullptr ? *entry : BackendConfig{};
    if (const std::optional<std::int64_t> window = suite_pins(config, name).context_size;
        window.has_value()) {
        run.context_size = window;
    }
    return run;
}

const AgentConfig* Config::find_agent(std::string_view name) const noexcept {
    const auto it = agents.find(name);
    return it == agents.end() ? nullptr : &it->second;
}

std::vector<std::string> Config::agent_names() const {
    std::vector<std::string> names;
    names.reserve(agents.size());
    for (const auto& [name, unused] : agents) {
        names.push_back(name);
    }
    return names;
}

std::span<const std::string_view> backend_type_names() noexcept {
    static const std::array<std::string_view, kBackendTypeNames.size()> names = [] {
        std::array<std::string_view, kBackendTypeNames.size()> out{};
        for (std::size_t i = 0; i < kBackendTypeNames.size(); ++i) {
            out[i] = kBackendTypeNames[i].first;
        }
        return out;
    }();
    return names;
}

const McpServerConfig* Config::find_mcp_server(std::string_view name) const noexcept {
    const auto it = mcp_servers.find(name);
    return it == mcp_servers.end() ? nullptr : &it->second;
}

const ReviewTargetConfig* Config::find_review_target(std::string_view name) const noexcept {
    const auto it = review_targets.find(name);
    return it == review_targets.end() ? nullptr : &it->second;
}

std::vector<std::string> Config::mcp_server_names() const {
    std::vector<std::string> names;
    names.reserve(mcp_servers.size());
    for (const auto& [name, unused] : mcp_servers) {
        names.push_back(name);
    }
    return names;
}

std::string expand_env_and_home(std::string_view input) {
    std::string expanded = expand_env(input);
    if (expanded == "~" || expanded.starts_with("~/")) {
        if (const std::optional<std::string> home = platform::home_directory(); home.has_value()) {
            return *home + expanded.substr(1);
        }
    }
    return expanded;
}

std::string_view to_string(PermissionLevel level) noexcept {
    switch (level) {
        case PermissionLevel::Ask:
            return "ask";
        case PermissionLevel::Allow:
            return "allow";
        case PermissionLevel::Deny:
            return "deny";
    }
    return "ask";
}

std::optional<PermissionLevel> permission_level_from_string(std::string_view name) noexcept {
    if (name == "ask") {
        return PermissionLevel::Ask;
    }
    if (name == "allow") {
        return PermissionLevel::Allow;
    }
    if (name == "deny") {
        return PermissionLevel::Deny;
    }
    return std::nullopt;
}

std::string_view to_string(ThinkingDisplay display) noexcept {
    return display == ThinkingDisplay::Raw ? "raw" : "summary";
}

std::optional<ThinkingDisplay> thinking_display_from_string(std::string_view text) noexcept {
    if (text == "summary") {
        return ThinkingDisplay::Summary;
    }
    if (text == "raw") {
        return ThinkingDisplay::Raw;
    }
    return std::nullopt;
}

std::string_view to_string(AttachmentGraphMethod method) noexcept {
    switch (method) {
        case AttachmentGraphMethod::Code:
            return "code";
        case AttachmentGraphMethod::Off:
            return "off";
    }
    return "code";
}

std::optional<AttachmentGraphMethod> attachment_graph_method_from_string(
    std::string_view name) noexcept {
    for (const AttachmentGraphMethod method :
         {AttachmentGraphMethod::Code, AttachmentGraphMethod::Off}) {
        if (name == to_string(method)) {
            return method;
        }
    }
    return std::nullopt;
}

std::vector<std::string_view> attachment_graph_method_names() {
    return {to_string(AttachmentGraphMethod::Code), to_string(AttachmentGraphMethod::Off)};
}

std::string attachment_graph_values_message(std::string_view label, std::string_view got) {
    std::string accepted;
    for (const std::string_view name : attachment_graph_method_names()) {
        accepted += (accepted.empty() ? "" : ", ") + std::string{name};
    }
    return (label.empty() ? std::string{} : std::string{label} + ": ") + "unknown value '" +
           std::string{got} + "' (accepted: " + accepted + ")";
}

PermissionLevel PermissionsConfig::level(std::string_view tool) const noexcept {
    const auto it = levels.find(tool);
    return it == levels.end() ? PermissionLevel::Ask : it->second;
}

std::string KnowledgeConfig::collection() const {
    return db.empty() ? std::string{kDefaultCollection} : db;
}

bool ToolsConfig::is_disabled(std::string_view toolset) const noexcept {
    for (const std::string& name : disabled) {
        if (name == toolset) {
            return true;
        }
    }
    return false;
}

std::string_view to_string(StatusMode value) noexcept {
    for (const auto& [name, mode] : kStatusModeNames) {
        if (mode == value) {
            return name;
        }
    }
    return "line";
}

std::optional<StatusMode> status_mode_from_string(std::string_view name) noexcept {
    for (const auto& [candidate, mode] : kStatusModeNames) {
        if (candidate == name) {
            return mode;
        }
    }
    return std::nullopt;
}

const BackendConfig* Config::find_backend(std::string_view name) const noexcept {
    const auto it = backends.find(name);
    return it == backends.end() ? nullptr : &it->second;
}

std::vector<std::string> Config::backend_names() const {
    std::vector<std::string> names;
    names.reserve(backends.size());
    for (const auto& [name, unused] : backends) {
        names.push_back(name);
    }
    return names;
}

const EmbeddingConfig* Config::find_embedding(std::string_view name) const noexcept {
    const auto it = embeddings.find(name);
    return it == embeddings.end() ? nullptr : &it->second;
}

std::vector<std::string> Config::embedding_names() const {
    std::vector<std::string> names;
    names.reserve(embeddings.size());
    for (const auto& [name, unused] : embeddings) {
        names.push_back(name);
    }
    return names;
}

std::string expand_env(std::string_view input) {
    std::string out;
    out.reserve(input.size());

    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] != '$') {
            out.push_back(input[i]);
            continue;
        }
        // "$$" is a literal '$' -- the escape hatch for a value that really
        // does contain one.
        if (i + 1 < input.size() && input[i + 1] == '$') {
            out.push_back('$');
            ++i;
            continue;
        }
        if (i + 1 >= input.size() || input[i + 1] != '{') {
            out.push_back('$');
            continue;
        }
        const std::size_t close = input.find('}', i + 2);
        if (close == std::string_view::npos) {
            // Unterminated: pass through untouched rather than guessing where
            // the name ends.
            out.push_back('$');
            continue;
        }
        const std::string name{input.substr(i + 2, close - (i + 2))};
        // An undefined variable expands to empty, not an error: a config
        // naming ${ANTHROPIC_API_KEY} must still load on a machine with no
        // key. "Local by default, cloud by choice."
        if (const char* value = std::getenv(name.c_str()); value != nullptr) {
            out += value;
        }
        i = close;
    }

    return out;
}

namespace {

/// A JSONC value as the node the typed walk reads (28i): one walk, one set of
/// rules, whichever format the file is in. A number keeps the token the file
/// spells, so a value reads exactly as its YAML twin did.
YAML::Node yaml_node_of(const jsonc::Value& value, std::string_view text) {
    switch (value.kind) {
        case jsonc::Kind::Object: {
            YAML::Node map{YAML::NodeType::Map};
            for (std::size_t i = 0; i < value.keys.size(); ++i) {
                map.force_insert(value.keys[i], yaml_node_of(value.children[i], text));
            }
            return map;
        }
        case jsonc::Kind::Array: {
            YAML::Node list{YAML::NodeType::Sequence};
            for (const jsonc::Value& item : value.children) {
                list.push_back(yaml_node_of(item, text));
            }
            return list;
        }
        case jsonc::Kind::String:
            return YAML::Node{jsonc::to_json(value, text).get<std::string>()};
        case jsonc::Kind::Number:
        case jsonc::Kind::Boolean:
            return YAML::Node{std::string{text.substr(value.begin, value.end - value.begin)}};
        case jsonc::Kind::Null:
            break;
    }
    return YAML::Node{YAML::NodeType::Null};
}

}  // namespace

std::map<std::string, std::string> api_key_references(std::string_view content) {
    std::map<std::string, std::string> out;
    YAML::Node root;
    try {
        if (jsonc::looks_like_jsonc(content)) {
            if (const std::optional<jsonc::Value> value = jsonc::parse_document(content)) {
                root = yaml_node_of(*value, content);
            }
        } else {
            root = YAML::Load(std::string{content});
        }
    } catch (const std::exception&) {
        return out;
    }
    if (!root.IsMap()) {
        return out;
    }
    const YAML::Node backends = root["backends"];
    if (!backends.IsDefined() || !backends.IsMap()) {
        return out;
    }
    for (const auto& entry : backends) {
        if (!entry.second.IsMap()) {
            continue;
        }
        const YAML::Node key = entry.second["api_key"];
        if (!key.IsDefined() || !key.IsScalar()) {
            continue;
        }
        // The text as written, never expanded: only a whole `${VAR}`
        // reference names a variable, and only the name leaves here.
        const std::string& written = key.Scalar();
        if (written.size() > 3 && written.starts_with("${") && written.ends_with("}") &&
            written.find_first_of("${}", 2) == written.size() - 1) {
            out.emplace(entry.first.Scalar(), written.substr(2, written.size() - 3));
        }
    }
    return out;
}

Config parse_config(std::string_view content, std::string_view origin) {
    YAML::Node root;
    if (jsonc::looks_like_jsonc(content)) {
        try {
            if (const std::optional<jsonc::Value> value = jsonc::parse_document(content)) {
                root = yaml_node_of(*value, content);
            }
        } catch (const jsonc::JsoncError& e) {
            fail(origin, std::string{"not valid JSON: "} + e.what());
        }
    } else {
        try {
            root = YAML::Load(std::string{content});
        } catch (const YAML::Exception& e) {
            fail(origin, std::string{"not valid YAML: "} + e.what());
        }
    }

    Config config;

    // An empty file is a valid config: zero backends, zero models. A fresh
    // install with no keys and no models must load and pass `apogee check`.
    if (!root.IsDefined() || root.IsNull()) {
        return config;
    }
    if (!root.IsMap()) {
        fail(origin, "expected a mapping at the top level");
    }

    if (const YAML::Node backends = root["backends"]; backends.IsDefined() && !backends.IsNull()) {
        if (!backends.IsMap()) {
            fail(origin, "backends: expected a mapping of name -> settings");
        }
        for (const auto& entry : backends) {
            const std::string name = entry.first.Scalar();
            if (name.empty()) {
                fail(origin, "backends: an entry has an empty name");
            }
            BackendConfig backend = parse_backend(entry.second, origin, name);
            const auto [it, inserted] = config.backends.emplace(name, std::move(backend));
            if (!inserted) {
                // Reached only when two keys fold to the same name. Name both
                // rather than silently merging them.
                fail(origin, "backends: '" + name + "' collides with '" + it->first +
                                 "' -- backend names are compared case-insensitively, so these "
                                 "would be the same backend; rename one");
            }
        }
    }

    if (const YAML::Node models = root["models"]; models.IsDefined() && !models.IsNull()) {
        if (!models.IsMap()) {
            fail(origin, "models: expected a mapping");
        }
        config.models.default_backend = scalar(models["default"], origin, "models.default");
        config.models.default_embedding =
            scalar(models["default_embedding"], origin, "models.default_embedding");
        config.models.default_extraction =
            scalar(models["default_extraction"], origin, "models.default_extraction");
        config.models.default_vision =
            scalar(models["default_vision"], origin, "models.default_vision");
        config.models.default_transcription =
            scalar(models["default_transcription"], origin, "models.default_transcription");
        config.models.default_utility =
            scalar(models["default_utility"], origin, "models.default_utility");
        config.models.default_suite =
            scalar(models["default_suite"], origin, "models.default_suite");
        config.models.default_video =
            scalar(models["default_video"], origin, "models.default_video");
    }

    if (const YAML::Node paths = root["paths"]; paths.IsDefined() && !paths.IsNull()) {
        if (!paths.IsMap()) {
            fail(origin, "paths: expected a mapping");
        }
        config.paths.gguf_dir = scalar(paths["gguf_dir"], origin, "paths.gguf_dir");
        config.paths.hf_dir = scalar(paths["hf_dir"], origin, "paths.hf_dir");
        config.paths.mcp_dir = scalar(paths["mcp_dir"], origin, "paths.mcp_dir");
        config.paths.embeddings_dir =
            scalar(paths["embeddings_dir"], origin, "paths.embeddings_dir");
    }

    if (const YAML::Node embeddings = root["embeddings"];
        embeddings.IsDefined() && !embeddings.IsNull()) {
        if (!embeddings.IsMap()) {
            fail(origin, "embeddings: expected a mapping of collection name -> settings");
        }
        for (const auto& entry : embeddings) {
            const std::string name = entry.first.Scalar();
            if (name.empty()) {
                fail(origin, "embeddings: an entry has an empty name");
            }
            const std::string where = "embeddings." + name;
            const YAML::Node node = entry.second;
            EmbeddingConfig collection;
            if (node.IsDefined() && !node.IsNull()) {
                if (!node.IsMap()) {
                    fail(origin, where + ": expected a mapping of settings");
                }
                collection.chunk_size = integer(node["chunk_size"], origin, where + ".chunk_size");
                collection.chunk_overlap =
                    integer(node["chunk_overlap"], origin, where + ".chunk_overlap");
                collection.description =
                    scalar(node["description"], origin, where + ".description");
                collection.backend = scalar(node["backend"], origin, where + ".backend");
                collection.retriever = scalar(node["retriever"], origin, where + ".retriever");
                collection.rerank = scalar(node["rerank"], origin, where + ".rerank");
                // The refresh a host may run (58d), each name once.
                for (std::string& call :
                     string_list(node["mcp_serve"], origin, where + ".mcp_serve", false)) {
                    if (std::ranges::find(collection.mcp_serve, call) ==
                        collection.mcp_serve.end()) {
                        collection.mcp_serve.push_back(std::move(call));
                    }
                }
                if (const std::string refusal = mcp_serve_collection_refusal(collection.mcp_serve);
                    !refusal.empty()) {
                    fail(origin, where + ".mcp_serve: " + refusal);
                }
                if (const YAML::Node graph = node["graph"]; graph.IsDefined() && !graph.IsNull()) {
                    if (!graph.IsMap()) {
                        fail(origin, where + ".graph: expected a mapping");
                    }
                    collection.graph.enabled =
                        boolean(graph["enabled"], origin, where + ".graph.enabled", false);
                    collection.graph.extract_backend =
                        scalar(graph["extract_backend"], origin, where + ".graph.extract_backend");
                    // Validated here rather than at the point of use: an
                    // out-of-range depth would otherwise be clamped silently
                    // on every turn, and a config that says 3 means it.
                    if (const std::optional<std::int64_t> hops =
                            integer(graph["hops"], origin, where + ".graph.hops");
                        hops.has_value()) {
                        if (*hops < 1 || *hops > 2) {
                            fail(origin, where + ".graph.hops: " + std::to_string(*hops) +
                                             " is out of range (1 or 2)");
                        }
                        collection.graph.hops = static_cast<int>(*hops);
                    }
                    if (const std::optional<std::int64_t> max_entities =
                            integer(graph["max_entities"], origin, where + ".graph.max_entities");
                        max_entities.has_value()) {
                        if (*max_entities < 1) {
                            fail(origin, where + ".graph.max_entities: must be at least 1");
                        }
                        collection.graph.max_entities = static_cast<int>(*max_entities);
                    }
                }
            }
            const auto [it, inserted] = config.embeddings.emplace(name, std::move(collection));
            if (!inserted) {
                // The same rule as backends, for the same reason: a collection
                // is addressed by name, and two names that fold together would
                // be the same file on a case-insensitive filesystem.
                fail(origin, "embeddings: '" + name + "' collides with '" + it->first +
                                 "' -- collection names are compared case-insensitively, so "
                                 "these would be the same collection; rename one");
            }
        }
    }

    if (const YAML::Node auto_rag = root["auto_rag"]; auto_rag.IsDefined() && !auto_rag.IsNull()) {
        config.auto_rag = scalar(auto_rag, origin, "auto_rag");
    }

    if (const YAML::Node permissions = root["permissions"];
        permissions.IsDefined() && !permissions.IsNull()) {
        if (!permissions.IsMap()) {
            fail(origin, "permissions: expected a mapping of tool name -> ask | allow | deny");
        }
        for (const auto& entry : permissions) {
            const std::string tool = entry.first.Scalar();
            if (tool.empty()) {
                fail(origin, "permissions: an entry has an empty tool name");
            }
            const std::string value = scalar(entry.second, origin, "permissions." + tool);
            const std::optional<PermissionLevel> level = permission_level_from_string(value);
            if (!level.has_value()) {
                fail(origin, "permissions." + tool + ": '" + value +
                                 "' is not a permission level (accepted: ask, allow, deny)");
            }
            config.permissions.levels[tool] = *level;
        }
    }

    if (const YAML::Node targets = root["review"]; targets.IsDefined() && !targets.IsNull()) {
        if (!targets.IsMap()) {
            fail(origin, "review: expected a mapping of target name -> settings");
        }
        for (const auto& entry : targets) {
            const std::string name = entry.first.Scalar();
            const std::string where = "review." + name;
            const YAML::Node node = entry.second;
            if (name.empty()) {
                fail(origin, "review: a target has an empty name");
            }
            if (!node.IsMap()) {
                fail(origin,
                     where + ": expected a mapping of settings (repo or owner, forge, ...)");
            }
            ReviewTargetConfig target;
            for (const auto& field : node) {
                const std::string key = field.first.Scalar();
                static const std::set<std::string> known{
                    "forge", "host", "repo", "owner", "skills", "post", "drafts", "model", "cli"};
                if (!known.contains(key)) {
                    fail(origin, where + ": unknown key '" + key +
                                     "' (a target's are repo or owner, forge, host, skills, post, "
                                     "drafts, model, cli)");
                }
            }
            const auto text = [&](const char* key) {
                const YAML::Node value = node[key];
                return value.IsDefined() && !value.IsNull()
                           ? scalar(value, origin, where + "." + key)
                           : std::string{};
            };
            const auto flag = [&](const char* key) {
                const std::string value = text(key);
                if (value.empty() || value == "false") {
                    return false;
                }
                if (value != "true") {
                    fail(origin, where + "." + key + ": '" + value + "' is not true or false");
                }
                return true;
            };
            if (const std::string forge = text("forge"); !forge.empty()) {
                if (forge != "github" && forge != "gitlab") {
                    fail(origin, where + ".forge: '" + forge + "' is not github or gitlab");
                }
                target.forge = forge;
            }
            target.host = text("host");
            target.repo = text("repo");
            target.owner = text("owner");
            if (target.repo.empty() == target.owner.empty()) {
                fail(origin, where +
                                 ": set exactly one of repo (a repository) and owner (whose "
                                 "repositories are swept)");
            }
            const auto segments = [](const std::string& path) {
                std::size_t count = 0;
                std::size_t start = 0;
                while (start <= path.size()) {
                    const std::size_t slash = path.find('/', start);
                    const std::string piece = path.substr(
                        start, slash == std::string::npos ? std::string::npos : slash - start);
                    if (piece.empty() || piece == "." || piece == ".." ||
                        piece.find_first_not_of(
                            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
                            "0123456789._-") != std::string::npos) {
                        return std::size_t{0};
                    }
                    ++count;
                    if (slash == std::string::npos) {
                        break;
                    }
                    start = slash + 1;
                }
                return count;
            };
            if (!target.repo.empty()) {
                const std::size_t parts = segments(target.repo);
                if (target.forge == "github" ? parts != 2 : parts < 2) {
                    fail(origin, where + ".repo: '" + target.repo + "' is not " +
                                     (target.forge == "github" ? "owner/repo" : "group/project"));
                }
            }
            if (!target.owner.empty()) {
                const std::size_t parts = segments(target.owner);
                if (target.forge == "github" ? parts != 1 : parts < 1) {
                    fail(origin, where + ".owner: '" + target.owner + "' is not " +
                                     (target.forge == "github" ? "an organization or a user"
                                                               : "a group or a user"));
                }
            }
            target.skills = string_list(node["skills"], origin, where + ".skills", false);
            target.post = flag("post");
            target.drafts = flag("drafts");
            target.model = text("model");
            target.cli = expand_env_and_home(text("cli"));
            const auto [it, inserted] = config.review_targets.emplace(name, std::move(target));
            if (!inserted) {
                fail(origin, "review: '" + name + "' collides with '" + it->first +
                                 "' -- target names are compared case-insensitively; rename one");
            }
        }
    }

    if (const YAML::Node servers = root["mcp_servers"]; servers.IsDefined() && !servers.IsNull()) {
        if (!servers.IsMap()) {
            fail(origin, "mcp_servers: expected a mapping of server name -> settings");
        }
        for (const auto& entry : servers) {
            const std::string name = entry.first.Scalar();
            if (name.empty()) {
                fail(origin, "mcp_servers: an entry has an empty name");
            }
            const std::string where = "mcp_servers." + name;
            const YAML::Node node = entry.second;
            McpServerConfig server;
            if (node.IsDefined() && !node.IsNull()) {
                if (!node.IsMap()) {
                    fail(origin, where + ": expected a mapping of settings");
                }
                server.command =
                    expand_env_and_home(scalar(node["command"], origin, where + ".command"));
                for (const char* list : {"args", "env"}) {
                    const YAML::Node items = node[list];
                    if (!items.IsDefined() || items.IsNull()) {
                        continue;
                    }
                    if (!items.IsSequence()) {
                        fail(origin, where + "." + list + ": expected a list of strings");
                    }
                    std::vector<std::string>& target =
                        std::string{list} == "args" ? server.args : server.env;
                    for (const YAML::Node& item : items) {
                        target.push_back(
                            expand_env_and_home(scalar(item, origin, where + "." + list + "[]")));
                    }
                }
                if (const YAML::Node enabled = node["enabled"];
                    enabled.IsDefined() && !enabled.IsNull()) {
                    const std::string value = scalar(enabled, origin, where + ".enabled");
                    if (value == "true") {
                        server.enabled = true;
                    } else if (value == "false") {
                        server.enabled = false;
                    } else {
                        fail(origin, where + ".enabled: '" + value + "' is not true or false");
                    }
                }
            }
            const auto [it, inserted] = config.mcp_servers.emplace(name, std::move(server));
            if (!inserted) {
                fail(origin, "mcp_servers: '" + name + "' collides with '" + it->first +
                                 "' -- server names are compared case-insensitively, so these "
                                 "would be the same server; rename one");
            }
        }
    }

    if (const YAML::Node agents = root["agents"]; agents.IsDefined() && !agents.IsNull()) {
        if (!agents.IsMap()) {
            fail(origin, "agents: expected a mapping of agent name -> settings");
        }
        for (const auto& entry : agents) {
            const std::string name = entry.first.Scalar();
            if (name.empty()) {
                fail(origin, "agents: an entry has an empty name");
            }
            AgentConfig agent = parse_agent(entry.second, origin, name);
            const auto [it, inserted] = config.agents.emplace(name, std::move(agent));
            if (!inserted) {
                fail(origin, "agents: '" + name + "' collides with '" + it->first +
                                 "' -- agent names are compared case-insensitively, so these "
                                 "would be the same agent; rename one");
            }
        }
    }

    if (const YAML::Node graphs = root["graphs"]; graphs.IsDefined() && !graphs.IsNull()) {
        if (!graphs.IsMap()) {
            fail(origin, "graphs: expected a mapping of graph name -> settings");
        }
        for (const auto& entry : graphs) {
            const std::string name = entry.first.Scalar();
            if (name.empty()) {
                fail(origin, "graphs: an entry has an empty name");
            }
            const std::string where = "graphs." + name;
            const YAML::Node node = entry.second;
            NamedGraphConfig graph;
            if (node.IsDefined() && !node.IsNull()) {
                if (!node.IsMap()) {
                    fail(origin, where + ": expected a mapping of settings");
                }
                graph.collections =
                    string_list(node["collections"], origin, where + ".collections", false);
                graph.sources = string_list(node["sources"], origin, where + ".sources", true);
                graph.languages =
                    string_list(node["languages"], origin, where + ".languages", false);
                graph.extract_backend =
                    scalar(node["extract_backend"], origin, where + ".extract_backend");
                if (const std::optional<std::int64_t> hops =
                        integer(node["hops"], origin, where + ".hops");
                    hops.has_value()) {
                    if (*hops < 1 || *hops > 2) {
                        fail(origin, where + ".hops: " + std::to_string(*hops) +
                                         " is out of range (1 or 2)");
                    }
                    graph.hops = static_cast<int>(*hops);
                }
                if (const std::optional<std::int64_t> max_entities =
                        integer(node["max_entities"], origin, where + ".max_entities");
                    max_entities.has_value()) {
                    if (*max_entities < 1) {
                        fail(origin, where + ".max_entities: must be at least 1");
                    }
                    graph.max_entities = static_cast<int>(*max_entities);
                }
                // The refresh a host may run (58d), each name once.
                for (std::string& call :
                     string_list(node["mcp_serve"], origin, where + ".mcp_serve", false)) {
                    if (std::ranges::find(graph.mcp_serve, call) == graph.mcp_serve.end()) {
                        graph.mcp_serve.push_back(std::move(call));
                    }
                }
                if (const std::string refusal = mcp_serve_graph_refusal(graph.mcp_serve);
                    !refusal.empty()) {
                    fail(origin, where + ".mcp_serve: " + refusal);
                }
            }
            if (config.find_graph(name) != nullptr) {
                fail(origin, "graphs: '" + name +
                                 "' collides with an earlier entry -- graph names are compared "
                                 "case-insensitively, so these would be the same graph; rename "
                                 "one");
            }
            config.graphs.emplace_back(name, std::move(graph));
        }
    }

    if (const YAML::Node suites = root["suites"]; suites.IsDefined() && !suites.IsNull()) {
        if (!suites.IsMap()) {
            fail(origin, "suites: expected a mapping of suite name -> members");
        }
        for (const auto& entry : suites) {
            const std::string name = entry.first.Scalar();
            if (name.empty()) {
                fail(origin, "suites: an entry has an empty name");
            }
            if (same_folded(name, kSuiteOff)) {
                fail(origin, "suites: '" + name + "' is reserved -- '/suite " +
                                 std::string{kSuiteOff} + "' means no suite; rename it");
            }
            SuiteConfig suite = parse_suite(entry.second, origin, name);
            const auto [it, inserted] = config.suites.emplace(name, std::move(suite));
            if (!inserted) {
                fail(origin, "suites: '" + name + "' collides with '" + it->first +
                                 "' -- suite names are compared case-insensitively, so these "
                                 "would be the same suite; rename one");
            }
        }
    }
    if (const YAML::Node symphonies = root["symphonies"];
        symphonies.IsDefined() && !symphonies.IsNull()) {
        if (!symphonies.IsMap()) {
            fail(origin, "symphonies: expected a mapping of symphony name -> definition");
        }
        // A stage naming a backend is refused by name, so the parser is told
        // which names are backends.
        const std::vector<std::string> backends = config.backend_names();
        for (const auto& entry : symphonies) {
            const std::string name = entry.first.Scalar();
            if (name.empty()) {
                fail(origin, "symphonies: an entry has an empty name");
            }
            SymphonySpec spec = parse_symphony_node(entry.second, origin, "symphonies." + name,
                                                    name, true, backends);
            const auto [it, inserted] = config.symphonies.emplace(name, std::move(spec));
            if (!inserted) {
                fail(origin, "symphonies: '" + name + "' collides with '" + it->first +
                                 "' -- symphony names are compared case-insensitively, so these "
                                 "would be the same symphony; rename one");
            }
        }
    }
    config.symphony_caps = parse_symphony_caps(root["symphony_caps"], origin);
    // The entries walked against each other (27r): a loop among them, or a
    // nesting past the cap, fails the load like a bad suite -- never found at
    // play time. A name no entry defines is a starter's or a spec file's,
    // walked again by the catalog that knows it.
    for (const auto& [name, spec] : config.symphonies) {
        const SymphonyWalk walk = walk_symphony(
            spec, [&config](std::string_view played) { return config.find_symphony(played); },
            config.symphony_caps.max_depth(), false);
        if (!walk.ok()) {
            fail(origin, "symphonies." + name + ": " + walk.problem);
        }
    }

    // A default suite that names nothing would run every command on the
    // global pointers without a word -- the typo is said where it is made.
    if (const std::string& wanted = config.models.default_suite;
        wanted.find_first_not_of(" \t") != std::string::npos && active_suite(config) == nullptr) {
        const std::vector<std::string> known = config.suite_names();
        std::string listed;
        for (const std::string& name : known) {
            listed += listed.empty() ? "" : ", ";
            listed += name;
        }
        fail(origin, "models.default_suite: no suite named '" + wanted + "' under suites:" +
                         (known.empty() ? " (none is configured -- '" + harness::printed_program() +
                                              " config add-suite')"
                                        : " (configured: " + listed + ")"));
    }

    if (const YAML::Node tools = root["tools"]; tools.IsDefined() && !tools.IsNull()) {
        if (!tools.IsMap()) {
            fail(origin, "tools: expected a mapping");
        }
        config.tools.fs_root = scalar(tools["fs_root"], origin, "tools.fs_root");
        if (const YAML::Node disabled = tools["disabled"];
            disabled.IsDefined() && !disabled.IsNull()) {
            if (!disabled.IsSequence()) {
                fail(origin, "tools.disabled: expected a list of toolset names");
            }
            for (const YAML::Node& item : disabled) {
                config.tools.disabled.push_back(scalar(item, origin, "tools.disabled[]"));
            }
        }
        // Kept as written. An entry that is not a bare host matches nothing
        // (harness/host.h) and `check` names it; refusing the whole config
        // over one pasted URL would take every other command down with it.
        if (const YAML::Node hosts = tools["allowed_hosts"]; hosts.IsDefined() && !hosts.IsNull()) {
            if (!hosts.IsSequence()) {
                fail(origin, "tools.allowed_hosts: expected a list of host names");
            }
            for (const YAML::Node& item : hosts) {
                config.tools.allowed_hosts.push_back(scalar(item, origin, "tools.allowed_hosts[]"));
            }
        }
        if (const YAML::Node search = tools["search"]; search.IsDefined() && !search.IsNull()) {
            if (!search.IsMap()) {
                fail(origin, "tools.search: expected a mapping with provider and url");
            }
            config.tools.search.provider =
                scalar(search["provider"], origin, "tools.search.provider");
            config.tools.search.url = scalar(search["url"], origin, "tools.search.url");
            if (const std::optional<std::int64_t> results =
                    integer(search["results"], origin, "tools.search.results");
                results.has_value()) {
                if (*results < 1 || *results > 20) {
                    fail(origin,
                         "tools.search.results: expected 1 to 20, got " + std::to_string(*results));
                }
                config.tools.search.results = static_cast<int>(*results);
            }
        }
    }

    if (const YAML::Node ui = root["ui"]; ui.IsDefined() && !ui.IsNull()) {
        if (!ui.IsMap()) {
            fail(origin, "ui: expected a mapping");
        }
        config.ui.markdown = boolean(ui["markdown"], origin, "ui.markdown", true);
        // A word outside the two is refused naming them -- never read as the
        // default (43).
        if (const std::string display =
                scalar(ui["thinking_display"], origin, "ui.thinking_display");
            !display.empty()) {
            const std::optional<ThinkingDisplay> parsed = thinking_display_from_string(display);
            if (!parsed.has_value()) {
                fail(origin, "ui.thinking_display: unknown value '" + display +
                                 "' (accepted: summary, raw)");
            }
            config.ui.thinking_display = *parsed;
        }
    }

    if (const YAML::Node knowledge = root["knowledge"];
        knowledge.IsDefined() && !knowledge.IsNull()) {
        if (!knowledge.IsMap()) {
            fail(origin, "knowledge: expected a mapping");
        }
        config.knowledge.auto_capture =
            boolean(knowledge["auto_capture"], origin, "knowledge.auto_capture", false);
        config.knowledge.db = scalar(knowledge["db"], origin, "knowledge.db");
        if (config.knowledge.db.find("..") != std::string::npos ||
            config.knowledge.db.find('/') != std::string::npos ||
            config.knowledge.db.find('\\') != std::string::npos) {
            // A collection is NAMED, not pathed -- the rule `embed` applies,
            // caught here rather than at the first capture.
            fail(origin,
                 "knowledge.db: '" + config.knowledge.db + "' is not a plain collection name");
        }
    }

    if (const YAML::Node memory = root["memory"]; memory.IsDefined() && !memory.IsNull()) {
        if (!memory.IsMap()) {
            fail(origin, "memory: expected a mapping");
        }
        config.memory.recall = boolean(memory["recall"], origin, "memory.recall", true);
    }

    if (const YAML::Node update = root["update"]; update.IsDefined() && !update.IsNull()) {
        if (!update.IsMap()) {
            fail(origin, "update: expected a mapping");
        }
        config.update.check = boolean(update["check"], origin, "update.check", true);
    }

    if (const YAML::Node audit = root["audit"]; audit.IsDefined() && !audit.IsNull()) {
        if (!audit.IsMap()) {
            fail(origin, "audit: expected a mapping");
        }
        if (const std::optional<std::int64_t> days =
                integer(audit["keep_days"], origin, "audit.keep_days");
            days.has_value()) {
            if (*days < kAuditKeepDaysMin || *days > kAuditKeepDaysMax) {
                fail(origin, "audit.keep_days: expected " + std::to_string(kAuditKeepDaysMin) +
                                 " to " + std::to_string(kAuditKeepDaysMax) + ", got " +
                                 std::to_string(*days));
            }
            config.audit.keep_days = static_cast<int>(*days);
        }
    }

    if (const YAML::Node tasks = root["tasks"]; tasks.IsDefined() && !tasks.IsNull()) {
        if (!tasks.IsMap()) {
            fail(origin, "tasks: expected a mapping");
        }
        const auto bounded = [&](const char* key, int low, int high, int& into) {
            const std::string where = std::string{"tasks."} + key;
            if (const std::optional<std::int64_t> value = integer(tasks[key], origin, where);
                value.has_value()) {
                if (*value < low || *value > high) {
                    fail(origin, where + ": expected " + std::to_string(low) + " to " +
                                     std::to_string(high) + ", got " + std::to_string(*value));
                }
                into = static_cast<int>(*value);
            }
        };
        bounded("owner_slots", 1, kTaskSlotsMax, config.tasks.owner_slots);
        bounded("member_slots", 0, kMemberSlotsMax, config.tasks.member_slots);
        bounded("per_member", 1, kTaskSlotsMax, config.tasks.per_member);
        bounded("queue_per_member", 0, kQueuePerMemberMax, config.tasks.queue_per_member);
    }

    if (const YAML::Node usage = root["usage"]; usage.IsDefined() && !usage.IsNull()) {
        if (!usage.IsMap()) {
            fail(origin, "usage: expected a mapping");
        }
        if (const std::string currency = scalar(usage["currency"], origin, "usage.currency");
            !currency.empty()) {
            config.usage.currency = currency;
        }
    }

    // How clients connect to `serve` (62c), and the identity it presents
    // in place of its self-signed one (59a). A bad value is recorded, never
    // fatal: only `serve` acts on the section. One certificate without the
    // other is refused by `serve`, not here: `config set` writes them one at
    // a time.
    if (const YAML::Node serve = root["serve"]; serve.IsDefined() && !serve.IsNull()) {
        config.serve = parse_serve(serve, origin);
    }

    // The method an attach takes when nothing on the line says (27p). A word
    // outside the set is refused naming it -- never read as the default.
    if (const YAML::Node attachments = root["attachments"];
        attachments.IsDefined() && !attachments.IsNull()) {
        if (!attachments.IsMap()) {
            fail(origin, "attachments: expected a mapping");
        }
        if (const std::string graph = scalar(attachments["graph"], origin, "attachments.graph");
            !graph.empty()) {
            config.attachments.graph = attachment_graph_method_from_string(graph);
            if (!config.attachments.graph.has_value()) {
                fail(origin, attachment_graph_values_message("attachments.graph", graph));
            }
        }
    }

    if (const YAML::Node training = root["training"]; training.IsDefined() && !training.IsNull()) {
        if (!training.IsMap()) {
            fail(origin, "training: expected a mapping");
        }
        config.training.python = scalar(training["python"], origin, "training.python");
        config.training.trainer = scalar(training["trainer"], origin, "training.trainer");
        if (!config.training.trainer.empty() && config.training.trainer != "auto" &&
            config.training.trainer != "mlx" && config.training.trainer != "peft" &&
            config.training.trainer != "mock") {
            fail(origin, "training.trainer: unknown value '" + config.training.trainer +
                             "' (accepted: auto, mlx, peft, mock)");
        }
        config.training.judge_backend =
            scalar(training["judge_backend"], origin, "training.judge_backend");
        config.training.eval_suite_path =
            scalar(training["eval_suite_path"], origin, "training.eval_suite_path");
        if (const std::optional<std::int64_t> retain =
                integer(training["retain_versions"], origin, "training.retain_versions");
            retain.has_value()) {
            if (*retain < 0) {
                fail(origin, "training.retain_versions: must be 0 (keep all) or positive");
            }
            config.training.retain_versions = static_cast<int>(*retain);
        }
        config.training.gate_mode = scalar(training["gate_mode"], origin, "training.gate_mode");
        if (!config.training.gate_mode.empty() &&
            config.training.gate_mode != TrainingConfig::kGateHard &&
            config.training.gate_mode != TrainingConfig::kGateSoft) {
            fail(origin, "training.gate_mode: unknown value '" + config.training.gate_mode +
                             "' (accepted: hard, soft)");
        }
        if (const YAML::Node pipelines = training["pipelines"];
            pipelines.IsDefined() && !pipelines.IsNull()) {
            if (!pipelines.IsMap()) {
                fail(origin, "training.pipelines: expected a mapping of name -> pipeline");
            }
            for (const auto& entry : pipelines) {
                const std::string name = entry.first.Scalar();
                if (name.empty()) {
                    fail(origin, "training.pipelines: an entry has an empty name");
                }
                config.training.pipelines.emplace(
                    name,
                    parse_pipeline_node(entry.second, origin, "training.pipelines." + name, name));
            }
        }
        if (const YAML::Node regimes = training["regimes"];
            regimes.IsDefined() && !regimes.IsNull()) {
            if (!regimes.IsMap()) {
                fail(origin, "training.regimes: expected a mapping of name -> regime");
            }
            for (const auto& entry : regimes) {
                const std::string name = entry.first.Scalar();
                if (name.empty()) {
                    fail(origin, "training.regimes: an entry has an empty name");
                }
                config.training.regimes.emplace(
                    name,
                    parse_regime_node(entry.second, origin, "training.regimes." + name, name));
            }
        }
        if (const YAML::Node cycle = training["cycle"]; cycle.IsDefined() && !cycle.IsNull()) {
            config.training.cycle = parse_cycle(cycle, origin);
        }
    }

    if (const YAML::Node mode = root["status_mode"]; mode.IsDefined() && !mode.IsNull()) {
        const std::string name = scalar(mode, origin, "status_mode");
        const std::optional<StatusMode> parsed = status_mode_from_string(name);
        if (!parsed.has_value()) {
            fail(origin,
                 "status_mode: unknown value '" + name + "' (accepted: line, verbose, quiet)");
        }
        config.status_mode = *parsed;
    }

    if (const YAML::Node color = root["color"]; color.IsDefined() && !color.IsNull()) {
        try {
            config.color = color.as<bool>();
        } catch (const YAML::Exception&) {
            fail(origin, "color: expected true or false, got '" + color.Scalar() + "'");
        }
    }

    return config;
}

PipelineSpec parse_pipeline_spec(std::string_view content, std::string_view origin,
                                 std::string_view fallback_name) {
    YAML::Node root;
    try {
        root = YAML::Load(std::string{content});
    } catch (const YAML::Exception& e) {
        fail(origin, std::string{"not valid YAML: "} + e.what());
    }
    return parse_pipeline_node(root, origin, "pipeline", fallback_name);
}

RegimeSpec parse_regime_spec(std::string_view content, std::string_view origin,
                             std::string_view fallback_name) {
    YAML::Node root;
    try {
        root = YAML::Load(std::string{content});
    } catch (const YAML::Exception& e) {
        fail(origin, std::string{"not valid YAML: "} + e.what());
    }
    return parse_regime_node(root, origin, "regime", fallback_name);
}

SymphonySpec parse_symphony_spec(std::string_view content, std::string_view origin,
                                 std::string_view fallback_name,
                                 const std::vector<std::string>& backends) {
    YAML::Node root;
    try {
        root = YAML::Load(std::string{content});
    } catch (const YAML::Exception& e) {
        fail(origin, std::string{"not valid YAML: "} + e.what());
    }
    return parse_symphony_node(root, origin, "", fallback_name, false, backends);
}

namespace {

/// The process's config view (59f), set once at a scoped child's start.
ConfigView& config_view() {
    static ConfigView view;
    return view;
}

}  // namespace

void set_config_view(ConfigView view) {
    config_view() = std::move(view);
}

Config load_config(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw ConfigError(path.string() + ": cannot open config file (run '" +
                          harness::printed_program() + " config init' to create one)");
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    if (in.bad()) {
        throw ConfigError(path.string() + ": error reading config file");
    }
    Config config = parse_config(buffer.str(), path.string());
    if (const ConfigView& view = config_view(); view) {
        return view(std::move(config));
    }
    return config;
}

}  // namespace apogee::harness

namespace apogee::harness {

bool operator==(const ModelsConfig& lhs, const ModelsConfig& rhs) noexcept {
    return lhs.default_backend == rhs.default_backend &&
           lhs.default_embedding == rhs.default_embedding &&
           lhs.default_extraction == rhs.default_extraction &&
           lhs.default_vision == rhs.default_vision &&
           lhs.default_transcription == rhs.default_transcription &&
           lhs.default_utility == rhs.default_utility && lhs.default_suite == rhs.default_suite &&
           lhs.default_video == rhs.default_video;
}

}  // namespace apogee::harness
