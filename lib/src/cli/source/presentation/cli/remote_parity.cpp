#include "cli/remote_parity.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <set>

#include "cli/line_tokens.h"
#include "cli/tui_parity.h"
#include "scope/scope.h"

namespace apogee::commands {
namespace {

using enum httpserver::DoorKind;

// The reasons two or more rows share, said once.
constexpr std::string_view kSession =
    "a session: open it over the machine mode on the network, /v1/harness/machine (59b)";
constexpr std::string_view kTask =
    "a served task (59e): it runs on the server whether or not the device stays, and a device "
    "follows it with net_attach on /v1/harness/machine";
constexpr std::string_view kEditor =
    "opens your $EDITOR, which needs a terminal at the server -- run it there";
constexpr std::string_view kServiceLifecycle =
    "the server's own lifecycle on this Mac's launchd, host-local by nature -- run it at the "
    "server's prompt or in the Mac app's server window";
constexpr std::string_view kAdminister =
    "administers this server: it runs only for a device its owner marked at the server's Mac "
    "(62g)";
constexpr std::string_view kOwnersView =
    "the owner's view of this machine's own server, asked over loopback at the server's Mac "
    "(62g)";
constexpr std::string_view kProtocol =
    "speaks a protocol on its own stdio to the program that started it -- that program runs it, "
    "never a device";

/// THE table (2026-11-30): every leaf of `apogee`, and the groups whose own
/// callback runs (`acp`, `task recipes`, and since 62a `serve`). The defaults are the ticket's
/// (59d): a command runs as one; the verbs that run for minutes are jobs,
/// streamed where they take `--output-format stream-json`; the training
/// precedent's verbs are jobs through this door alone (the user's call,
/// 2026-11-29: "Yes, door only" -- the REST carve-outs are unchanged).
constexpr std::array kRows{
    // --- the ground under the server: refused --------------------------------
    RemoteRow{"serve", Refused, "it is the server -- a device talks to it, never starts another"},
    // The owner's view of the server (62a, 62e, 62f) and its reload (62b):
    // this machine's own server, asked over loopback by the door's child on
    // the server's Mac -- so a marked device reads it, and the admin routes
    // stay this Mac's (62g).
    RemoteRow{"serve status", Administer, kOwnersView},
    RemoteRow{"serve activity", Administer, kOwnersView},
    RemoteRow{"audit list", Administer,
              "the audit is the owner's record of every caller (62f) -- read on the server's Mac, "
              "or by a device its owner marked"},
    RemoteRow{"serve reload", Administer,
              "reloads this machine's own server over loopback, at the server's Mac -- the "
              "change it applies is the owner's"},
    // The background service (62d): this Mac's own launchd, host-local by
    // nature. Its status is the owner's view (62g); every lifecycle verb stays
    // refused, a marked device's included: a restart sent through the door
    // would end the door's own connection and the job that asked.
    RemoteRow{"serve service status", Administer, kOwnersView},
    RemoteRow{"serve service install", Refused, kServiceLifecycle},
    RemoteRow{"serve service start", Refused, kServiceLifecycle},
    RemoteRow{"serve service stop", Refused, kServiceLifecycle},
    RemoteRow{"serve service restart", Refused, kServiceLifecycle},
    RemoteRow{"serve service uninstall", Refused, kServiceLifecycle},
    RemoteRow{"reset", Refused,
              "deletes the data directory the running server stands on -- run it at the "
              "server's prompt, with the server stopped"},
    RemoteRow{"uninstall", Refused,
              "removes Apogee and the data directory the running server stands on -- run it at "
              "the server's prompt, with the server stopped"},
    RemoteRow{"update", Refused,
              "replaces the binary the running server is, and repairs the install it stands on "
              "-- run it at the server's prompt, with the server stopped"},
    RemoteRow{"config init", Refused,
              "the server cannot exist without a config to start from -- it already has one"},
    // --- another program's stdio protocol: refused ---------------------------
    RemoteRow{"mcp serve", Refused, kProtocol},
    RemoteRow{"__mcp-tools", Refused, kProtocol},
    // What may I use (59g): a door child runs under serve's root with no
    // scope of its own, so it would answer the unscoped document; the
    // caller's own is the route's.
    RemoteRow{"__capabilities", Refused,
              "a device or app reads what it may use from GET /v1/harness/capabilities, held "
              "to its own scope"},
    RemoteRow{"__device-tools", Refused,
              "a device's own tools offered over its driver's pipes (60b) -- a device offers "
              "them to its session with a tools line, never through the door"},
    RemoteRow{"__quantize", Refused,
              "one quantization run as a child of models quantize, its progress a protocol the "
              "parent reads -- run models quantize"},
    RemoteRow{"acp", Refused,
              "the Agent Client Protocol on its own stdio, run by an agent host such as Xcode -- "
              "never a device"},
    RemoteRow{"acp registration", Refused,
              "the fields an agent host on this machine takes, pasted at the server's own "
              "prompt"},
    // --- a terminal ----------------------------------------------------------
    RemoteRow{"tui", Refused, "the full-screen shell needs a terminal at the server"},
    RemoteRow{"agents edit", Refused, kEditor},
    RemoteRow{"symphonies edit", Refused, kEditor},
    // --- never on serve, and never over the network --------------------------
    RemoteRow{"chats recall", Refused,
              "recall is CLI-only (26l): nothing of it is reachable from the server"},
    RemoteRow{"auth add", Refused,
              "a literal secret is taken from this machine's own prompt alone, never over the "
              "network -- as PUT /v1/admin/auth/{id} takes it from a loopback peer only"},
    RemoteRow{"devices pair", Refused,
              "a pairing code is a live credential, said only on the server's own terminal "
              "(59a)"},
    RemoteRow{"apps pair", Refused,
              "a pairing code or an app's token is a live credential, and its scope is approved "
              "on the server's own terminal (59f)"},
    RemoteRow{"devices admin", Refused,
              "the mark is made at the server's Mac, never through any door: a device cannot "
              "mark itself or another (62g)"},
    // --- administering (62g): the server's settings and who may reach it -----
    // Run as a command, and only for a paired device its owner marked at the
    // server's Mac (`devices admin NAME on`); refused to every other device
    // and to every app, whatever its scope.
    RemoteRow{"config set-default-video", Administer, kAdminister},
    RemoteRow{"providers register", Administer, kAdminister},
    RemoteRow{"config migrate", Administer, kAdminister},
    RemoteRow{"config upgrade", Administer, kAdminister},
    RemoteRow{"config add-backend", Administer, kAdminister},
    RemoteRow{"config delete-backend", Administer, kAdminister},
    RemoteRow{"config rename-backend", Administer, kAdminister},
    RemoteRow{"config set-backend", Administer, kAdminister},
    RemoteRow{"config set-default", Administer, kAdminister},
    RemoteRow{"config set-default-embedding", Administer, kAdminister},
    RemoteRow{"config set-default-extraction", Administer, kAdminister},
    RemoteRow{"config set-default-vision", Administer, kAdminister},
    RemoteRow{"config set-default-transcription", Administer, kAdminister},
    RemoteRow{"config set-default-utility", Administer, kAdminister},
    RemoteRow{"config format", Administer, kAdminister},
    RemoteRow{"config set-permission", Administer, kAdminister},
    RemoteRow{"config set", Administer, kAdminister},
    RemoteRow{"config add-allowed-host", Administer, kAdminister},
    RemoteRow{"config delete-allowed-host", Administer, kAdminister},
    RemoteRow{"config delete-mcp-server", Administer, kAdminister},
    RemoteRow{"config add-graph", Administer, kAdminister},
    RemoteRow{"config delete-graph", Administer, kAdminister},
    RemoteRow{"config add-suite", Administer, kAdminister},
    RemoteRow{"config set-suite", Administer, kAdminister},
    RemoteRow{"config delete-suite", Administer, kAdminister},
    RemoteRow{"config set-default-suite", Administer, kAdminister},
    RemoteRow{"mcp create", Administer, kAdminister},
    RemoteRow{"mcp enable", Administer, kAdminister},
    RemoteRow{"mcp disable", Administer, kAdminister},
    RemoteRow{"auth clear", Administer, kAdminister},
    RemoteRow{"devices list", Administer, kAdminister},
    RemoteRow{"devices revoke", Administer, kAdminister},
    // What a local admin screen reads (62h): the waiting codes as views and
    // their cancel, and the renames -- never a mint, which pair alone does.
    RemoteRow{"devices pending", Administer, kAdminister},
    RemoteRow{"devices pending cancel", Administer, kAdminister},
    RemoteRow{"devices rename", Administer, kAdminister},
    RemoteRow{"apps list", Administer, kAdminister},
    RemoteRow{"apps scope", Administer, kAdminister},
    RemoteRow{"apps rename", Administer, kAdminister},
    RemoteRow{"apps revoke", Administer, kAdminister},
    // The people (63a): owner-only, as every administering row -- a member's
    // device is never marked, so no member reaches them. None mints a
    // credential: binding one is `devices pair --for` or `apps pair --for`.
    RemoteRow{"people list", Administer, kAdminister},
    RemoteRow{"people add", Administer, kAdminister},
    RemoteRow{"people rename", Administer, kAdminister},
    RemoteRow{"people remove", Administer, kAdminister},
    RemoteRow{"people access", Administer, kAdminister},
    // A person's own standing answers (63d): a device reads and forgets its
    // own person's, in their own process, as `datasets consent` -- a
    // member's are the owner's at the server's prompt.
    RemoteRow{"people grants", Command,
              "a person's own standing answers (63d): each device reads and forgets its own "
              "person's alone -- a member's are read and cleared at the server's own prompt"},
    // --- their own doors -----------------------------------------------------
    RemoteRow{"chat", Session, kSession},
    RemoteRow{"execute", Session, kSession},
    RemoteRow{"complete", Session, kSession},
    RemoteRow{"task run", Task, kTask},
    RemoteRow{"task resume", Task, kTask},
    RemoteRow{"task attach", Session,
              "a task's events: follow its log over the machine mode on the network, "
              "/v1/harness/machine, with net_attach (59e)"},
    // --- jobs: the verbs that run for minutes --------------------------------
    RemoteRow{"models pull", Job, "a download, then its conversions", true},
    RemoteRow{"datasets pull", Job, "a download", true},
    RemoteRow{"models convert", Job, "a conversion, in text"},
    RemoteRow{"models quantize", Job, "a conversion, in text"},
    RemoteRow{"datasets prepare", Job, "a conversion, in text"},
    RemoteRow{"embed ingest", Job, "an ingest, in text"},
    RemoteRow{"graph build", Job, "a build, in text"},
    RemoteRow{"graph update", Job, "a build, in text"},
    RemoteRow{"graph communities", Job, "a build, in text"},
    RemoteRow{"datasets synth", Job, "teacher calls, in text"},
    // The training precedent (the user's call, 2026-11-29): the server's GPU
    // or its gh login, on the person's act from their own device.
    RemoteRow{"train setup", Job, "the training precedent: the host's Python environment"},
    RemoteRow{"train run", Job, "the training precedent: a GPU job"},
    RemoteRow{"train eval", Job, "the training precedent: adapter inference"},
    // Relayed, not streamed: with `--output-format json` (65d) their one
    // document is the job's one `notice` line, the `[promote]` progress the
    // stderr tail's.
    RemoteRow{"train promote", Job, "the training precedent: what a served backend runs"},
    RemoteRow{"train rollback", Job, "the training precedent: what a served backend runs"},
    RemoteRow{"train pipeline run", Job, "the training precedent: a chain of GPU jobs", true},
    RemoteRow{"train pipeline resume", Job, "the training precedent: a chain of GPU jobs", true},
    RemoteRow{"train pipeline attach", Job, "follows a pipeline's log (65c)", true},
    RemoteRow{"train regime run", Job, "the training precedent: teacher calls and GPU jobs"},
    RemoteRow{"train cycle run", Job, "the training precedent: the scheduler's pass", true},
    RemoteRow{"train cycle halt", Job, "the training precedent: the cycle's state"},
    RemoteRow{"train cycle resume", Job, "the training precedent: the cycle's state"},
    RemoteRow{"bootstrap", Job, "the training precedent: runtimes installed and registered"},
    RemoteRow{"video generate", Job, "the training precedent: the host's GPU", true},
    RemoteRow{"video compose", Job, "the training precedent: the host's GPU", true},
    RemoteRow{"voice say", Job, "the training precedent: a voice model", true},
    RemoteRow{"symphonies play", Job, "the training precedent: the host's models, stage by stage"},
    RemoteRow{"review mr", Job, "the training precedent: posts through the host's gh or glab"},
    RemoteRow{"review sweep", Job, "the training precedent: posts through the host's gh or glab"},
    RemoteRow{"review targets add", Job, "the training precedent: the sweep's own config"},
    RemoteRow{"review targets delete", Job, "the training precedent: the sweep's own config"},
    // --- commands: every other leaf, run as typed -----------------------------
    RemoteRow{"__complete", Command, "a device's command line completes from the server"},
    RemoteRow{"__machine-schema", Command, "the schema of the build a device talks to"},
    RemoteRow{"version", Command},
    RemoteRow{"system", Command},
    RemoteRow{"check", Command, "the host's own facts: the person owns the host"},
    RemoteRow{"analyze", Command},
    RemoteRow{"providers scan", Command,
              "the host's own facts, a read -- with --register it administers"},
    RemoteRow{"config scan", Command,
              "the host's own facts, a read -- with --register it administers"},
    RemoteRow{"config get", Command, "a read of the server's settings"},
    RemoteRow{"config path", Command, "a read: where the config is"},
    RemoteRow{"mcp list", Command, "a read of the MCP servers"},
    RemoteRow{"mcp test", Command, "a read: whether an MCP server answers"},
    RemoteRow{"mcp presets", Command, "a read of the shipped presets"},
    RemoteRow{"auth list", Command, "a read: metadata only, never a key"},
    RemoteRow{"agents create", Command},
    RemoteRow{"agents delete", Command},
    RemoteRow{"agents list", Command},
    RemoteRow{"symphonies create", Command},
    RemoteRow{"symphonies delete", Command},
    RemoteRow{"symphonies list", Command},
    RemoteRow{"symphonies show", Command},
    RemoteRow{"knowledge capture", Command},
    RemoteRow{"knowledge link", Command},
    RemoteRow{"knowledge status", Command},
    RemoteRow{"knowledge delete", Command},
    RemoteRow{"knowledge share", Command},
    RemoteRow{"knowledge reindex", Command},
    RemoteRow{"knowledge query", Command},
    RemoteRow{"knowledge list", Command},
    RemoteRow{"knowledge info", Command},
    RemoteRow{"knowledge export", Command},
    RemoteRow{"graph delete", Command},
    RemoteRow{"graph dedupe", Command},
    RemoteRow{"graph list", Command},
    RemoteRow{"graph stats", Command},
    RemoteRow{"graph show", Command},
    RemoteRow{"graph report", Command},
    RemoteRow{"graph path", Command},
    RemoteRow{"graph explain", Command},
    RemoteRow{"graph neighbors", Command},
    RemoteRow{"graph query", Command},
    RemoteRow{"graph export html", Command},
    RemoteRow{"graph export graphml", Command},
    RemoteRow{"graph export mermaid", Command},
    RemoteRow{"datasets create", Command},
    RemoteRow{"datasets export", Refused,
              "the owner's own chats staged for their own review (61a): at their own machine, "
              "never through the door"},
    RemoteRow{"datasets review", Refused,
              "the owner reads their own staged chats (61a): at their own machine, never "
              "through the door"},
    RemoteRow{"datasets holdout", Refused,
              "the owner splits their own sessions into a training part and a held-out suite "
              "(61b): at their own machine, never through the door"},
    // A member's own say over their chats (63g): runs as them, in their
    // own process, and writes only their own root.
    RemoteRow{"datasets consent", Command},
    RemoteRow{"datasets delete", Command},
    RemoteRow{"datasets kits", Command},
    RemoteRow{"datasets list", Command},
    RemoteRow{"datasets info", Command},
    RemoteRow{"embed delete", Command},
    RemoteRow{"embed query", Command},
    RemoteRow{"embed list", Command},
    RemoteRow{"embed info", Command},
    RemoteRow{"models delete", Command},
    RemoteRow{"models repair", Command},
    RemoteRow{"models migrate", Command},
    RemoteRow{"models rename", Command},
    RemoteRow{"models list", Command},
    RemoteRow{"models info", Command},
    RemoteRow{"models status", Command},
    RemoteRow{"chats title", Command},
    RemoteRow{"chats delete", Command},
    RemoteRow{"chats compact", Command},
    RemoteRow{"chats list", Command},
    // What I used (63c): a member's child reads their own row alone.
    RemoteRow{"usage", Command},
    RemoteRow{"chats info", Command},
    RemoteRow{"chats show", Command},
    RemoteRow{"task halt", Command, "the request file reaches a served task too (59e)"},
    RemoteRow{"task cancel", Command, "the request file reaches a served task too (59e)"},
    RemoteRow{"task status", Command},
    RemoteRow{"task list", Command},
    RemoteRow{"task recipes", Command},
    RemoteRow{"task recipes show", Command},
    RemoteRow{"review skills list", Command},
    RemoteRow{"review skills show", Command},
    RemoteRow{"train versions", Command},
    RemoteRow{"train status", Command},
    RemoteRow{"train regime list", Command},
    RemoteRow{"train regime show", Command},
    RemoteRow{"train pipeline list", Command},
    RemoteRow{"train pipeline show", Command},
    RemoteRow{"train pipeline status", Command},
    RemoteRow{"train cycle status", Command},
};

/// The flags that turn a read into administering (62g), matched by word as
/// the exec line matches: each changes the server's files or settings.
constexpr std::array kFlags{
    AdministerFlag{"check", "--fix",
                   "repairs the server's install and files -- administering (62g)"},
    AdministerFlag{"providers scan", "--register",
                   "registers what it finds into the server's config -- administering (62g)"},
    AdministerFlag{"config scan", "--register",
                   "registers the store's models into the server's config -- administering "
                   "(62g)"},
    // The owner's view of whose data is whose (63b): metadata of other
    // people's chats and tasks -- never a member's, whose device is never
    // marked.
    AdministerFlag{"chats list", "--person",
                   "the owner's view of other people's chats, as metadata -- administering "
                   "(63b)"},
    // Whose chats a dataset reads (63g): the owner's word alone.
    AdministerFlag{"datasets create", "--person",
                   "the owner naming whose chats a dataset reads -- administering (63g)"},
    AdministerFlag{"task list", "--person",
                   "the owner's view of other people's tasks, as metadata -- administering "
                   "(63b)"},
    // Whose usage (63c): everyone's is the owner's; a caller reads its own
    // with no --person.
    AdministerFlag{"usage", "--person",
                   "the owner's view of what each person used -- administering (63c)"},
};

/// Whether `word` is `flag`, alone or with its value joined by `=`.
[[nodiscard]] bool names_flag(std::string_view word, std::string_view flag) {
    return word == flag ||
           (word.size() > flag.size() && word.starts_with(flag) && word[flag.size()] == '=');
}

/// Every leaf under `app` and every group, as "parent child" words.
void collect(const CLI::App& app, const std::string& prefix, std::vector<std::string>& leaves,
             std::vector<std::string>& groups) {
    for (const CLI::App* child : app.get_subcommands({})) {
        const std::string words =
            prefix.empty() ? child->get_name() : prefix + " " + child->get_name();
        if (child->get_subcommands({}).empty()) {
            leaves.push_back(words);
        } else {
            groups.push_back(words);
            collect(*child, words, leaves, groups);
        }
    }
}

/// The app `words` name under `root`, or null.
[[nodiscard]] const CLI::App* find_app(const CLI::App& root, const std::string& words) {
    const CLI::App* at = &root;
    for (const std::string& word : line_tokens(words).words) {
        const CLI::App* next = nullptr;
        for (const CLI::App* child : at->get_subcommands({})) {
            if (child->get_name() == word) {
                next = child;
            }
        }
        if (next == nullptr) {
            return nullptr;
        }
        at = next;
    }
    return at;
}

/// Whether `app` takes `--output-format stream-json`.
[[nodiscard]] bool takes_stream_json(const CLI::App& app) {
    const CLI::Option* format = app.get_option_no_throw("--output-format");
    return format != nullptr && format->get_type_name().find("stream-json") != std::string::npos;
}

/// Whether the words of `prefix` begin `argv`.
[[nodiscard]] bool begins(const std::vector<std::string>& prefix,
                          const std::vector<std::string>& argv) {
    if (prefix.empty() || prefix.size() > argv.size()) {
        return false;
    }
    return std::equal(prefix.begin(), prefix.end(), argv.begin());
}

}  // namespace

std::span<const RemoteRow> remote_rows() noexcept {
    return kRows;
}

std::span<const AdministerFlag> administer_flags() noexcept {
    return kFlags;
}

const std::vector<std::string>& administered_families() {
    static const std::vector<std::string> families = [] {
        std::vector<std::string> out = scope::administer_families();
        out.insert(out.end(), {"mcp", "providers", "serve"});
        return out;
    }();
    return families;
}

httpserver::DoorVerdict remote_door(const std::vector<std::string>& argv) {
    return remote_door(argv, kRows);
}

httpserver::DoorVerdict remote_door(const std::vector<std::string>& argv,
                                    std::span<const RemoteRow> rows) {
    httpserver::DoorVerdict verdict;
    if (argv.empty()) {
        verdict.reason = "nothing to run: argv names no command";
        return verdict;
    }
    if (argv.front().starts_with("-")) {
        verdict.reason =
            "'" + argv.front() +
            "' is a root flag, and a door command runs under the server's own root and "
            "config -- send the command's own words";
        return verdict;
    }
    const RemoteRow* best = nullptr;
    std::size_t best_size = 0;
    for (const RemoteRow& row : rows) {
        const std::vector<std::string> words = line_tokens(row.words).words;
        if (words.size() > best_size && begins(words, argv)) {
            best = &row;
            best_size = words.size();
        }
    }
    if (best == nullptr) {
        verdict.reason = "'" + argv.front() +
                         "' names no command the door runs -- name the command and its verb "
                         "(GET /v1/harness/commands lists them)";
        return verdict;
    }
    verdict.kind = best->kind;
    verdict.words = std::string{best->words};
    verdict.streams = best->streams;
    // A read that a flag turns into administering (62g): the flag's row.
    if (best->kind == Command) {
        for (const AdministerFlag& flag : kFlags) {
            if (flag.words != best->words) {
                continue;
            }
            const bool named =
                std::any_of(argv.begin() + static_cast<std::ptrdiff_t>(best_size), argv.end(),
                            [&](const std::string& word) { return names_flag(word, flag.flag); });
            if (named) {
                verdict.kind = Administer;
                verdict.words = std::string{flag.words} + " " + std::string{flag.flag};
                verdict.reason = std::string{flag.detail};
                return verdict;
            }
        }
    }
    if (best->kind != Command && best->kind != Job) {
        verdict.reason = std::string{best->detail};
    }
    return verdict;
}

nlohmann::json remote_commands_json() {
    nlohmann::json data = nlohmann::json::array();
    for (const RemoteRow& row : kRows) {
        nlohmann::json out{{"words", std::string{row.words}},
                           {"door", std::string{httpserver::to_string(row.kind)}}};
        if (row.kind != Command && row.kind != Job) {
            out["reason"] = std::string{row.detail};
        }
        if (row.kind == Job) {
            out["stream"] = row.streams ? "stream-json" : "relay";
        }
        data.push_back(std::move(out));
    }
    // The flags that administer (62g), each a row of its own words.
    for (const AdministerFlag& flag : kFlags) {
        data.push_back(
            nlohmann::json{{"words", std::string{flag.words} + " " + std::string{flag.flag}},
                           {"door", std::string{httpserver::to_string(Administer)}},
                           {"reason", std::string{flag.detail}},
                           {"flag", std::string{flag.flag}}});
    }
    return data;
}

std::vector<std::string> remote_law_violations(const CLI::App& root) {
    return remote_law_violations(root, kRows);
}

std::vector<std::string> remote_law_violations(const CLI::App& root,
                                               std::span<const RemoteRow> rows) {
    std::vector<std::string> violations;
    std::vector<std::string> leaves;
    std::vector<std::string> groups;
    collect(root, {}, leaves, groups);
    if (leaves.empty()) {
        violations.emplace_back("no subcommands registered -- the law would pass vacuously");
        return violations;
    }
    const auto row_for = [rows](std::string_view words) -> const RemoteRow* {
        const auto found = std::ranges::find(rows, words, &RemoteRow::words);
        return found == rows.end() ? nullptr : &*found;
    };
    for (const std::string& leaf : leaves) {
        if (row_for(leaf) == nullptr) {
            violations.push_back("'" + leaf +
                                 "' has no network-door classification -- a command, a job, its "
                                 "own door, or refused with its reason (59d)");
        }
    }
    std::set<std::string_view> seen;
    for (const RemoteRow& row : rows) {
        const std::string named = "'" + std::string{row.words} + "'";
        if (!seen.insert(row.words).second) {
            violations.push_back("the network door classifies " + named + " twice");
        }
        const CLI::App* app = find_app(root, std::string{row.words});
        if (app == nullptr || row.words.empty()) {
            violations.push_back("the network door classifies " + named +
                                 ", which no longer exists");
            continue;
        }
        if (row.kind != Command && row.kind != Job && row.detail.empty()) {
            violations.push_back(named + " is " + std::string{httpserver::to_string(row.kind)} +
                                 " on the network door with no reason said");
        }
        if (row.kind == Job && row.streams && !takes_stream_json(*app)) {
            violations.push_back(named +
                                 " is a streamed job, and takes no --output-format stream-json");
        }
        if (row.kind == Job && !row.streams && takes_stream_json(*app)) {
            violations.push_back(named +
                                 " takes --output-format stream-json, and is relayed as text -- "
                                 "mark it streamed");
        }
        if (row.kind != Job && row.streams) {
            violations.push_back(named + " is marked streamed, and is no job");
        }
    }
    // The administering families (62g): every leaf administers, is a read
    // named so, or is refused -- never a job, a session or a task, and a new
    // leaf in them fails until it is classified.
    const std::vector<std::string>& families = administered_families();
    const auto family_of = [](std::string_view words) {
        return std::string{words.substr(0, words.find(' '))};
    };
    for (const RemoteRow& row : rows) {
        const std::string named = "'" + std::string{row.words} + "'";
        const bool administered =
            std::ranges::find(families, family_of(row.words)) != families.end();
        if (row.kind == Administer && !administered) {
            violations.push_back(named +
                                 " administers outside the administering families -- they are " +
                                 "the one list (scope::administer_families, 62g)");
        }
        if (!administered) {
            continue;
        }
        if (row.kind == Job || row.kind == Session || row.kind == Task) {
            violations.push_back(named + " is in an administering family and is " +
                                 std::string{httpserver::to_string(row.kind)} +
                                 " on the network door -- administer, a named read, or refused "
                                 "(62g)");
        }
        if (row.kind == Command && row.detail.empty()) {
            violations.push_back(named +
                                 " runs for every device in an administering family with nothing "
                                 "said -- name the read, or administer it (62g)");
        }
    }
    for (const AdministerFlag& flag : kFlags) {
        const CLI::App* app = find_app(root, std::string{flag.words});
        if (app == nullptr || app->get_option_no_throw(std::string{flag.flag}) == nullptr) {
            violations.push_back("the network door's administering flag '" +
                                 std::string{flag.words} + " " + std::string{flag.flag} +
                                 "' names no such option");
        }
    }
    // Every exec-line refusal is refused here too, or sent to its own door:
    // what the shell will not run as a child, the network does not either.
    for (const ShellRefusal& refusal : shell_refusals()) {
        const std::vector<std::string> words = line_tokens(refusal.words).words;
        for (const std::string& leaf : leaves) {
            const std::vector<std::string> leaf_words = line_tokens(leaf).words;
            if (!begins(words, leaf_words)) {
                continue;
            }
            // An exact refusal is the command itself, never a verb under it
            // (62a): that verb's own row decides.
            if (refusal.exact && leaf_words.size() > words.size()) {
                continue;
            }
            const httpserver::DoorVerdict verdict = remote_door(leaf_words, rows);
            if (verdict.kind == Command || verdict.kind == Job || verdict.kind == Administer) {
                violations.push_back("the shell refuses '" + std::string{refusal.words} +
                                     "', and the network door would run '" + leaf + "'");
            }
        }
    }
    return violations;
}

}  // namespace apogee::commands
