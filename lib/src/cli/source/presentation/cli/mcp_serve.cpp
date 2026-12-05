#include "cli/mcp_serve.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "agent/tool.h"
#include "agentloop/loop.h"
#include "agentloop/reporter.h"
#include "cli/check.h"
#include "cli/complete.h"
#include "cli/embed.h"
#include "cli/graph.h"
#include "cli/graph_artifacts.h"
#include "cli/helpers.h"
#include "cli/knowledge.h"
#include "cli/models.h"
#include "cli/notes.h"
#include "cli/permissions.h"
#include "cli/suite_residency.h"
#include "cli/train.h"
#include "contracts/collection_name.h"
#include "contracts/config.h"
#include "contracts/errors.h"
#include "contracts/mcp_serve.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "contracts/utf8.h"
#include "embedstore/store.h"
#include "knowledge/record.h"
#include "machine/json_reporter.h"
#include "operations/collections.h"
#include "operations/training_reads.h"
#include "tools/toolsets.h"
#include "version/version.h"

namespace apogee::commands {
namespace {

constexpr std::array<std::string_view, 11> kStatusReads{
    kModelsListRead,    kModelsStatusRead,  kTrainStatusRead,   kTrainVersionsRead,
    kCheckRead,         kListGraphsRead,    kGraphStatsRead,    kGraphReportRead,
    kKnowledgeListRead, kKnowledgeInfoRead, kKnowledgeQueryRead};

/// The name a host sees in `initialize`, unchanged since the server was
/// hidden: a host keys nothing on it, but nothing gains by moving it.
constexpr std::string_view kServerName = "apogee-tools";

/// An optional string argument: absent or null is empty, anything but a
/// string refused by name.
[[nodiscard]] std::string string_argument(const nlohmann::json& args, std::string_view key) {
    const auto found = args.find(std::string{key});
    if (found == args.end() || found->is_null()) {
        return {};
    }
    if (!found->is_string()) {
        throw std::invalid_argument(std::string{key} + " must be a string");
    }
    return found->get<std::string>();
}

/// An optional boolean argument, false when absent. A host's model may send
/// it as a string as readily as a boolean, so the usual spellings are read,
/// case aside; anything else is refused rather than guessed.
[[nodiscard]] bool flag_argument(const nlohmann::json& args, std::string_view key) {
    const auto found = args.find(std::string{key});
    if (found == args.end() || found->is_null()) {
        return false;
    }
    if (found->is_boolean()) {
        return found->get<bool>();
    }
    if (found->is_string()) {
        std::string text = found->get<std::string>();
        std::ranges::transform(text, text.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (text == "true" || text == "yes" || text == "1") {
            return true;
        }
        if (text == "false" || text == "no" || text == "0") {
            return false;
        }
    }
    throw std::invalid_argument(std::string{key} + " must be true or false");
}

[[nodiscard]] mcp::ToolCallResult answered(const nlohmann::json& document) {
    return mcp::ToolCallResult{document_text(document), false};
}

/// A read served as text (58b's `graph_report`): the command's stdout less
/// the newline that ends it, as a document is.
[[nodiscard]] mcp::ToolCallResult answered_text(std::string text) {
    if (text.ends_with('\n')) {
        text.pop_back();
    }
    return mcp::ToolCallResult{std::move(text), false};
}

/// A string argument the read cannot do without, refused by name with what
/// it is.
[[nodiscard]] std::string required_argument(const nlohmann::json& args, std::string_view key,
                                            std::string_view what) {
    std::string value = string_argument(args, key);
    if (value.empty()) {
        throw std::invalid_argument(std::string{key} + " is required: " + std::string{what});
    }
    return value;
}

[[nodiscard]] mcp::ToolCallResult refused(std::string reason) {
    return mcp::ToolCallResult{"Error: " + std::move(reason), true};
}

/// The config the command reads, at the path it resolves -- a config that
/// will not load throws with the command's own reason.
[[nodiscard]] harness::Config config_of(const RootContext& context,
                                        std::filesystem::path& config_path) {
    config_path = harness::resolve_config_path(context.config_path);
    return harness::load_config(config_path);
}

[[nodiscard]] nlohmann::json object_schema(nlohmann::json properties = nlohmann::json::object()) {
    return nlohmann::json{{"type", "object"}, {"properties", std::move(properties)}};
}

/// An optional whole-number argument: absent or null is none. A host's model
/// may send it as a string as readily as a number, so a string of digits is
/// read; anything else is refused by name rather than guessed. A whole number
/// past a 64-bit integer's range is past every bound, so it is read as the
/// range's end and the caller's bound refuses it in its own words -- range
/// first, since casting a double past that range is undefined.
[[nodiscard]] std::optional<std::int64_t> whole_argument(const nlohmann::json& args,
                                                         std::string_view key) {
    const auto found = args.find(std::string{key});
    if (found == args.end() || found->is_null()) {
        return std::nullopt;
    }
    constexpr std::int64_t most = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t least = std::numeric_limits<std::int64_t>::min();
    if (found->is_number_unsigned()) {
        const auto value = found->get<std::uint64_t>();
        return value > static_cast<std::uint64_t>(most) ? most : static_cast<std::int64_t>(value);
    }
    if (found->is_number_integer()) {
        return found->get<std::int64_t>();
    }
    if (found->is_number_float()) {
        const double value = found->get<double>();
        // 2^63: the first double past the range; -2^63 is its least member.
        constexpr double past = 9223372036854775808.0;
        if (std::isfinite(value) && value == std::trunc(value)) {
            if (value >= past) {
                return most;
            }
            if (value < -past) {
                return least;
            }
            return static_cast<std::int64_t>(value);
        }
    }
    if (found->is_string()) {
        const std::string text = found->get<std::string>();
        if (!text.empty() && text.size() <= 18 &&
            std::ranges::all_of(text, [](unsigned char c) { return std::isdigit(c) != 0; })) {
            return std::stoll(text);
        }
    }
    throw std::invalid_argument(std::string{key} + " must be a whole number");
}

/// The backends' names, as a refusal lists them.
[[nodiscard]] std::string names_of(const std::vector<ServedBackend>& backends) {
    std::string out;
    for (const ServedBackend& backend : backends) {
        out += (out.empty() ? "" : ", ") + backend.name;
    }
    return out;
}

/// What a served call's run says, said on the server's stderr: the stream a
/// host captures, never the protocol's. Its notices and progress notes as
/// lines; the answer is the call's result, so it is not said here too.
class Narrator final : public agentloop::Reporter {
public:
    explicit Narrator(std::ostream& out) : out_{out} {}

    void on_notice(std::string_view line) override {
        say(line);
    }

    void on_progress(std::string_view line) override {
        say(line);
    }

    void on_tool_status(std::string_view line) override {
        say(line);
    }

    void say(std::string_view line) {
        out_ << "apogee mcp serve: " << line << "\n";
        out_.flush();
    }

private:
    std::ostream& out_;
};

// ---- the profiles (58c): the one table -----------------------------------
// Every native toolset is placed in each profile, kept or dropped; the test
// holds the two lists to `tools::toolset_names()`, so a toolset added later
// is placed here before any profile serves it.

constexpr std::array<std::string_view, 6> kAllKeeps{tools::kFsToolset,  tools::kShellToolset,
                                                    tools::kGitToolset, tools::kNotesToolset,
                                                    tools::kRagToolset, tools::kGraphToolset};

/// Apogee's own: its notes store, document search and graph navigation.
constexpr std::array<std::string_view, 3> kKnowledgeKeeps{tools::kNotesToolset, tools::kRagToolset,
                                                          tools::kGraphToolset};

/// What a coding host has of its own (the spike's W4): the file and git
/// reads, and a shell -- which serves no tool in either profile, since
/// `run_command` writes, but is the host's all the same.
constexpr std::array<std::string_view, 3> kKnowledgeDrops{tools::kFsToolset, tools::kShellToolset,
                                                          tools::kGitToolset};

constexpr std::array<ServeProfile, 2> kProfiles{{
    {.name = kServeProfileAll,
     .summary = "every tool, the default",
     .kept = kAllKeeps,
     .dropped = {}},
    {.name = kServeProfileKnowledge,
     .summary = "for a coding host, the same tools without the file and git tools it already has",
     .kept = kKnowledgeKeeps,
     .dropped = kKnowledgeDrops},
}};

}  // namespace

std::span<const ServeProfile> serve_profiles() noexcept {
    return kProfiles;
}

const ServeProfile* find_serve_profile(std::string_view name) noexcept {
    for (const ServeProfile& profile : kProfiles) {
        if (profile.name == name) {
            return &profile;
        }
    }
    return nullptr;
}

std::vector<std::string> serve_profile_names() {
    std::vector<std::string> names;
    for (const ServeProfile& profile : kProfiles) {
        names.emplace_back(profile.name);
    }
    return names;
}

std::span<const std::string_view> status_read_names() noexcept {
    return kStatusReads;
}

std::vector<mcp::ServedRead> status_reads(const RootContext& context, ServedProviders providers) {
    std::vector<mcp::ServedRead> reads;

    reads.push_back(mcp::ServedRead{
        .definition = mcp::served_definition(
            std::string{kModelsListRead},
            "Apogee's models: every configured backend and every model in its store, each with "
            "what it is and where it stands -- the document `apogee models list --output-format "
            "json` prints, byte for byte. Reads each stored model's header, so a large store "
            "takes a moment.",
            object_schema(
                {{"all",
                  {{"type", "boolean"},
                   {"description",
                    "Also list the SafeTensors sets a conversion has already consumed, as models "
                    "list --all does"}}}})),
        .answer =
            [&context](const nlohmann::json& args) {
                const bool all = flag_argument(args, "all");
                std::filesystem::path config_path;
                const harness::Config config = config_of(context, config_path);
                return answered(render_model_document(read_model_rows(config, config_path), all));
            },
    });

    reads.push_back(mcp::ServedRead{
        .definition = mcp::served_definition(
            std::string{kModelsStatusRead},
            "Which backend each of Apogee's roles resolves to -- chat, the helpers, embedding -- "
            "and whether it is configured; under a suite, the suite's footprint too. The "
            "document `apogee models status --output-format json` prints, byte for byte.",
            object_schema(
                {{"suite",
                  {{"type", "string"},
                   {"description",
                    "Resolve under this suite instead of models.default_suite, or off for none, as "
                    "models status --suite does"}}}})),
        .answer =
            [&context](const nlohmann::json& args) {
                const std::string suite = string_argument(args, "suite");
                std::filesystem::path config_path;
                harness::Config config = config_of(context, config_path);
                if (!suite.empty()) {
                    if (const std::string refusal = select_suite(config, suite); !refusal.empty()) {
                        return refused("suite: " + refusal);
                    }
                }
                return answered(role_status_document(config, {}, machine_budget));
            },
    });

    reads.push_back(mcp::ServedRead{
        .definition = mcp::served_definition(
            std::string{kTrainStatusRead},
            "Apogee's training at a glance: the cycle, the active pipeline, the newest runs and "
            "each fine-tuned backend's active version. The document `apogee train status "
            "--output-format json` prints, byte for byte.",
            object_schema()),
        .answer =
            [](const nlohmann::json&) { return answered(operations::training_status_document()); },
    });

    reads.push_back(mcp::ServedRead{
        .definition = mcp::served_definition(
            std::string{kTrainVersionsRead},
            "The versions training has promoted, per backend, each with its run, its eval and "
            "which one is active -- every ledger, or one backend's. The document `apogee train "
            "versions --output-format json` prints, byte for byte.",
            object_schema(
                {{"backend",
                  {{"type", "string"},
                   {"description", "One backend's ledger; every ledger when omitted"}}}})),
        .answer =
            [](const nlohmann::json& args) {
                std::string refusal;
                const std::optional<nlohmann::json> document =
                    train_versions_document(string_argument(args, "backend"), refusal);
                return document.has_value() ? answered(*document) : refused(refusal);
            },
    });

    reads.push_back(mcp::ServedRead{
        .definition = mcp::served_definition(
            std::string{kCheckRead},
            "Apogee's install check: every row `apogee check` reports -- its section, status, "
            "detail and remedy -- and the counts. The document `apogee check --output-format "
            "json` prints, byte for byte. Nothing is repaired: `apogee check --fix` is the "
            "person's to run.",
            object_schema()),
        .answer =
            [&context](const nlohmann::json&) {
                return answered(
                    render_report_document(read_check_report(check_inputs(context)), std::nullopt));
            },
    });

    // ---- the graphs (58b) ------------------------------------------------
    reads.push_back(mcp::ServedRead{
        .definition = mcp::served_definition(
            std::string{kListGraphsRead},
            "Apogee's knowledge graphs: every named graph the config names, then each collection "
            "holding a graph of its own, each with its kind (named or collection), what a named "
            "graph is over, whether it is built, its nodes and edges and its last build. The "
            "names graph_query and the other graph tools take as graph. The document `apogee "
            "graph list --output-format json` prints, byte for byte.",
            object_schema()),
        .answer =
            [&context](const nlohmann::json&) {
                try {
                    return answered(graph_list_document(context));
                } catch (const GraphRefusal& e) {
                    return refused(e.what());
                }
            },
    });

    reads.push_back(mcp::ServedRead{
        .definition = mcp::served_definition(
            std::string{kGraphStatsRead},
            "One knowledge graph's shape: its nodes by type, its edges and where they came from "
            "(parsed from source, or asserted by a model), mentions, coverage, the code it "
            "parsed, its extractor, what is stale, its communities -- and a named graph's "
            "members. The document `apogee graph stats <graph> --output-format json` prints, "
            "byte for byte. A graph not built yet answers built: false.",
            nlohmann::json{
                {"type", "object"},
                {"properties",
                 {{"graph",
                   {{"type", "string"},
                    {"description", "A named graph or a collection, as list_graphs names them"}}}}},
                {"required", nlohmann::json::array({"graph"})}}),
        .answer =
            [&context](const nlohmann::json& args) {
                const std::string graph = required_argument(
                    args, "graph", "a named graph or a collection, as list_graphs names them");
                try {
                    return answered(graph_stats_document(context, graph));
                } catch (const GraphRefusal& e) {
                    return refused(e.what());
                }
            },
    });

    reads.push_back(mcp::ServedRead{
        .definition = mcp::served_definition(
            std::string{kGraphReportRead},
            "A knowledge graph's architecture summary in Markdown -- its communities, hubs, the "
            "origin mix, cross-collection links, decisions and orphans -- from the store, with "
            "no model call. The Markdown document `apogee graph report` prints, byte for byte.",
            object_schema(
                {{"graph",
                  {{"type", "string"},
                   {"description",
                    "The graph: a named graph or a collection's own graph, as list_graphs names "
                    "them. Omit when only one graph is built"}}},
                 {"collection",
                  {{"type", "string"},
                   {"description",
                    "Report on the graph covering this collection instead: a named graph listing "
                    "it, else its own"}}}})),
        .answer =
            [&context](const nlohmann::json& args) {
                const std::string graph = string_argument(args, "graph");
                const std::string collection = string_argument(args, "collection");
                try {
                    return answered_text(graph_report_markdown(context, graph, collection));
                } catch (const GraphRefusal& e) {
                    return refused(e.what());
                }
            },
    });

    // ---- the knowledge records (58b) ---------------------------------------
    reads.push_back(mcp::ServedRead{
        .definition = mcp::served_definition(
            std::string{kKnowledgeListRead},
            "The project's knowledge records -- each decision's why, what was chosen, whether it "
            "shipped -- newest first, kept to a branch or a discipline when asked. The "
            "document `apogee knowledge list --output-format json` prints, byte for byte.",
            object_schema(
                {{"status",
                  {{"type", "string"},
                   {"description",
                    "Keep only this branch -- shipped, rejected or superseded -- as knowledge list "
                    "--status does"}}},
                 {"discipline",
                  {{"type", "string"},
                   {"description",
                    "Keep only this discipline, as knowledge list --discipline does"}}}})),
        .answer =
            [&context](const nlohmann::json& args) {
                const std::string status = string_argument(args, "status");
                const std::string discipline = string_argument(args, "discipline");
                try {
                    return answered(knowledge_list_document(
                        read_knowledge_records(context, {}, status, discipline)));
                } catch (const KnowledgeRefusal& e) {
                    return refused(e.what());
                }
            },
    });

    reads.push_back(mcp::ServedRead{
        .definition = mcp::served_definition(
            std::string{kKnowledgeInfoRead},
            "One knowledge record in full: its intent, decision, status, discipline, link, "
            "provenance and when it was captured. The document `apogee knowledge info <id> "
            "--output-format json` prints, byte for byte; the archived conversation is never "
            "served.",
            nlohmann::json{{"type", "object"},
                           {"properties",
                            {{"id",
                              {{"type", "string"},
                               {"description", "The record id, as knowledge_list names them"}}}}},
                           {"required", nlohmann::json::array({"id"})}}),
        .answer =
            [&context](const nlohmann::json& args) {
                const std::string id =
                    required_argument(args, "id", "a record id, as knowledge_list names them");
                try {
                    return answered(knowledge_info_document(context, {}, id, false));
                } catch (const KnowledgeRefusal& e) {
                    return refused(e.what());
                }
            },
    });

    reads.push_back(mcp::ServedRead{
        .definition = mcp::served_definition(
            std::string{kKnowledgeQueryRead},
            "Find the shipped knowledge records that best answer a question, each with its score "
            "on the retriever that ran, which the answer names, since their scales differ. The "
            "document `apogee knowledge query \"<question>\" --rerank off --output-format json` "
            "prints, byte for byte: a vector search embeds the question through the records' "
            "embedder, one small call that a paid embedder bills; a lexical one makes none, and "
            "no rerank judge is ever asked.",
            nlohmann::json{
                {"type", "object"},
                {"properties",
                 {{"question",
                   {{"type", "string"},
                    {"description", "What the records are asked, as knowledge query takes it"}}},
                  {"top_k",
                   {{"type", "integer"},
                    {"minimum", 1},
                    {"description",
                     "How many records to return (default 5), as knowledge query -n"}}}}},
                {"required", nlohmann::json::array({"question"})}}),
        .answer =
            [&context, providers = std::move(providers)](const nlohmann::json& args) {
                const std::string question =
                    required_argument(args, "question", "what the records are asked");
                KnowledgeQuery query{.question = question};
                if (const std::optional<std::int64_t> top_k = whole_argument(args, "top_k");
                    top_k.has_value()) {
                    if (*top_k < 1) {
                        throw std::invalid_argument("top_k must be at least 1");
                    }
                    query.top_k = static_cast<int>(
                        std::min<std::int64_t>(*top_k, std::numeric_limits<int>::max()));
                }
                // Nothing spends but the question's embedding: never a judge.
                query.rerank = "off";
                try {
                    return answered(
                        knowledge_query_document(run_knowledge_query(context, query, providers)));
                } catch (const KnowledgeRefusal& e) {
                    return refused(e.what());
                }
            },
    });

    return reads;
}

CallableBackends complete_backends(const harness::Config& config, const MeteredProbe& metered) {
    CallableBackends out;
    for (const std::string& name : config.backend_names()) {
        const harness::BackendConfig& entry = *config.find_backend(name);
        if (std::ranges::find(entry.mcp_serve, harness::kServedComplete) == entry.mcp_serve.end()) {
            continue;
        }
        // The provider's word, never a type list; a null probe tells
        // nothing, and unknown is metered.
        const MeteredAnswer answer =
            metered ? metered(config, name)
                    : MeteredAnswer{.metered = true, .unknown = "nothing here can build it"};
        if (answer.metered || !answer.unknown.empty()) {
            out.left_out.push_back(harness::mcp_serve_ineligible(
                name, {std::string{harness::kServedComplete}}, answer.metered, answer.unknown));
            continue;
        }
        out.backends.push_back(ServedBackend{
            .name = name, .max_tokens = harness::served_max_tokens(entry.max_tokens)});
    }
    return out;
}

std::string complete_description(const std::vector<ServedBackend>& backends) {
    std::string named;
    for (const ServedBackend& backend : backends) {
        named += (named.empty() ? "" : ", ") + backend.name + " (at most " +
                 std::to_string(backend.max_tokens) + " tokens)";
    }
    return "Hand a prompt to one of Apogee's local models and answer with its reply. One call is "
           "the one-shot `apogee complete -m <backend> \"<prompt>\"` runs: the backend's own "
           "system prompt and sampling, no tools, no retrieval. backend may name: " +
           named +
           ". Each runs on this machine and is unmetered by its own provider's word, so a call "
           "spends this machine's time, never money. max_tokens asks for fewer tokens than the "
           "backend's bound, never more, and a reply that reaches its bound ends there. Offered "
           "because Apogee's config lists complete under these backends' mcp_serve.";
}

ServedModels::ServedModels(const harness::Config& config, std::filesystem::path config_path)
    : harness_{config}, config_path_{std::move(config_path)} {}

const backends::BuildResult& ServedModels::ready() {
    if (!built_.has_value()) {
        backends::BuildOptions options;
        options.config_path = config_path_;
        built_ = backends::build_providers(harness_, options);
    }
    return *built_;
}

mcp::ServedCall served_complete(const RootContext& context, ServedModels& models,
                                std::vector<ServedBackend> backends, std::ostream& narration) {
    std::int64_t widest = 0;
    nlohmann::json names = nlohmann::json::array();
    for (const ServedBackend& backend : backends) {
        widest = std::max(widest, backend.max_tokens);
        names.push_back(backend.name);
    }
    mcp::ServedCall call{
        .definition = mcp::served_definition(
            std::string{harness::kServedComplete}, complete_description(backends),
            {{"type", "object"},
             {"properties",
              {{"prompt",
                {{"type", "string"},
                 {"description", "What the model is asked, as apogee complete takes its prompt"}}},
               {"backend",
                {{"type", "string"},
                 {"enum", std::move(names)},
                 {"description", "The backend that answers: one of those this tool names"}}},
               {"max_tokens",
                {{"type", "integer"},
                 {"minimum", 1},
                 {"maximum", widest},
                 {"description",
                  "The most tokens the reply may run to, at most the backend's bound (the "
                  "bound when omitted)"}}}}},
             {"required", nlohmann::json::array({"prompt", "backend"})}}),
        .answer = {},
    };
    call.answer = [&context, &models, backends = std::move(backends),
                   &narration](const nlohmann::json& args) -> mcp::ToolCallResult {
        const std::string prompt = string_argument(args, "prompt");
        if (prompt.empty()) {
            return refused("prompt is required: what the model is asked");
        }
        const std::string backend = string_argument(args, "backend");
        const auto served = std::ranges::find(backends, backend, &ServedBackend::name);
        if (served == backends.end()) {
            return refused(backend.empty()
                               ? "backend is required: one of " + names_of(backends)
                               : "'" + backend +
                                     "' is not a backend complete runs on here -- it may name " +
                                     names_of(backends));
        }
        const std::optional<std::int64_t> asked = whole_argument(args, "max_tokens");
        if (asked.has_value() && (*asked < 1 || *asked > served->max_tokens)) {
            return refused("max_tokens must be from 1 to " + std::to_string(served->max_tokens) +
                           ", " + backend + "'s bound");
        }
        const std::int64_t bound = asked.value_or(served->max_tokens);

        // Consent is the config's, read again at the call: a listing taken
        // back since the server started is no longer served.
        try {
            const harness::Config now =
                harness::load_config(harness::resolve_config_path(context.config_path));
            const harness::BackendConfig* entry = now.find_backend(backend);
            if (entry == nullptr || std::ranges::find(entry->mcp_serve, harness::kServedComplete) ==
                                        entry->mcp_serve.end()) {
                return refused("'" + backend +
                               "' no longer lists complete under mcp_serve -- the config "
                               "changed since this server started, and nothing was run");
            }
        } catch (const std::exception& e) {
            return refused(e.what());
        }

        // The providers `apogee complete` builds, built once for the
        // server's life; the run then refuses as the command does.
        const backends::BuildResult& built = models.ready();
        const harness::Harness& harness = models.harness();
        const harness::Config& config = harness.config();
        if (const std::string refusal = named_backend_refusal(config, built, backend);
            !refusal.empty()) {
            return refused(refusal);
        }
        if (const std::string refusal = validate_active_suite(config, built); !refusal.empty()) {
            return refused(refusal);
        }
        // The built provider's own word again: what would run is what was
        // asked about.
        if (harness.generation_is_metered(backend)) {
            return refused(harness::mcp_serve_ineligible(
                backend, {std::string{harness::kServedComplete}}, true, {}));
        }

        // The command's own core, the utility model off: no call but this
        // backend's.
        OneShot shot = one_shot(config, backend, prompt,
                                OneShotSettings{.max_tokens = bound, .utility = false});
        Narrator narrator{narration};
        narrator.say("complete on '" + backend + "', at most " + std::to_string(bound) + " tokens");
        agentloop::RunResult result;
        try {
            result = agentloop::run(harness, shot.messages, shot.options, narrator);
        } catch (const harness::CancelledError&) {
            narrator.say("complete on '" + backend + "' cancelled");
            return refused("cancelled");
        } catch (const harness::HarnessError& e) {
            narrator.say("complete on '" + backend + "' failed: " + e.what());
            return refused(e.what());
        }
        narrator.say("complete on '" + backend + "' answered" +
                     (result.finish_reason == harness::FinishReason::Length
                          ? ", stopped at its bound of " + std::to_string(bound) + " tokens"
                          : std::string{}));
        return mcp::ToolCallResult{result.answer, false};
    };
    return call;
}

namespace {

/// The listed names, as a refusal or a description says them.
[[nodiscard]] std::string listed(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) {
        out += (out.empty() ? "" : ", ") + name;
    }
    return out;
}

/// A refresh takes its entry alone (58d): any other argument -- a path above
/// all -- is refused by name, never ignored, so no host can widen one.
[[nodiscard]] std::optional<std::string> stray_argument(const nlohmann::json& args,
                                                        std::string_view only,
                                                        std::string_view tool,
                                                        std::string_view records) {
    if (!args.is_object()) {
        return std::nullopt;
    }
    for (const auto& [key, value] : args.items()) {
        if (key != only) {
            return "'" + key + "' is not an argument " + std::string{tool} +
                   " takes -- it refreshes only what " + std::string{records} +
                   " records, and takes the " + std::string{only} + " alone";
        }
    }
    return std::nullopt;
}

/// The one argument a refresh takes: a string, one of `listed_names`.
[[nodiscard]] nlohmann::json refresh_schema(std::string_view key, std::string_view what,
                                            const std::vector<std::string>& listed_names) {
    return {{"type", "object"},
            {"properties",
             {{std::string{key},
               {{"type", "string"}, {"enum", listed_names}, {"description", std::string{what}}}}}},
            {"required", nlohmann::json::array({std::string{key}})},
            {"additionalProperties", false}};
}

}  // namespace

std::string graph_update_description(const std::vector<std::string>& graphs) {
    return "Refresh one of Apogee's code graphs: re-parse the source trees its config records, "
           "where their files changed, and re-link it -- tree-sitter, no model, no network, and "
           "no path taken from the host. One call is what `apogee graph update <graph>` runs, "
           "and answers with that command's report. graph may name: " +
           listed(graphs) +
           ". A call's size is its trees' own: every changed file is parsed. Offered because "
           "Apogee's config lists update under these graphs' mcp_serve.";
}

mcp::ServedCall served_graph_update(const RootContext& context, std::vector<std::string> graphs,
                                    std::ostream& narration) {
    mcp::ServedCall call{
        .definition = mcp::served_definition(
            std::string{kGraphUpdateCall}, graph_update_description(graphs),
            refresh_schema("graph", "The graph to refresh: one of those this tool names", graphs)),
        .answer = {},
    };
    call.answer = [&context, graphs = std::move(graphs),
                   &narration](const nlohmann::json& args) -> mcp::ToolCallResult {
        if (const std::optional<std::string> stray =
                stray_argument(args, "graph", kGraphUpdateCall, "the config");
            stray.has_value()) {
            return refused(*stray);
        }
        const std::string graph = string_argument(args, "graph");
        if (graph.empty()) {
            return refused("graph is required: one of " + listed(graphs));
        }
        if (std::ranges::find(graphs, graph) == graphs.end()) {
            return refused("'" + graph + "' is not a graph " + std::string{kGraphUpdateCall} +
                           " refreshes here -- it may name " + listed(graphs));
        }
        // Consent is the config's, read again at the call (54b's rule).
        try {
            const harness::Config now =
                harness::load_config(harness::resolve_config_path(context.config_path));
            const harness::NamedGraphConfig* entry = now.find_graph(graph);
            if (entry == nullptr || std::ranges::find(entry->mcp_serve, harness::kServedUpdate) ==
                                        entry->mcp_serve.end()) {
                return refused("'" + graph +
                               "' no longer lists update under mcp_serve -- the config changed "
                               "since this server started, and nothing was run");
            }
        } catch (const std::exception& e) {
            return refused(e.what());
        }
        // The command's own core, quiet; its notes in the answer, where a
        // merged pipe shows them; a build already running refused at once.
        std::ostringstream text;
        GraphUpdateOutcome outcome;
        Narrator narrator{narration};
        try {
            const NoteCapture notes{text};
            outcome = update_graph(context,
                                   GraphUpdateRequest{.name = graph,
                                                      .force = false,
                                                      .quiet = true,
                                                      .show_skipped = false,
                                                      .lock_wait = std::chrono::milliseconds{0}},
                                   text);
        } catch (const GraphFailure& e) {
            narrator.say("update on '" + graph + "' failed: " + e.what());
            return refused(e.what());
        } catch (const GraphRefusal& e) {
            return refused(e.what());
        }
        narrator.say("update on '" + graph + "': " + std::to_string(outcome.parsed) +
                     " file(s) re-parsed, " + std::to_string(outcome.unchanged) + " unchanged" +
                     (outcome.removed > 0 ? ", " + std::to_string(outcome.removed) + " forgotten"
                                          : std::string{}) +
                     (outcome.cancelled ? ", interrupted" : ""));
        return answered_text(text.str());
    };
    return call;
}

std::string collection_refresh_description(const std::vector<std::string>& collections) {
    return "Refresh one of Apogee's document collections: re-ingest exactly the files its store "
           "records, each from the folder it was ingested from -- never a new file or folder, "
           "and no path taken from the host -- embedding them through the collection's own "
           "embedder, local and unmetered by its provider's word, so a call spends this "
           "machine's time, never money. One call is the ingest `apogee embed ingest` runs, and "
           "answers with its report. collection may name: " +
           listed(collections) +
           ". A call's size is its files' own: every one is read and embedded again. Offered "
           "because Apogee's config lists ingest under these collections' mcp_serve.";
}

mcp::ServedCall served_collection_refresh(const RootContext& context, ServedModels& models,
                                          std::vector<std::string> collections,
                                          std::ostream& narration) {
    mcp::ServedCall call{
        .definition = mcp::served_definition(
            std::string{kCollectionRefreshCall}, collection_refresh_description(collections),
            refresh_schema("collection", "The collection to refresh: one of those this tool names",
                           collections)),
        .answer = {},
    };
    call.answer = [&context, &models, collections = std::move(collections),
                   &narration](const nlohmann::json& args) -> mcp::ToolCallResult {
        if (const std::optional<std::string> stray =
                stray_argument(args, "collection", kCollectionRefreshCall, "the collection");
            stray.has_value()) {
            return refused(*stray);
        }
        const std::string collection = string_argument(args, "collection");
        if (collection.empty()) {
            return refused("collection is required: one of " + listed(collections));
        }
        if (std::ranges::find(collections, collection) == collections.end()) {
            return refused("'" + collection + "' is not a collection " +
                           std::string{kCollectionRefreshCall} + " refreshes here -- it may name " +
                           listed(collections));
        }
        // Consent is the config's, read again at the call, and the embedder
        // that would run is asked again (54b's three doors).
        harness::Config now;
        try {
            now = harness::load_config(harness::resolve_config_path(context.config_path));
        } catch (const std::exception& e) {
            return refused(e.what());
        }
        const harness::EmbeddingConfig* entry = now.find_embedding(collection);
        if (entry == nullptr ||
            std::ranges::find(entry->mcp_serve, harness::kServedIngest) == entry->mcp_serve.end()) {
            return refused("'" + collection +
                           "' no longer lists ingest under mcp_serve -- the config changed since "
                           "this server started, and nothing was run");
        }
        (void)models.ready();
        const CollectionEmbedderAnswer answer =
            collection_embedder_answer(models.harness(), now, collection);
        if (!answer.eligible()) {
            return refused(harness::mcp_serve_collection_ineligible(
                collection, answer.embedder, answer.metered, answer.unknown));
        }
        std::ostringstream text;
        CollectionRefreshOutcome outcome;
        Narrator narrator{narration};
        try {
            const NoteCapture notes{text};
            outcome = refresh_collection(context, collection, &models.harness(), text);
        } catch (const IngestRefusal& e) {
            return refused(e.what());
        }
        narrator.say("ingest on '" + collection + "': " + std::to_string(outcome.files) +
                     " source(s) re-ingested" +
                     (outcome.skipped > 0 ? ", " + std::to_string(outcome.skipped) + " skipped"
                                          : std::string{}) +
                     (outcome.model.empty() ? std::string{", as text alone"}
                                            : ", embedded by " + outcome.model));
        return answered_text(text.str());
    };
    return call;
}

RefreshableEntries refreshable_entries(const harness::Config& config,
                                       const CollectionEmbedderProbe& probe) {
    RefreshableEntries out;
    for (const auto& [name, graph] : config.graphs) {
        if (std::ranges::find(graph.mcp_serve, harness::kServedUpdate) == graph.mcp_serve.end()) {
            continue;
        }
        if (harness::name_leaves_folder(name)) {
            out.left_out.push_back("graph '" + name +
                                   "' lists update, but its name is not a plain graph name");
        } else if (!graph_updatable(graph)) {
            out.left_out.push_back("graph '" + name +
                                   "' lists update, but has no source trees to re-parse");
        } else {
            out.graphs.push_back(name);
        }
    }
    for (const std::string& name : config.embedding_names()) {
        const harness::EmbeddingConfig& entry = *config.find_embedding(name);
        if (std::ranges::find(entry.mcp_serve, harness::kServedIngest) == entry.mcp_serve.end()) {
            continue;
        }
        if (harness::name_leaves_folder(name)) {
            out.left_out.push_back("collection '" + name +
                                   "' lists ingest, but its name is not a plain collection name");
            continue;
        }
        // The embedder's own word, never a type list; with no probe nothing
        // can be told, and unknown is billed.
        const CollectionEmbedderAnswer answer =
            probe ? probe(config, name)
                  : CollectionEmbedderAnswer{
                        .embedder = {}, .metered = true, .unknown = "nothing here can build it"};
        if (!answer.eligible()) {
            out.left_out.push_back(harness::mcp_serve_collection_ineligible(
                name, answer.embedder, answer.metered, answer.unknown));
            continue;
        }
        out.collections.push_back(name);
    }
    return out;
}

ServerInventory read_server_inventory(const RootContext& context, ServedSetup setup,
                                      std::vector<ServedBackend> backends,
                                      const std::vector<mcp::ServedTool>& tools) {
    ServerInventory inventory;
    inventory.setup = setup;
    inventory.backends = std::move(backends);
    for (const mcp::ServedTool& tool : tools) {
        inventory.served.push_back(tool.name);
    }
    if (setup != ServedSetup::Ready) {
        return inventory;  // the reads say their own reasons; nothing here guesses
    }
    // The collections as list_collections lists them: a store whose name the
    // read rule refuses is no collection to the tools (CLI-M45).
    for (const std::string& name : collection_names()) {
        if (harness::name_leaves_folder(name)) {
            continue;
        }
        IntroducedCollection collection{.name = name};
        try {
            const embedstore::Store store{collection_path(name)};
            collection.chunks = store.chunk_count();
            const embedstore::Store::EmbeddingBinding binding = store.embedding_model();
            collection.mixed = !binding.mixed.empty();
            collection.embedder = binding.model;
        } catch (const std::exception&) {
            collection.unreadable = true;
        }
        inventory.collections.push_back(std::move(collection));
    }
    // graph list's rows: a name, a kind and a size -- never a row's sources.
    try {
        const nlohmann::json listed = graph_list_document(context);
        for (const nlohmann::json& row : listed.at("data")) {
            IntroducedGraph graph{.name = row.value("name", std::string{}),
                                  .kind = row.value("kind", std::string{})};
            graph.unreadable = row.contains("error");
            graph.built = row.value("built", false);
            graph.nodes = row.value("nodes", std::int64_t{0});
            graph.edges = row.value("edges", std::int64_t{0});
            inventory.graphs.push_back(std::move(graph));
        }
    } catch (const std::exception&) {
        // list_graphs says why when asked.
    }
    try {
        const KnowledgeRecords read = read_knowledge_records(context);
        inventory.records = read.records.size();
        inventory.shipped_records = static_cast<std::size_t>(std::ranges::count(
            read.records, knowledge::kStatusShipped, &knowledge::Record::status));
    } catch (const std::exception&) {
        // A records collection that cannot be read: none to name (one not
        // written yet reads as none, 65a).
    }
    return inventory;
}

namespace {

[[nodiscard]] bool serves(const ServerInventory& inventory, std::string_view tool) {
    return std::ranges::find(inventory.served, tool) != inventory.served.end();
}

[[nodiscard]] std::string counted(std::int64_t count, std::string_view one, std::string_view many) {
    return std::to_string(count) + " " + std::string{count == 1 ? one : many};
}

/// A model as the introduction says it: one a store recorded by an absolute
/// path -- an older GGUF named by its path -- by its file, so the text never
/// locates anything; any other name as recorded.
[[nodiscard]] std::string spoken_model(std::string_view model) {
    const bool drive = model.size() > 2 &&
                       std::isalpha(static_cast<unsigned char>(model[0])) != 0 && model[1] == ':' &&
                       (model[2] == '\\' || model[2] == '/');
    if (drive || model.starts_with('/') || model.starts_with('\\') || model.starts_with('~')) {
        if (const std::size_t slash = model.find_last_of("/\\"); slash != std::string_view::npos) {
            model.remove_prefix(slash + 1);
        }
    }
    return harness::valid_utf8(model);
}

[[nodiscard]] std::string collection_said(const IntroducedCollection& collection) {
    std::string out = harness::valid_utf8(collection.name) + " (";
    if (collection.unreadable) {
        return out + "unreadable)";
    }
    out += counted(collection.chunks, "chunk", "chunks") + ", ";
    if (collection.mixed) {
        out += "mixed embedders";
    } else if (collection.embedder.empty()) {
        out += "lexical only";
    } else {
        out += "embedder " + spoken_model(collection.embedder);
    }
    return out + ")";
}

[[nodiscard]] std::string graph_said(const IntroducedGraph& graph) {
    std::string out =
        harness::valid_utf8(graph.name) + " (" + harness::valid_utf8(graph.kind) + ", ";
    if (graph.unreadable) {
        out += "unreadable";
    } else if (!graph.built) {
        out += "not built";
    } else {
        out += counted(graph.nodes, "node", "nodes") + ", " + counted(graph.edges, "edge", "edges");
    }
    return out + ")";
}

[[nodiscard]] std::string backend_said(const ServedBackend& backend) {
    return harness::valid_utf8(backend.name) + " (at most " + std::to_string(backend.max_tokens) +
           " tokens)";
}

/// `items`, at most `shown` of them, then the rest counted with the tool
/// that lists them whole -- when it is served.
[[nodiscard]] std::string cut_list(const ServerInventory& inventory,
                                   const std::vector<std::string>& items, std::size_t shown,
                                   std::string_view tool) {
    if (items.empty()) {
        return "none yet";
    }
    shown = std::min(shown, items.size());
    std::string out;
    for (std::size_t i = 0; i < shown; ++i) {
        out += (i == 0 ? "" : ", ") + items[i];
    }
    if (items.size() > shown) {
        out += std::string{shown == 0 ? "" : ", "} + "… and " +
               std::to_string(items.size() - shown) + " more";
        if (serves(inventory, tool)) {
            out += ": " + std::string{tool};
        }
    }
    return out;
}

/// The paragraph every introduction opens with: what Apogee is, and its two
/// kinds of tool, naming only the native kinds this server lists.
[[nodiscard]] std::string introduction_head(const ServerInventory& inventory) {
    constexpr std::array<std::pair<std::string_view, std::string_view>, 5> kNativeKinds{{
        {"files", "read_file"},
        {"git", "git_status"},
        {"notes", "list_notes"},
        {"document search", "search_documents"},
        {"graph navigation", "graph_query"},
    }};
    std::string kinds;
    for (const auto& [kind, tool] : kNativeKinds) {
        if (serves(inventory, tool)) {
            kinds += (kinds.empty() ? "" : ", ") + std::string{kind};
        }
    }
    // The refreshes the person listed (58d) are the only writes, and the
    // text says so; with none served it is the read-only face's, unchanged.
    const bool updates = serves(inventory, kGraphUpdateCall);
    const bool refreshes = serves(inventory, kCollectionRefreshCall);
    std::string out =
        "Apogee is the person's local AI harness: their models, and the material they have "
        "indexed with it -- document collections, knowledge graphs and decision records -- on "
        "this machine. This server is Apogee's ";
    out += updates || refreshes ? "face for another host" : "read-only face";
    out += kinds.empty() ? std::string{": "}
                         : ", with two kinds of tool: native reads (" + kinds + ") and ";
    out +=
        "Apogee's own reads (models, training, the install check, graphs, knowledge records), "
        "each answering with what its command prints.";
    if (!updates && !refreshes) {
        out += " Nothing it serves writes.";
    } else {
        std::string calls;
        if (updates) {
            calls += "graph_update re-parses a listed code graph's source trees, with no model";
        }
        if (refreshes) {
            calls += std::string{calls.empty() ? "" : "; "} +
                     "collection_refresh re-ingests the files a listed collection records, "
                     "through its local embedder";
        }
        out +=
            " Its only writes are the refreshes the person's config lists, each over what "
            "Apogee already records and never a new path: " +
            calls + ".";
    }
    if (!inventory.backends.empty() && serves(inventory, harness::kServedComplete)) {
        out += " One call runs a model: complete, on a local model the person's config lists.";
    }
    return out;
}

/// Which tool answers what, each line naming only the tools served, a line
/// with none of them left out.
[[nodiscard]] std::string introduction_uses(const ServerInventory& inventory) {
    struct Use {
        std::string_view what{};
        std::vector<std::string_view> tools{};
    };

    const std::array<Use, 5> uses{{
        {"their indexed documents and decisions", {"search_documents", "knowledge_query"}},
        {"how code in an indexed project connects", {"graph_query", "graph_path"}},
        {"what models exist and where they stand", {"models_status"}},
        {"a bounded side task for a local model", {harness::kServedComplete}},
        {"a graph or collection gone stale since the person listed it",
         {kGraphUpdateCall, kCollectionRefreshCall}},
    }};
    std::string lines;
    for (const Use& use : uses) {
        std::string named;
        for (const std::string_view tool : use.tools) {
            if (serves(inventory, tool)) {
                named += (named.empty() ? "" : ", ") + std::string{tool};
            }
        }
        if (!named.empty()) {
            lines += "\n- " + std::string{use.what} + ": " + named;
        }
    }
    if (lines.empty()) {
        return {};
    }
    return "When to reach for them -- for the person's own material, not in place of the host's "
           "own tools:" +
           lines;
}

/// `check` as the introduction names it: through the renderer, as every
/// printed command is -- unless the run's root is a `--custom` config, whose
/// path the command would carry and the introduction never says.
[[nodiscard]] std::string check_named() {
    if (const std::optional<harness::RootFlag> flag = harness::root_flag();
        flag.has_value() && !flag->channel.has_value()) {
        return "its check command";
    }
    return "`" + harness::render({.verbs = {"check"}}) + "`";
}

}  // namespace

std::string server_instructions(const ServerInventory& inventory) {
    const std::string head = introduction_head(inventory);
    const std::string uses = introduction_uses(inventory);
    const std::string tail = uses.empty() ? std::string{} : "\n\n" + uses;
    if (inventory.setup == ServedSetup::Absent) {
        return head + "\n\nApogee is not set up here yet: " + check_named() +
               " says what is missing, and each read answers with its own reason." + tail;
    }
    if (inventory.setup == ServedSetup::Unreadable) {
        return head + "\n\nApogee's config does not load here: " + check_named() +
               " says why, and each read answers with its own reason." + tail;
    }
    std::vector<std::string> collections;
    for (const IntroducedCollection& collection : inventory.collections) {
        collections.push_back(collection_said(collection));
    }
    std::vector<std::string> graphs;
    for (const IntroducedGraph& graph : inventory.graphs) {
        graphs.push_back(graph_said(graph));
    }
    std::vector<std::string> backends;
    for (const ServedBackend& backend : inventory.backends) {
        backends.push_back(backend_said(backend));
    }
    const std::string records = inventory.records == 0
                                    ? std::string{"none yet"}
                                    : std::to_string(inventory.records) + ", " +
                                          std::to_string(inventory.shipped_records) + " shipped";
    // Every list at most kInventoryNames names, fewer while the text would
    // pass the bound: at none, each list is a count, and that always fits.
    for (std::size_t shown = kInventoryNames;; --shown) {
        std::string text =
            head + "\n\nThis setup, as the server started (the reads answer live):" +
            "\n- collections: " + cut_list(inventory, collections, shown, "list_collections") +
            "\n- graphs: " + cut_list(inventory, graphs, shown, "list_graphs") +
            "\n- knowledge records: " + records;
        if (!backends.empty()) {
            text += "\n- local models for complete: " +
                    cut_list(inventory, backends, shown, harness::kServedComplete);
        }
        text += tail;
        if (text.size() <= kInstructionsBound || shown == 0) {
            return text;
        }
    }
}

int serve_mcp(const RootContext& context, std::istream& in, std::ostream& out, std::ostream& err,
              const ServeProfile& profile) {
    // The native toolsets only, never the MCP registry: a config that
    // listed this very command as a server would otherwise spawn itself
    // without end.
    harness::Config config;
    std::filesystem::path config_path;
    ServedSetup setup = ServedSetup::Ready;
    try {
        config_path = harness::resolve_config_path(context.config_path);
        config = harness::load_config(config_path);
    } catch (const std::exception&) {
        // No config is fine: the defaults sandbox to the launch folder, and
        // each status read says the config's own reason when asked. The
        // introduction says which, never the reason, which names the path.
        std::error_code code;
        setup = !config_path.empty() && std::filesystem::exists(config_path, code)
                    ? ServedSetup::Unreadable
                    : ServedSetup::Absent;
    }
    // One Harness for the server's life (54b), its providers built at the
    // first call that needs them: search_documents' embedder, complete.
    ServedModels models{config, config_path};
    agent::ToolRegistry registry;
    tools::ToolsetOptions options;
    options.config = &config;
    options.harness = &models.harness();
    options.fs_root = harness::expand_env(config.tools.fs_root);
    options.disabled = config.tools.disabled;
    // The profile only drops whole toolsets (58c), beside what the config
    // switched off: a tool it keeps is registered exactly as the full set's.
    for (const std::string_view toolset : profile.dropped) {
        if (std::ranges::find(options.disabled, toolset) == options.disabled.end()) {
            options.disabled.emplace_back(toolset);
        }
    }
    tools::register_native_toolsets(registry, options);
    // search_documents resolves its retriever as chat's tool does -- the
    // collection's embedder asked of the providers (54b) -- so they are
    // built before it searches.
    // A served review fetch reaches only the websites the config lists
    // (57x): nobody is there to ask.
    mcp::Dispatch native = [&models, through = mcp::dispatch_through(
                                         registry, make_permission_checker(config, nullptr))](
                               std::string_view name, const nlohmann::json& args) {
        if (name == "search_documents") {
            (void)models.ready();
        }
        return through(name, args);
    };
    // knowledge_query embeds through the same providers (58b), asked only
    // when its question might need an embedder.
    ServedProviders providers = [&models]() -> const harness::Harness& {
        (void)models.ready();
        return models.harness();
    };
    mcp::ServedSet served = mcp::with_reads(mcp::read_only_tools(registry), std::move(native),
                                            status_reads(context, std::move(providers)));

    // The calls the config lists (54b), each backend asked its provider's
    // word; a listing the editor would have refused is said and left out.
    const CallableBackends callable =
        complete_backends(config, provider_metered_probe(config_path));
    for (const std::string& line : callable.left_out) {
        err << house_voice("mcp serve") << line << "; it is not served\n";
    }
    std::vector<mcp::ServedCall> calls;
    if (!callable.backends.empty()) {
        calls.push_back(served_complete(context, models, callable.backends, err));
    }
    // The refreshes the config lists (58d), after complete: later growth
    // appends. Both profiles keep them -- a refresh is Apogee's own material.
    const RefreshableEntries refreshable =
        refreshable_entries(config, collection_embedder_probe(config_path));
    for (const std::string& line : refreshable.left_out) {
        err << house_voice("mcp serve") << line << "; it is not served\n";
    }
    if (!refreshable.graphs.empty()) {
        calls.push_back(served_graph_update(context, refreshable.graphs, err));
    }
    if (!refreshable.collections.empty()) {
        calls.push_back(served_collection_refresh(context, models, refreshable.collections, err));
    }
    if (!calls.empty()) {
        served = mcp::with_calls(std::move(served), std::move(calls));
    }
    err.flush();
    // The introduction (58a), composed once from the setup as the server
    // starts -- fixed for its life, as the tool list is, since a host lists
    // both once; the reads answer at their call.
    const std::string instructions =
        server_instructions(read_server_inventory(context, setup, callable.backends, served.tools));
    return mcp::serve_stdio(in, out, kServerName, std::string{version::semantic()}, served.tools,
                            served.dispatch, instructions);
}

}  // namespace apogee::commands
