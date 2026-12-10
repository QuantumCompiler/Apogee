#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cli/command.h"
#include "contracts/config.h"
#include "contracts/paths.h"
#include "platform/child_process.h"

/// The hidden `apogee __complete` verb — the shell-completion protocol.
///
/// **Why a verb rather than static completion files.** The interesting things
/// to complete are not fixed: backend names come from the user's config, and a
/// completion file generated at build time cannot know them. So the small
/// per-shell stubs Apogee installs (cobra's protocol) do nothing but call back
/// into the binary — and `apogee complete -m <TAB>` offers the backends this
/// user actually has, and keeps working after they add one.
///
/// **Output contract.** One candidate per line on stdout, nothing else. Errors
/// are silent and produce no candidates: a completion handler that prints a
/// diagnostic corrupts the user's command line, and a broken config should make
/// tab-completion unhelpful, never disruptive.
namespace apogee::commands {

/// What is being completed, derived from the words before the cursor.
struct CompletionRequest {
    /// Words after the program name, up to but excluding the one being typed.
    std::vector<std::string> words;

    /// The partial word under the cursor. May be empty.
    std::string current;
};

/// What an argument's value is, as far as completion is concerned.
///
/// Every argument has one, read from what the command declared -- never from a
/// list here. Untagged means free text, because most arguments are: of the
/// ~230 options, about thirty take a path.
enum class ValueKind : std::uint8_t {
    /// Free text, a number, a name: nothing to offer, so the shell is told what
    /// the word is instead. Offering the working directory's files for
    /// `--model` -- what happened before -- reads as a suggestion.
    Text,
    /// A filesystem path is an accepted form -- declared `kPathValue`, or
    /// validated as a file or directory. The shell's own file completion.
    Path,
    /// One of a fixed set the parser validates (`CLI::IsMember`), read from
    /// that validator: `config add-backend --type`.
    Choice,
    /// A configured backend's name -- declared `kBackendValue`: the keys
    /// alone, as `models list`'s BACKEND column shows them.
    Backend,
    /// What a session runs -- declared `kBackendOrModelValue`: the keys, each
    /// roster's `<key>:` shelf, a roster id once typed (45a's namespaces).
    Model,
    /// The name of something that exists -- a collection, a chat, a model,
    /// a run -- declared with one of `kNameValues`, listed by a
    /// `CompletionSources`.
    Names,
};

/// What one flag's value, or one positional, takes.
struct ValueSpec {
    ValueKind kind = ValueKind::Text;
    /// The accepted values, for `ValueKind::Choice`.
    std::vector<std::string> choices{};
    /// Which names, for `ValueKind::Names`: the declared type name.
    std::string source{};
    /// A comma-separated list -- a type ending `,...` (`kCollectionListValue`,
    /// `word_list_value`), or split by the parser (`->delimiter(',')`): only
    /// the word after the last comma is completed, and what the list already
    /// holds is not offered again.
    bool list = false;
    /// What follows a `KEY=` choice's `=`, a comma-separated list of these
    /// (`--toolset chat=fs,git`): a second set after the keys, declared with
    /// `keyed_words_value`. Empty for every other value.
    std::vector<std::string> key_values{};
    /// The declared type name as written -- `TEXT`, `INT`, `COLLECTION` --
    /// so a test can tell free text from a number.
    std::string type{};
    /// What the word is -- `--model TEXT: Model name` -- for a shell that can
    /// show it when there is nothing to offer.
    std::string hint{};
};

/// What the parser knows about one command: its verbs, its flags, and what
/// each of its arguments takes -- at every depth.
///
/// Gathered from the live `CLI::App` tree rather than restated here. A hand-kept
/// list is the same drift the layout contract exists to prevent, one level
/// down, and it happened: this protocol once read only the top level and kept
/// `config`'s verbs by hand, so `models <TAB>` offered nothing and the `config`
/// list was four verbs behind. Nobody files a bug about tab-completion being
/// slightly less helpful.
struct CommandSpec {
    std::string name;
    /// Every accepted spelling, `-m` and `--model` alike, dashes included.
    std::vector<std::string> flags;
    /// The spellings that consume the next word, and what that word is. A flag
    /// not here takes no value, so the next word is never mistaken for one.
    std::map<std::string, ValueSpec> values{};
    /// The positionals, in order.
    std::vector<ValueSpec> positionals{};
    /// Whether the last positional takes any number of words.
    bool last_positional_repeats = false;
    /// Other names the parser accepts (`kn` for `knowledge`). Recognised on the
    /// line, never offered: offering both would double every list.
    std::vector<std::string> aliases{};
    /// Visible subcommands. Hidden ones (`group("")`) are left out at every
    /// depth -- they are protocols, not features.
    std::vector<CommandSpec> subcommands{};
};

/// What a menu shows beside one candidate (45b): its heading and one line,
/// from the reads that already render publicly. In the process only -- the
/// wire (`render_completion`) never prints it.
struct CandidateNote {
    std::string group;
    std::string description{};
};

/// What to offer for one word, and what the shell should do when that is
/// nothing.
struct Completion {
    std::vector<std::string> candidates{};
    /// Each candidate's note, parallel to `candidates` -- or empty, for a
    /// kind that has none to give (45b).
    std::vector<CandidateNote> notes{};
    /// The word is a path: the shell's own file completion is the answer.
    bool files = false;
    /// What the word is, when nothing can be offered for it.
    std::string hint{};
};

/// What the words before the cursor already say, for a list that depends on
/// them: `models convert <model> --from <TAB>` offers that model's ids.
struct CompletionContext {
    const harness::Config* config = nullptr;
    /// The file `config` was loaded from -- empty when none was, a config
    /// that would not load among them -- for a kind that asks of it as its
    /// verb asks: `--mcp-serve`'s, judging the entry an edit would leave and
    /// building the one provider it names with the install's keys (CLI-M64).
    std::filesystem::path config_path{};
    /// The positionals given so far to the command in play, in order.
    std::vector<std::string> positionals;
    /// The value each flag was given, by the spelling used -- the last one
    /// when a flag repeats. A flag that takes no value is here with an empty
    /// one, so a list can ask whether it was given (`--mlx`).
    std::map<std::string, std::string> flags;
    /// Every flag given a value, with it, in the order the line gives them
    /// -- a repeated flag each time, where `flags` keeps the last (APG-32:
    /// `symphonies create`'s stages, one `--stage` each).
    std::vector<std::pair<std::string, std::string>> given{};
    /// Whether this build can start other programs (57k), for a kind that
    /// offers only what a session registers (`OFFERED_TOOL`). The platform's
    /// answer by default; a test sets it to see either side on any host.
    bool child_processes = platform::supports_child_processes();
    /// The subcommands the walk descended into, in order, each by its name
    /// (`task`, `run`): which verb the line is for, for a kind whose offer
    /// differs between verbs -- `complete`'s suite pin, fixed for its one
    /// run, which a session verb's `/suite` can move (CLI-M36). Empty at the
    /// top level and on a session's own line.
    std::vector<std::string> command{};
    /// The line reached `--`: every word after it is a positional, so a name
    /// starting with a dash is read as a name there and nowhere else -- what
    /// a kind offering such names asks before it offers one (CLI-M45).
    bool options_ended = false;
};

/// The names of one kind that exist now.
struct NameList {
    std::vector<std::string> names;
    /// The kind also accepts a path: when no name matches what is typed, the
    /// shell's file names are the answer.
    bool paths = false;
    /// Said instead when there is none to offer, e.g. "none yet -- 'apogee
    /// embed ingest' makes one".
    std::string none;
    /// The source's order is the order (45a): chats newest first, the model
    /// store by format, then name. Otherwise the one ordering rule
    /// (`order_names`) decides.
    bool as_listed = false;
    /// The note each name has for a menu (45b), by name; a name with none
    /// shows bare.
    std::map<std::string, CandidateNote> notes;
};

/// Lists a name kind (`kNameValues`). Injected, so the protocol stays pure and
/// the test for it needs no disk; `default_completion_sources` reads the real
/// config and data directory. A source that throws offers nothing.
using CompletionSources =
    std::function<NameList(std::string_view kind, const CompletionContext& context)>;

/// The environment variable a stub sets to receive the directive line (see
/// `render_completion`). A stub that does not set it gets bare candidates, so
/// a stub and a binary from different releases still work together -- and
/// they do get out of step: the stubs and the binary are installed separately.
inline constexpr const char* kCompletionProtocolVar = "APOGEE_COMPLETION_PROTOCOL";

/// What to offer for `request`, given `config` and the command tree under
/// `root`.
///
/// Pure: takes the config and the tree rather than reading either, so the
/// whole protocol is testable without a config file or a parser.
///
/// Names come from `sources`; without one, a name kind says what it wants, as
/// free text does. `config_path` is the file `config` was loaded from, for
/// the kinds that ask of it (`CompletionContext::config_path`); empty, none
/// is read.
[[nodiscard]] Completion complete_words(const CompletionRequest& request,
                                        const harness::Config& config, const CommandSpec& root,
                                        const CompletionSources& sources = {},
                                        const std::filesystem::path& config_path = {});

/// `complete_words(...).candidates`.
[[nodiscard]] std::vector<std::string> completion_candidates(const CompletionRequest& request,
                                                             const harness::Config& config,
                                                             const CommandSpec& root,
                                                             const CompletionSources& sources = {});

/// The protocol's output. Bare: one candidate per line. With directives, the
/// first line says what the rest mean -- `:values` (the candidates follow),
/// `:files` (complete a path), or `:hint <text>` (nothing to offer; show the
/// text) -- so a shell never falls back to file names for a word that is not
/// a path.
[[nodiscard]] std::string render_completion(const Completion& completion, bool directives);

/// Reads the whole command tree out of a parser; the root has an empty name.
[[nodiscard]] CommandSpec specs_from_app(const CLI::App& app);

/// The root flag a typed line carries before its verb (M10) -- `--dev`,
/// `--test`, `--release` or `--custom <file>` -- when it carries exactly one
/// the root chain accepts; otherwise none. `apogee --dev models delete <TAB>`
/// must offer the dev root's models, since those are what the verb will take
/// (ADR 0007: what completion offers, the command accepts). A doubtful line
/// completes from the default root: completion never errors.
[[nodiscard]] std::optional<harness::RootFlag> typed_root_flag(
    const std::vector<std::string>& words, const CommandSpec& root);

/// Filters `candidates` to those starting with `prefix`.
[[nodiscard]] std::vector<std::string> filter_prefix(const std::vector<std::string>& candidates,
                                                     std::string_view prefix);

/// The one ordering rule (45a), for every list of names a completion offers:
/// case-insensitively -- `Llama` beside `glm` by its letter, never exiled
/// behind the lowercase ones -- the bytes breaking a tie so the order is
/// total, and repeats dropped.
void order_names(std::vector<std::string>& names);

/// `names` with repeats dropped, the first of each kept: for a source whose
/// order is the order (`NameList::as_listed`).
void drop_repeats(std::vector<std::string>& names);

/// Where a model word's candidates come from (45a): the configured backend
/// keys; each shelf -- a key whose entry names its model, with the roster
/// its type lists in the cache, offered as `<key>:` and completed as
/// `<key>:<model>` (34's spelling); and the roster ids a bare word runs,
/// each listed by exactly one configured type, so every one of them
/// resolves when typed (33).
struct ModelShelves {
    std::vector<std::string> keys;
    std::map<std::string, std::vector<std::string>> shelves;
    std::vector<std::string> roster_ids;
};

/// The shelves `config` and the cached rosters make -- the cache read, never
/// fetched.
[[nodiscard]] ModelShelves model_shelves(const harness::Config& config);

/// Everything a model word can be, in the one order (45a): the configured
/// keys, then each shelf's `<key>:`, then the bare roster ids -- each band
/// in `order_names`' order.
[[nodiscard]] std::vector<std::string> model_bands(const ModelShelves& shelves);

/// A model word's candidates (45a), the map before the territory: for an
/// empty word the configured keys and each shelf's `<key>:`; past a shelf's
/// colon that shelf, as `<key>:<model>`; any other typed word, everything
/// starting with it (`model_bands`), so a bare roster id still completes
/// once typed.
[[nodiscard]] std::vector<std::string> model_candidates(const ModelShelves& shelves,
                                                        std::string_view typed);

/// What a menu shows beside each model candidate (45b), from the public
/// reads: a configured key's type and model or file, under `configured` --
/// or `local`, for weights on this machine; a shelf, a pin and a bare id
/// under their roster with the day it was fetched, a pin or an id by its
/// vendor's name for it. The cache read, never fetched.
[[nodiscard]] std::vector<CandidateNote> model_notes(const harness::Config& config,
                                                     const std::vector<std::string>& candidates);

/// The order a menu draws its groups in (45b): `configured` first, `local`
/// last, the rosters between as each first appears, the ungrouped after all
/// -- as a permutation of `groups`' indices, stable within a group.
[[nodiscard]] std::vector<std::size_t> menu_order(const std::vector<std::string>& groups);

class CompleteProtocolCommand final : public Command {
public:
    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;
};

}  // namespace apogee::commands
