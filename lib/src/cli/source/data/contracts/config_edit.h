#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/config.h"
#include "platform/file_lock.h"

/// The config engine's write path: line-oriented text surgery.
///
/// # Why not just re-serialize the struct
///
/// Because the comments ARE the documentation. A config file's commented-out
/// examples and field explanations are most of its value to the person editing
/// it, and every mainstream YAML library -- yaml-cpp included -- drops comments
/// on parse and reorders keys on emit. Load-modify-save would silently delete
/// the user's file contents. So Apogee never marshals a Config back to disk:
/// it locates the affected lines and splices them, leaving every other byte
/// exactly as it was. (toml++ would not have helped either -- comment
/// preservation there is an open, unimplemented request.)
///
/// # The Core constraint this exists to satisfy
///
/// EVERY config mutation, from EVERY surface, forever, goes through these
/// helpers -- an edit made over HTTP must be byte-identical to the same edit
/// made from the CLI. That is not an aspiration to audit later; it is cheap
/// only because these functions exist before the surfaces that will call them.
///
/// # Shape
///
/// The transforms are PURE: text in, text out, no filesystem -- deliberately,
/// rather than each helper reading, editing, and writing in one function.
/// Separating them is what lets the golden-file suite run with no filesystem
/// at all, and it is what makes the two guarantees below implementable:
///
///   * every edit is validated by RE-PARSING its own output before it lands;
///   * a failed edit leaves the file untouched (write-temp-then-rename);
///   * two edits at once take turns under a lock beside the file, so neither
///     writes over the other's change (55f).
///
/// All three live in edit_config_file(), which is the only thing here that
/// writes.
///
/// # The layouts the line editor edits (CLI-M44)
///
/// The transforms are defined over YAML text in the layout they write: every
/// mapping level 2 spaces in from its key (entries under a section at 2, their
/// fields at 4), a list's `- ` items at their key's own indent or deeper, a key
/// written bare (`key:`). A section an edit looks up in any other indent, and
/// a key it looks for written quoted or spaced (`"backends":`, `models :`), is
/// refused by name with `apogee config migrate` named -- the edit never reads
/// it as absent, nor writes a second key beside it the loader never reads. A
/// section the edit does not look up may be in any layout. A YAML config's
/// first document is the one edited: a new section goes before a final `...`,
/// and a later document holding content is refused, naming the hand edit. A
/// text that is not UTF-8 (a UTF-16 or UTF-32 mark or pattern, a NUL byte) is
/// refused in either format, naming its encoding; a UTF-8 byte-order mark is
/// kept. A JSONC config reaches the transforms through the bridge, which
/// writes their layout, so its edits are as before.
namespace apogee::harness {

/// Raised when an edit cannot be applied: entry missing, name collision,
/// section malformed. Distinct from ConfigError (a *parse* failure) so a
/// caller can tell "your config is broken" from "that edit does not apply".
class ConfigEditError : public std::runtime_error {
public:
    explicit ConfigEditError(const std::string& message) : std::runtime_error(message) {}
};

// ---------------------------------------------------------------------------
// Pure transforms. Each takes the whole file's text and returns the whole
// file's new text. None of them touch the filesystem.
// ---------------------------------------------------------------------------

/// Names of the entries under `section:`, as written.
///
/// Only ACTIVE entries -- a commented-out example is not an entry, which is
/// what lets a template ship `# embedder:` without it counting as configured.
[[nodiscard]] std::vector<std::string> section_entry_names(std::string_view content,
                                                           std::string_view section);

/// An existing name that case-insensitively equals `candidate` without being
/// byte-identical to it, or nullopt.
///
/// Names are compared case-insensitively, so adding "Qwen3" beside an existing
/// "qwen3" would make two entries that name one backend. Apogee rejects the
/// add and names the conflict instead.
[[nodiscard]] std::optional<std::string> fold_collision(const std::vector<std::string>& existing,
                                                        std::string_view candidate);

/// Adds a `backends:` entry, appended at the end of that section.
///
/// Creates the section when absent. Throws ConfigEditError on a case-fold
/// collision, or when the name already exists and `force` is false; with
/// `force` the existing entry is replaced in place of being duplicated.
[[nodiscard]] std::string append_backend(std::string_view content, std::string_view name,
                                         const BackendConfig& backend, bool force);

/// Removes a `backends:` entry: its key line, its field lines, and the single
/// blank separator line above it when there is one -- which makes this the
/// exact inverse of append_backend, so add-then-delete is byte-identical.
///
/// One documented exception: if the file did not end in a newline, appending
/// gave its final line one (nothing can follow an unterminated line), and
/// deleting cannot know to take it back. Every other byte round-trips.
///
/// A comment block sitting above the entry is deliberately LEFT BEHIND. It may
/// document the section rather than the entry, and an orphaned comment is
/// trivially recoverable where a deleted one is not.
///
/// Throws ConfigEditError when the entry is not found. Matching is
/// case-insensitive, and the entry is removed under the name the file
/// actually spells.
[[nodiscard]] std::string delete_backend(std::string_view content, std::string_view name);

/// Adds an `embeddings:` entry -- a RAG collection -- appended at the end of
/// that section, creating the section when absent.
///
/// The same shape and the same rules as append_backend, and the same
/// implementation underneath: the collision check, the placement above
/// trailing comments, and the blank separator that delete_embedding removes
/// again. `apogee embed ingest` calls this the first time it sees a
/// collection, which is the one config write in Apogee that a user did not
/// type `config` to get -- so it is held to the same byte-diff guarantee, and
/// a failure to register is reported and never fails the ingest.
[[nodiscard]] std::string append_embedding(std::string_view content, std::string_view name,
                                           const EmbeddingConfig& collection, bool force);

/// Removes an `embeddings:` entry. The exact inverse of append_embedding, with
/// the same documented exception for a file that did not end in a newline.
[[nodiscard]] std::string delete_embedding(std::string_view content, std::string_view name);

/// Sets `embeddings.<collection>.graph.enabled`, replacing the value in
/// place (keeping any trailing comment) or inserting a `graph:` block with
/// the one field at the end of the entry. Scoped to the `embeddings:`
/// section: the same name under `backends:` is never touched. The one path
/// by which the first successful `graph build` -- CLI or HTTP -- records
/// that a collection's graph exists, so the two are byte-identical.
///
/// Throws ConfigEditError when the section or the entry is missing.
[[nodiscard]] std::string set_embedding_graph_enabled(std::string_view content,
                                                      std::string_view collection, bool enabled);

/// Sets `graphs.<name>.mcp_serve` and `embeddings.<name>.mcp_serve` (58d)
/// -- the refresh `apogee mcp serve` may run on that entry -- to the
/// comma-separated `value` as a flow list: replaced where it stands (a
/// comment after it kept) or written after the entry's last field; an empty
/// `value` takes the listing back, the line removed. Each kind's names are
/// the loader's question, asked on the edit's own re-parse. Throws
/// ConfigEditError for a value that is no list of names, or an entry not in
/// the config.
[[nodiscard]] std::string set_graph_mcp_serve(std::string_view content, std::string_view name,
                                              std::string_view value);
[[nodiscard]] std::string set_embedding_mcp_serve(std::string_view content, std::string_view name,
                                                  std::string_view value);

/// Sets `backends.<name>.model_path` to `path`, replacing the value in place
/// (keeping any trailing comment) or inserting the field right after
/// `type:` when the entry has none. Scoped to the `backends:` section: a
/// same-named collection, agent or graph is never touched. The one path by
/// which `train promote` repoints an existing local backend at the new
/// version and `train rollback` repoints it at the previous one -- so the
/// edit is byte-exact and the entry's other fields and comments survive.
///
/// Throws ConfigEditError when the section or the entry is missing.
/// `value`, text, as YAML writes it to read back as exactly that text: quoted
/// when YAML would otherwise misread it -- empty, leading or trailing space,
/// any of `:#{}[]&*!|>'"%@\`,` or a control character, or a bare
/// boolean/null word -- or when the JSONC bridge would read it as something
/// other than text: a number (`1.50`, `1e3`) or `~` (57e). Quoted, a newline,
/// a carriage return and a tab are written as `\n`, `\r` and `\t` and any
/// other control character as `\xNN`, so the value stays on its line (57e).
/// Erring toward quoting is deliberate -- an api_key of `${VAR}` or a Windows
/// model_path with a drive colon must survive a round trip, and a needlessly
/// quoted string reads the same to the loader. Every text value this file
/// writes goes through it, which is why it is public: a test that pins the
/// written bytes must apply the same rule. A number a field's loader reads
/// as one (`max_tokens`) is written plain instead (`backend_text_fields`).
[[nodiscard]] std::string yaml_scalar(std::string_view value);

[[nodiscard]] std::string set_backend_model_path(std::string_view content, std::string_view name,
                                                 std::string_view path);

/// The same edit for `mmproj_path`, the vision projector a llamacpp model
/// reads images with. Placed after `model_path` when the entry has none yet.
[[nodiscard]] std::string set_backend_mmproj_path(std::string_view content, std::string_view name,
                                                  std::string_view path);

/// Renames backend `old_name` to `new_name` (46a), and every reference to
/// it, in one edit: the entry's key where it stands -- its fields, its
/// comments and its place in the file kept -- and each value naming it at
/// one of `backend_reference_paths()`, replaced where it stands. Nothing
/// else in the file moves. The key and every reference are matched case
/// aside, as the loader compares names (CLI-M54): `FOO` names backend `foo`,
/// a whole value always, so `food` never does; a reference that already
/// reads as `new_name` (a change of case) is left as written.
///
/// Throws ConfigEditError when `old_name` is no backend, `new_name` is taken
/// (folded, as `append_backend` refuses a name -- a change of case to the
/// backend's own allowed) or cannot name one, or the two are the same.
[[nodiscard]] std::string rename_backend(std::string_view content, std::string_view old_name,
                                         std::string_view new_name);

/// Where a backend's name is referenced in the config (46a), each a path of
/// keys with `*` for any entry or item: the role pointers under `models:`,
/// every suite member (a key, or a mapping's `backend`), a collection's
/// `backend`, `rerank` and graph `extract_backend`, a named graph's
/// `extract_backend`, an agent's `model`, a regime's `teacher`, the training
/// judge and the cycle's backend, judge and session sources. What
/// `rename_backend` rewrites.
[[nodiscard]] std::vector<std::vector<std::string>> backend_reference_paths();

/// A backend entry's fields `config set-backend` edits (46b): every field the
/// entry's schema reads, but its key and its `api_key` -- a key is stored
/// with `auth add` alone. One flag each, held to `add-backend`'s by a test.
/// Since 55g it is `backend_entry_keys()` but `api_key`, the one declaration
/// the loader, `config get` and its completion read too.
[[nodiscard]] std::vector<std::string_view> backend_editable_fields();

/// The editable backend fields whose value is text (57e) -- `model`, the
/// paths, a prompt, a word from a set -- written through `yaml_scalar`, so a
/// model named `1.50` stays the string "1.50" in a JSONC config. Every other
/// editable field is a number, written plain so `9` stays 9, or a list
/// (`server_tools`, `mcp_serve`, `adapters`) written as one.
[[nodiscard]] std::vector<std::string_view> backend_text_fields();

/// Sets `backends.<name>.<field>` to `value` in place (46b): the value token
/// replaced where it stands, a comment after it kept, or the field written
/// after `type:` when the entry has none -- every other byte as it was. An
/// empty `value` removes the field's line (`type` cannot be cleared).
/// Throws ConfigEditError for a field no backend has, `api_key` (the
/// secrets rule: a key is never taken on the command line), or a backend
/// not in the config.
[[nodiscard]] std::string set_backend_field(std::string_view content, std::string_view name,
                                            std::string_view field, std::string_view value);

/// Sets `backends.<name>.adapters` to `adapters` in place (53a): the whole
/// value replaced where it stands -- a flow list on its line, or a block
/// list's lines under it -- as one flow list, `{path, scale, base_sha256}`
/// each (the pin left out where an adapter has none), a comment after the key
/// kept; written after `model_path:` (else `type:`) when the entry has none.
/// An empty list removes the field and every line of its value. What
/// `set_backend_field`'s `adapters` and `config set-backend --adapters` both
/// write through. Throws ConfigEditError for a backend not in the config.
[[nodiscard]] std::string set_backend_adapters(std::string_view content, std::string_view name,
                                               const std::vector<AdapterConfig>& adapters);

/// `text` -- what `config set-backend --adapters` takes -- as the adapters it
/// names (53a): comma-separated `<path>[:<scale>]`, a scale only the number
/// after the last colon (so `C:\lora.gguf` stays a path) and 1 when none is
/// given. Paths as written and no pins: the caller that can read the base
/// resolves them and records each pin. Throws ConfigEditError naming an empty
/// item or a scale outside (0, 2].
[[nodiscard]] std::vector<AdapterConfig> parse_adapter_list(std::string_view text);

/// Field names accepted by set_models_role.
[[nodiscard]] std::vector<std::string_view> models_role_fields();

/// Sets `models.<field>` to `value`, replacing the existing line (keeping any
/// trailing comment on it) or inserting one, creating `models:` if needed.
///
/// `field` must be one of models_role_fields().
[[nodiscard]] std::string set_models_role(std::string_view content, std::string_view field,
                                          std::string_view value);

/// Appends an MCP server entry under `mcp_servers:` (creating the section),
/// fields alphabetical after the name and `enabled` always written, so a
/// later `set_mcp_server_enabled` replaces a line rather than inserting one.
/// Same collision and `force` rules as `append_backend`.
[[nodiscard]] std::string append_mcp_server(std::string_view content, std::string_view name,
                                            const McpServerConfig& server, bool force);

/// Removes the entry and its fields; the exact inverse of the append.
[[nodiscard]] std::string delete_mcp_server(std::string_view content, std::string_view name);

/// Appends a review sweep target under `review:` (48d, creating the
/// section), its fields alphabetical after the name, only the ones set
/// written. Same collision and `force` rules as `append_backend`.
[[nodiscard]] std::string append_review_target(std::string_view content, std::string_view name,
                                               const ReviewTargetConfig& target, bool force);

/// Removes the target and its fields; the exact inverse of the append.
[[nodiscard]] std::string delete_review_target(std::string_view content, std::string_view name);

/// Sets `mcp_servers.<name>.enabled`, replacing the line in place (keeping
/// its trailing comment) or inserting one right after the name.
[[nodiscard]] std::string set_mcp_server_enabled(std::string_view content, std::string_view name,
                                                 bool enabled);

/// Appends an `agents:` entry (creating the section), fields alphabetical
/// after the name; a string or list is written only when set and a boolean
/// only when true, so an existing entry stays byte-identical across a
/// re-append of the same data. `tools` is always written: it is the
/// permission model, and an entry that left it implicit would read as
/// "whatever the default is this release".
/// Same collision and `force` rules as `append_backend`.
[[nodiscard]] std::string append_agent(std::string_view content, std::string_view name,
                                       const AgentConfig& agent, bool force);

/// Removes the entry and its fields; the exact inverse of the append.
[[nodiscard]] std::string delete_agent(std::string_view content, std::string_view name);

/// Appends a `symphonies:` entry -- a staged prompt process (27q) -- creating
/// the section when absent: `description` and `input` when they say
/// something, then `stages`, each `name` and `role`, its flags and caps when
/// set, then its `prompt` and `schema` -- several lines as a literal block,
/// anything a block cannot carry exactly double-quoted -- and a stage that
/// plays a symphony (27r) its `play:` and its `input:` when set, so the entry
/// reads back through the one parser as exactly `spec`. The name must be one
/// (`is_symphony_name`) and, as every entry's at add (55f; CLI-M53), one both
/// config formats edit (`yaml_plain_key`: first not `-`), on both paths -- a
/// replace under `force` of an entry already named otherwise is refused too,
/// a hand edit its way out. Same collision and `force` rules as
/// `append_backend`; a replaced entry keeps its place and the comment above
/// it.
[[nodiscard]] std::string append_symphony(std::string_view content, std::string_view name,
                                          const SymphonySpec& spec, bool force);

/// Removes the entry and its lines -- a prompt's included, whatever they
/// start with; the exact inverse of the append. A name no key both formats
/// edit that the editor does not find -- a JSONC config's bridged key, or
/// none -- is refused by name (57e's `missing_entry`; CLI-M53), never "not
/// found in config".
[[nodiscard]] std::string delete_symphony(std::string_view content, std::string_view name);

/// `spec` as a spec file: `name:` first, then the definition exactly as an
/// entry writes it, at the top level -- what `symphonies edit` opens, and
/// what `parse_symphony_spec` reads back as `spec`.
[[nodiscard]] std::string render_symphony_spec(const SymphonySpec& spec);

/// Appends a `graphs:` entry -- a named multi-collection graph -- creating
/// the section when absent: `collections` as a flow list, then
/// `extract_backend` when set and `hops`/`max_entities` when not the
/// default, so a defaulted entry is a bare name plus its members. Same
/// collision and `force` rules as `append_backend`. Section-scoped end to
/// end through the shared internals, so a graph sharing an agent's or a
/// server's name can never touch the other section's entry.
[[nodiscard]] std::string append_graph(std::string_view content, std::string_view name,
                                       const NamedGraphConfig& graph, bool force);

/// Removes the entry and its fields; the exact inverse of the append. The
/// graph's database (its derived data) is not this function's business.
[[nodiscard]] std::string delete_graph(std::string_view content, std::string_view name);

/// Appends a `suites:` entry -- a named bundle of models (27d) -- creating the
/// section when absent: `description` when set, then `members:` in role
/// order, each `role: backend` alone or, when it pins a knob, the long form
/// with `backend`, `context_size` and `toolset`; then, when set, its
/// `consultable:` flow list and `consult_caps:` block (27f), its
/// `validate:` block (27g), and `orchestrate: true` (27t). Same collision
/// and `force` rules as `append_backend`; the name `off` is refused, being
/// `/suite off`.
[[nodiscard]] std::string append_suite(std::string_view content, std::string_view name,
                                       const SuiteConfig& suite, bool force);

/// Removes the entry and its fields; the exact inverse of the append. The
/// re-parse refuses it while `models.default_suite` names the suite.
[[nodiscard]] std::string delete_suite(std::string_view content, std::string_view name);

/// Sets one member of an existing suite -- `role` one of
/// `suite_role_names()` -- replacing that member's lines in place, inserting
/// it in role order, or with nullopt removing it; every other line of the
/// entry, its comments included, is left as it was. A `members:` written as
/// a one-line flow mapping is refused rather than misread. Throws
/// ConfigEditError when the suite, or a member to remove, is missing.
[[nodiscard]] std::string set_suite_member(std::string_view content, std::string_view suite,
                                           std::string_view role,
                                           const std::optional<SuiteMember>& member);

/// Sets an existing suite's `consultable:` (27f) to `roles`, written as a
/// flow list as given -- an empty list removes the key -- in place: a list
/// already written (flow or block) is replaced where it stands, a new one goes
/// above `consult_caps:` when the entry has it, else at the entry's end, and
/// every other line, its comments included, is left as it was. Throws
/// ConfigEditError when the suite is missing; the re-parse refuses a role
/// that cannot be consulted or has no member.
[[nodiscard]] std::string set_suite_consultable(std::string_view content, std::string_view suite,
                                                const std::vector<std::string>& roles);

/// Sets an existing suite's `consult_caps:` block (27f) to the caps set in
/// `caps` -- none set removes it -- in place, as `set_suite_consultable` does.
[[nodiscard]] std::string set_suite_consult_caps(std::string_view content, std::string_view suite,
                                                 const ConsultCaps& caps);

/// Sets an existing suite's `validate:` block (27g) to the fields set in
/// `validate` -- none set removes it -- in place, as `set_suite_consultable`
/// does: a block already written is replaced where it stands, a new one goes
/// at the entry's end, and every other line is left as it was. The re-parse
/// refuses a verifier that cannot check or has no member.
[[nodiscard]] std::string set_suite_validate(std::string_view content, std::string_view suite,
                                             const ValidateConfig& validate);

/// Sets an existing suite's `orchestrate:` (27t): `orchestrate: true` when
/// on, the key removed when off -- off is absent -- in place, as
/// `set_suite_consultable` does. Throws ConfigEditError when the suite is
/// missing.
[[nodiscard]] std::string set_suite_orchestrate(std::string_view content, std::string_view suite,
                                                bool orchestrate);

/// Sets `models.default_suite` -- the suite every surface resolves under --
/// as `set_models_role` sets a pointer; "" clears it. The re-parse refuses a
/// name with no `suites:` entry.
[[nodiscard]] std::string set_default_suite(std::string_view content, std::string_view name);

/// Sets `models.default_video` -- the pipeline `video generate` runs when
/// `--model` names none (49c) -- as `set_default_suite` sets its pointer;
/// "" clears it. What it names is the caller's to check: a pipeline in the
/// store, never a backend.
[[nodiscard]] std::string set_default_video(std::string_view content, std::string_view name);

/// Sets `attachments.graph` -- the method an attach takes when nothing on the
/// line says otherwise (27p) -- to `method`, `code` or `off`: the line
/// replaced in place (keeping any trailing comment), else inserted into the
/// `attachments:` section, else the section appended. Any other word is
/// refused naming the set, before the file is touched. The block's one
/// writer: there is no `config set`, so no verb calls it yet, and a hand edit
/// is the other way the block is set.
[[nodiscard]] std::string set_attachments_graph(std::string_view content, std::string_view method);

/// What a key `config set` moves takes (52e).
enum class ScalarKind : std::uint8_t { Boolean, Word, Text, Integer };

/// One key `config set` moves: its dotted name, what it takes -- a word
/// key's words joined by `|`, an integer key's range -- and what it is.
struct SettableScalar {
    std::string_view key;
    ScalarKind kind;
    std::string_view words{};
    std::int64_t min = 0;
    std::int64_t max = 0;
    std::string_view about{};
    /// A `serve.*` key that shapes the listener (62c): read as `serve` binds,
    /// so a running server applies it only when it starts again. The one
    /// mark the reload's classification and `config set`'s note read.
    bool listener = false;
};

/// Every key `config set` moves, in the order it lists them (52e): the
/// plain scalars with no typed verb of their own. The declared table every
/// refusal quotes; a key not in it is never written by `set_scalar`.
[[nodiscard]] std::vector<SettableScalar> settable_scalars();

/// Why `config set` will not move `key`, naming the right door: `auth add`
/// for anything secret-shaped, the typed verb where one owns the key, else
/// the table's keys. Empty for a key the table holds.
[[nodiscard]] std::string scalar_refusal(std::string_view key);

/// Sets the allow-listed scalar `key` to `value` (52e): the line replaced in
/// place keeping its comment, else inserted into its section (and block),
/// else the section appended -- written as its kind reads it, a boolean or a
/// number bare, a word or text quoted when it must be. The one path `config
/// set` and its admin twin share. Throws ConfigEditError, the file untouched,
/// for a key outside the table (`scalar_refusal`) or a value the key does
/// not take, naming what it takes.
[[nodiscard]] std::string set_scalar(std::string_view content, std::string_view key,
                                     std::string_view value);

/// Sets `permissions.<tool>` to `level` (`ask`, `allow`, or `deny`),
/// replacing the existing line (keeping any trailing comment) or inserting
/// one, creating `permissions:` if needed. The one path by which the
/// `[a]lways` answer, `config set-permission`, and the admin twin write.
///
/// `tool` is a tool name (`write_file`, `mcp__server__tool`): letters, digits
/// and underscores. Anything else is refused before the file is touched.
///
/// The edit reads its effect back (CLI-M43): when the loader's reading of
/// the result (`parse_config`) gives the tool another level -- a key written
/// twice, of which the loader reads the last -- or, where the level already
/// read so, would not read the line the editor writes (the edit tried at
/// another level), it throws ConfigEditError saying the change would not take
/// effect and naming `apogee config migrate`, nothing changed. A quoted or
/// spaced header or key and a later document are refused by name before it
/// (CLI-M44), a `...` taking the new section before it. A result that does
/// not parse is left to `edit_config_file`'s re-parse.
[[nodiscard]] std::string set_permission(std::string_view content, std::string_view tool,
                                         std::string_view level);

/// Adds `host` to `tools.allowed_hosts` -- the websites `fetch_url` reaches
/// without asking. The one path by which the prompt's `[a]lways` answer,
/// `config add-allowed-host`, and the admin twin write.
///
/// `host` must be a bare host name (`harness/host.h`) and is written in its
/// canonical form; anything else is refused before the file is touched. A
/// host already listed, in any spelling, leaves the text unchanged. A flow
/// list (`[a, b]`, the template's form) gains `, host`; a block list -- its
/// items nested under the key, or compact at the key's own indent, as PyYAML
/// and Ruby's Psych write it (CLI-M43) -- gains a `- host` line at its
/// items' indent; a missing key or `tools:` section is created with the
/// one-line form. A block item whose value carries on over the next line is
/// refused by name (write each `- host` on one line), never split from it.
///
/// The edit reads its effect back (CLI-M43): when the loader's reading of
/// the result does not list the host -- a key in YAML's explicit `? key`
/// form, which the line editor writes a second one beside -- or, where the
/// text changed, does not read one entry more, it throws ConfigEditError
/// saying the change would not take effect and naming `apogee config
/// migrate`, nothing changed. A quoted or spaced key or section and a later
/// document are refused by name before it (CLI-M44).
[[nodiscard]] std::string add_allowed_host(std::string_view content, std::string_view host);

/// Removes from `tools.allowed_hosts` every entry `host` names
/// (`allowed_host_matches`, `contracts/host.h`): an entry as written -- a
/// pasted URL, which allows nothing, is removed by its own spelling -- or,
/// for a host, every spelling of it, so the host really asks again (CLI-M40).
/// The list is read in the layouts add_allowed_host reads. The exact inverse
/// of add_allowed_host, so an add and a remove leave the file byte-identical.
/// Throws ConfigEditError when nothing matches, the text unchanged: a
/// non-host as not a host name, a host as not listed.
///
/// The edit reads its effect back (CLI-M43): when the loader would still
/// read an entry `host` names -- in a layout the line editor does not see,
/// or through an entry spelled `${VAR}`, which the loader expands and the
/// editor reads as written -- or would read no entry fewer, it throws
/// ConfigEditError saying the change would not take effect, naming `apogee
/// config migrate` for the layout or the entry for the variable, nothing
/// changed. A miss the loader agrees with keeps its words.
[[nodiscard]] std::string remove_allowed_host(std::string_view content, std::string_view host);

/// Tidies whitespace without touching content: strips trailing spaces, folds
/// runs of blank lines down to one, and ends the file with exactly one
/// newline.
///
/// It deliberately does not sort the fields inside each entry: moving a field
/// line moves it out from under the comment that explains it, which is
/// precisely the damage this whole module exists to prevent.
[[nodiscard]] std::string format_config(std::string_view content);

// ---------------------------------------------------------------------------
// What a config's text is, read once (CLI-M44) for the editor and for
// `config migrate` (CLI-M47), each of which refuses in its own words.
// ---------------------------------------------------------------------------

/// A config's bytes when they are not UTF-8 text.
struct ForeignEncoding {
    /// What the text is -- "UTF-16 text (little-endian)" and the like -- by
    /// YAML's own detection table: a byte-order mark, or the zero bytes its
    /// first character carries, UTF-32 checked before UTF-16. Empty when the
    /// text opens as UTF-8 does but holds a NUL byte.
    std::string_view encoding{};
    /// Where that NUL byte is, when `encoding` is empty.
    std::size_t nul = 0;
};

/// `content`'s encoding when it is not UTF-8 text, else nullopt (a UTF-8
/// byte-order mark is UTF-8). yaml-cpp decodes UTF-16 and UTF-32 itself
/// while the editor and the migrator read the bytes, so each refuses such a
/// text by name rather than misread it.
[[nodiscard]] std::optional<ForeignEncoding> foreign_encoding(std::string_view content);

/// A YAML config's later document that holds content -- which the loader,
/// reading the first document alone, never reads.
struct LaterDocument {
    /// The marker that ends the first document, `---` or `...`, and its line,
    /// counted from 0.
    std::string_view marker{};
    std::size_t marker_line = 0;
    /// The line the document holding content starts on, from 0: its own
    /// `---`, or, with none since a `...`, its first node's line.
    std::size_t line = 0;
};

/// The first later document of `content`, a YAML text, that holds content,
/// else nullopt, by the editor's document rules (CLI-M44): a `---` before any
/// node starts the first document; a later `---`, or any `...`, ends it; and
/// after the end, blank lines, comments and markers with nothing but a
/// comment after them hold nothing. A UTF-8 byte-order mark is read past.
[[nodiscard]] std::optional<LaterDocument> later_yaml_document(std::string_view content);

// ---------------------------------------------------------------------------
// The file layer -- the only code here that writes.
// ---------------------------------------------------------------------------

/// Reads a file whole. Throws ConfigError when it cannot be read.
[[nodiscard]] std::string read_config_file(const std::filesystem::path& path);

/// What `write_file_atomically` adds to a file's name for its temporary
/// sibling: this infix, then one `std::random_device` draw in decimal.
inline constexpr std::string_view kAtomicTempInfix = ".tmp.";

/// The widest that addition can be, in characters -- the infix and every
/// digit of the largest draw, 15 -- so a caller can measure, before any file,
/// the longest path the writer will open (CLI-M65: Windows' path limit).
inline constexpr std::size_t kAtomicTempSuffixMax =
    kAtomicTempInfix.size() + std::numeric_limits<unsigned int>::digits10 + 1;

/// Writes `content` to `path` via a temporary file in the same directory,
/// then renames it into place.
///
/// Same-directory matters: rename is only atomic within a filesystem, and a
/// temp file in /tmp can land on a different one. An interrupted write leaves
/// the original file intact rather than a truncated config.
///
/// The temporary file is created under the mode the file ends with, before
/// its first byte (POSIX; Windows, where modes do not exist, is unchanged):
/// with `private_mode` `0600`, so a secret is never on disk under a permissive
/// mode, not even while it is written (57e found it written first and chmodded
/// after); otherwise the mode of the file it replaces, so a config chmodded
/// `0600` for the key it holds stays `0600` across an edit; and for a new file
/// the umask's. A link at `path` is replaced, not written through -- the
/// config's edit resolves its own (`config_edit_target`).
void write_file_atomically(const std::filesystem::path& path, std::string_view content,
                           bool private_mode = false);

/// The file an edit of the config at `path` writes (57e): `path` itself, or,
/// when `path` is a link -- a config kept in a dotfiles repository -- the
/// file the link leads to, so the edit lands there and the link stays a link.
/// Throws ConfigEditError naming the link and its target when the link leads
/// nowhere; nothing is created.
[[nodiscard]] std::filesystem::path config_edit_target(const std::filesystem::path& path);

/// How long a config edit waits for another to finish before it fails (55f).
/// An edit holds the lock for milliseconds; this is the bound past which one
/// is stuck, not busy.
inline constexpr std::chrono::milliseconds kConfigLockWait{10000};

/// The lock a config edit holds across its whole read, transform and rename
/// (55f): an advisory lock (`platform/file_lock.h`) on `<config>.lock` beside
/// `path` -- `config.json.lock` -- created on the first edit and left there.
/// Two editors -- two processes, or two threads of `serve` -- take turns, so
/// neither writes over what the other just wrote. Waits up to `wait` for
/// another edit to finish; throws ConfigEditError when it does not, or when
/// the lock cannot be made -- said, and nothing written.
[[nodiscard]] platform::FileLock lock_config_file(const std::filesystem::path& path,
                                                  std::chrono::milliseconds wait = kConfigLockWait);

/// `text`, an edit's result, as the loader reads it -- or, when the loader
/// refuses it, a ConfigEditError saying the edit was not applied because its
/// result would not load, so nothing was changed, then the loader's own
/// detail (CLI-M44). The detail names no single cause: the loader refuses YAML
/// it cannot parse and a typed value alike. Never the bare "<edited config>:
/// not valid YAML", which read as "your file is broken" on a file that loads.
[[nodiscard]] Config parse_edited_config(std::string_view text);

/// What one config edit did (62f), handed to the observer: the file edited,
/// the text before and after (both views die with the call), and whether it
/// landed -- or, when it was refused or threw, the refusal's **type**, never
/// its message (`config_edit_refused`, `config_invalid`, `error`).
struct ConfigEditEvent {
    std::filesystem::path path{};
    std::string_view before{};
    std::string_view after{};
    bool landed = false;
    std::string reason{};
};

/// Watches every config edit (62f): called once by `edit_config_file` after
/// an edit lands, and once when one is refused or throws. The composition
/// roots point it at the audit's recorder; with none set -- tests, and any
/// library caller -- nothing changes. **The observer records, and never
/// writes the config**: it runs under the config's lock, so an edit from it
/// would wait on itself.
using ConfigEditObserver = std::function<void(const ConfigEditEvent&)>;

/// Sets the process's one observer (empty clears it); returns the one it
/// replaced, so a test can put it back.
ConfigEditObserver set_config_edit_observer(ConfigEditObserver observer);

/// Tells the observer, if one is set, of `event`. Never throws: whatever the
/// observer does wrong is swallowed, so watching an edit can never fail it.
void notify_config_edit(const ConfigEditEvent& event) noexcept;

/// The refusal type `notify_config_edit` names for the exception in flight.
[[nodiscard]] std::string config_edit_reason(const std::exception_ptr& error) noexcept;

/// Reads `path`, applies `transform`, re-parses the result, and writes it
/// atomically, holding the config's lock (`lock_config_file`) from the read
/// to the rename.
///
/// The re-parse is the safety net that makes text surgery acceptable: if a
/// transform ever produces something the loader cannot read, the edit is
/// rejected and the file on disk is never touched. Nothing else in Apogee may
/// write a config file.
///
/// The file is also parsed BEFORE the transform, so "your config is already
/// broken" and "this edit would break it" are different messages: the first
/// a ConfigError naming the file, the second `parse_edited_config`'s
/// ConfigEditError (CLI-M44), answered as every refused edit is.
///
/// The lock is what makes two edits at once both land (55f): without it, each
/// read the file before the other wrote, and the second rename dropped the
/// first's change. `lock_wait` bounds the wait for another edit to finish.
///
/// A config reached through a link is edited at the link's target, the link
/// left a link (57e: the rename used to replace it with a regular file, and
/// the dotfiles copy it pointed at kept the old text); the lock stays beside
/// `path`. The file is written owner-only, `0600` (63g: it may carry an
/// inline key), whatever mode it had.
template <typename Transform>
void edit_config_file(const std::filesystem::path& path, Transform&& transform,
                      std::chrono::milliseconds lock_wait = kConfigLockWait) {
    std::string original;
    std::string edited;
    try {
        const std::filesystem::path target = config_edit_target(path);
        const platform::FileLock lock = lock_config_file(path, lock_wait);
        original = read_config_file(target);
        (void)parse_config(original, path.string());

        edited = std::forward<Transform>(transform)(std::string_view{original});

        // Validate before writing, never after. A rejected edit must leave the
        // user's file exactly as it was.
        (void)parse_edited_config(edited);

        // Owner-only (63g): a config may carry an inline key, so the one
        // editor leaves it 0600 whatever mode it had.
        write_file_atomically(target, edited, /*private_mode=*/true);
        // Told while the lock is held (62f), so the observer reads the
        // change in the order the edits landed.
        notify_config_edit(
            ConfigEditEvent{.path = path, .before = original, .after = edited, .landed = true});
    } catch (...) {
        notify_config_edit(ConfigEditEvent{.path = path,
                                           .before = original,
                                           .after = original,
                                           .landed = false,
                                           .reason = config_edit_reason(std::current_exception())});
        throw;
    }
}

}  // namespace apogee::harness
