#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "agent/tool.h"
#include "agentloop/question.h"
#include "agentloop/reporter.h"
#include "agentloop/structured.h"
#include "agentloop/turn_tools.h"
#include "contracts/types.h"
#include "machine/protocol.h"
#include "tasks/ledger.h"
#include "tasks/task.h"

/// The `agentloop::Reporter` → JSONL adapter: Apogee's machine mode.
///
/// **The sibling of `CliReporter`, over the same seam.** The terminal renderer
/// turns loop events into escape codes; this turns the same events into one
/// JSON object per line. `serve`'s SSE frames will be the third. That is the
/// whole point of the Reporter interface: a capability reaches every surface
/// because there is one loop and it can only speak through one seam.
///
/// **The vocabulary mirrors that seam one-to-one, deliberately.** Every event
/// type below is a `Reporter` method; nothing is invented, aggregated, or
/// renamed for convenience. A second vocabulary would be a second thing to keep
/// in sync, and the first time it drifted a driver would see an event the
/// terminal never shows or miss one it does.
///
/// **stdout carries only JSONL. Every diagnostic goes to stderr.** This is the
/// same discipline Apogee demands of the vendor CLIs it drives — and having
/// been the consumer on the other side of it, the reason is concrete: a
/// diagnostic interleaved into the event stream breaks the driver's parser at
/// the worst possible moment.
///
/// ## The schema
///
/// One object per line. Every object has a `type`. A driver **must ignore
/// unknown types** — that is the tolerance Apogee practises as a consumer of
/// other CLIs, granted to its own consumers, and it is what lets this schema
/// grow without breaking drivers.
///
/// ```jsonl
/// {"type":"session","protocol_version":1,"model":"claude-sonnet-5"}
/// {"type":"thinking"}
/// {"type":"thinking_delta","text":"…"}
/// {"type":"tool_status","text":"fetch_url https://…"}
/// {"type":"answer_start"}
/// {"type":"answer_delta","text":"…"}
/// {"type":"answer_end"}
/// {"type":"result","text":"…","model":"…","usage":{…}}
/// {"type":"question","questions":[{"header":"…","question":"…","multi_select":false,
///   "options":[{"label":"…","description":"…"}]}]}
/// {"type":"error","message":"…"}
/// ```
///
/// A task run (`task run|resume --output-format stream-json`, 27j) adds its
/// lifecycle around those turns -- `task_started`, `task_plan`, `task_round`,
/// `task_grant`, `task_finished` -- one per transition its ledger writes,
/// each carrying that transition as the ledger wrote it. The task's events
/// are the one place this vocabulary is not a `Reporter` method: a task is
/// not a turn, and the runner is not the loop. They render the ledger, which
/// is the task's one source of truth.
///
/// `question` is the one event that expects a reply. The driver answers with
/// one `{"type":"answer","text":"…"}` line per question, in order, and the turn
/// blocks until they arrive — which is why the tool is offered only to a driver
/// reading the protocol on stdin.
///
/// `thinking_delta` is **distinctly typed so a driver can drop it**, and the
/// harness-wide rule holds here as everywhere: reasoning never appears in
/// `result.text`, in the returned text, or in persisted history. A driver that
/// ignores every `thinking*` event reconstructs exactly what a terminal user
/// saw.
namespace apogee::commands {

/// What a session can do, announced on its `session` event (28d) so a host
/// knows before its first turn: the whole outbound vocabulary, the inbound
/// line types THIS session reads, whether tools are live, whether `ask_user`
/// (and the permission prompt) can reach the driver, and the vocabulary's
/// version. Built from what the surface actually wired, never a constant.
struct MachineCapabilities {
    /// The inbound types this session reads -- a driven chat all four, a
    /// one-shot `complete` reading its prompt on stdin only `hello`, a task
    /// none.
    std::vector<std::string_view> accepts{};
    bool tools = false;
    bool ask = false;
    /// Whether its model calls go through a server's lanes (59c, a session
    /// child on `--model-channel`): it then announces `queued` too.
    bool served = false;
    /// Whether a `user` line may carry a `schema` (59h): a driven chat's or
    /// execute session's, read per turn. A driver knows before it sends one.
    bool structured_output = false;
    /// Whether a connected device may offer its own tools (60b): a network
    /// session's child (`--device-tools`). It then announces the device
    /// lines too.
    bool device_tools = false;
    /// Whether the driver -- a client app -- may declare its own tools (60c):
    /// a session with tools, on stdio and over the network. It then announces
    /// the same lines.
    bool client_tools = false;
};

class JsonReporter final : public agentloop::Reporter {
public:
    /// `out` receives the JSONL. It is stdout in practice, and must carry
    /// nothing else for the whole run.
    explicit JsonReporter(std::ostream& out);

    ~JsonReporter() override = default;
    JsonReporter(const JsonReporter&) = delete;
    JsonReporter& operator=(const JsonReporter&) = delete;
    JsonReporter(JsonReporter&&) = delete;
    JsonReporter& operator=(JsonReporter&&) = delete;

    /// Emits the opening `session` event, with `capabilities` (28d). Call
    /// once, before the first turn -- unprompted: the child speaks first, and
    /// a driver's `hello` refines what it reads, never gates it. A session of
    /// `user` lines also names `next_turn` (28f): the number its next turn
    /// will carry, past those a resumed conversation already holds. A session
    /// that writes a chat names it, `chat_id` (M28): the id `chats list` lists
    /// it by and `--resume` takes -- a resumed one's, the chat it resumed. A
    /// private one (52d) writes none, so names none. A session under a suite
    /// names it, `suite` (M29), fresh or resumed -- none names none -- and an
    /// execute session says whether it orchestrates, `orchestrating`: nullopt
    /// leaves it out, as a chat's.
    void begin_session(std::string_view model, const MachineCapabilities& capabilities,
                       std::optional<std::int64_t> next_turn = std::nullopt,
                       bool private_chat = false, std::string_view chat_id = {},
                       std::string_view suite = {},
                       std::optional<bool> orchestrating = std::nullopt);

    /// A `user` line was accepted as turn `turn` (28f): every event until
    /// `end_turn` carries `"turn": turn`, so a driver can attribute any event
    /// to its line by number alone; the answer streamed is kept, for a
    /// cancelled turn's `result`.
    void begin_turn(std::int64_t turn);
    /// The turn's `result` or `error` is out: events are unstamped again.
    void end_turn();
    /// The answer text the open turn has streamed so far.
    [[nodiscard]] const std::string& turn_text() const noexcept;

    void on_thinking() override;
    void on_thinking_token(std::string_view chunk) override;
    /// A `thinking` event carrying `budget_reached: true` (26i).
    void on_thinking_budget_reached() override;
    /// A `memory` event: the past chats and decisions a turn was handed (26l).
    /// A `memory` event, naming each recalled chat (52a).
    void on_recall(const std::vector<agentloop::RecalledChat>& chats, int decisions) override;
    /// A `sources` event, before the answer, when anything was sent (52a).
    void on_sources(const std::vector<harness::ExcerptSource>& sources) override;
    /// `todo` (41d): the session's todo, whole, `items` an array of
    /// `{text, state}`; empty when cleared.
    void on_todo(const harness::TodoList& todo) override;
    /// A side call, as the existing `tool_status` event: display prose,
    /// said when it starts (26n). No new event type.
    void on_side_call(const agentloop::SideCall& call) override;
    void on_tool_status(std::string_view detail) override;
    /// `tool_call` (56a): one call's `id`, `name`, `state` -- `pending`,
    /// `running`, `done`, `failed` -- and its `target` when it names one.
    /// Beside `tool_status`, which is unchanged.
    void on_tool_call(const agent::ToolCallReport& report) override;
    /// A `notice` event: `{"type":"notice","text":...}`.
    void on_notice(std::string_view text) override;
    /// A served session's model call waits, or runs now (59c): `queued`.
    void on_queued(const harness::StatusEvent& status) override;
    void on_clear_status() override;
    void on_answer_start() override;
    void on_answer_token(std::string_view chunk) override;
    void on_answer_end() override;

    /// Emits the terminal `result` event for one turn.
    ///
    /// Carries the answer text so a driver that dropped every delta still has
    /// the whole answer — the same reason `stream_chat` returns the complete
    /// response alongside streaming it.
    ///
    /// A turn that carried a schema (59h) passes its verdict: the result then
    /// carries `json` (when the answer parsed), `conforms`, `attempts` and
    /// `errors` -- and only then, so a plain turn's result is as it was.
    /// A turn of a session offering tools that can change something passes
    /// what its tools did (APG-34): the result then carries `tools`.
    void emit_result(const harness::ChatResponse& response,
                     const agentloop::StructuredResult* structured = nullptr,
                     const agentloop::TurnTools* tools = nullptr);

    /// Emits a `question` event: `ask_user`, over the protocol.
    ///
    /// The driving GUI renders a native dialog instead of the tool being
    /// silently unavailable — the alternative a terminal-only AskFn would
    /// force.
    void emit_question(const agentloop::QuestionRequest& request);

    /// A `question` event with `"kind": "permission"`, `tool` and `target`:
    /// the permission gate asking the driver. Answered like any question,
    /// with one `answer` line -- `yes`, `no`, `always`, or `session`. An
    /// outbound tool's target is a host, with `"outbound": true` and the URL
    /// as `detail`; its `always` adds the host to `tools.allowed_hosts`.
    /// Asked about a call, it names the call: `tool_call_id` (56a), the id of
    /// the `tool_call` event it belongs to.
    /// `personal` (63d): the `always` option remembers it for the person on
    /// this server rather than in the config.
    void emit_permission_question(const agent::GateRequest& request, bool personal = false);

    /// A line addressed to one connected device (60b): a `tool_request` or a
    /// `tool_cancel`, carrying its `device`.
    void emit_device_line(nlohmann::json line);

    /// Emits an `error` event. Diagnostics also go to stderr; this is the
    /// machine-readable half, so a driver need not scrape prose.
    void emit_error(std::string_view message);

    /// A task's lifecycle (27j): the event the transition at `index` of
    /// `task`'s ledger is rendered as, carrying that transition exactly as
    /// the ledger wrote it (`transition`) -- `task_started` for `started` and
    /// `resumed`, with `resumed`, every transition before it (`history`) and
    /// the task's whole view (`task`), so a front-end that joins at a resume
    /// needs no other source; `task_plan` for `plan_started` and
    /// `plan_recorded`, with the plan turn (`round`) and, once recorded, the
    /// `plan`; `task_round` for `round_started` and `round_ended`, with the
    /// round and, once it has ended, each check's state (`checks`);
    /// `task_finished` for `finished`, with the `status`, the `reason` and
    /// the task's final view. `created` comes before any run, and reaches a
    /// driver in `task_started`'s history. `holder` is the task lock's holder
    /// now, which says whether a process runs the task. A view, never the
    /// ledger: a declared answer's text is in no event.
    void emit_task_transition(const tasks::Task& task, std::size_t index,
                              const std::optional<tasks::LockHolder>& holder);
    /// The same, from every task running now (63e: several may).
    void emit_task_transition(const tasks::Task& task, std::size_t index,
                              const std::vector<tasks::LockHolder>& running);

    /// `task_queued` (63e): the task waits for a slot on `serve` -- its id,
    /// how many tasks start before it (`ahead`, a count and never a name;
    /// null where it would never start) and when it joined the line
    /// (`queued_at`). Said when it joins and again whenever its place
    /// changes, before the `task_started` of a task that waited.
    void emit_task_queued(std::string_view task_id, const std::optional<int>& ahead,
                          std::string_view queued_at);

    /// `task_grant`: a call the task's grant let through (27i) in `round` --
    /// the tool, its target and `by: grant`.
    void emit_task_grant(const tasks::Task& task, int round, const tasks::Permit& permit);

    /// `task_attached` (59e): the first line `task attach` writes, before
    /// the log's lines it replays -- the task (`task_id`), the cursor it
    /// replays after (`after`), its `status`, whether a process runs it now
    /// (`live`), whether it has a log (`logged`; a task run before 59e has
    /// none) and the log's last `seq` (`last_seq`), and its whole view
    /// (`task`). A task with no log also carries its ledger's transitions
    /// (`history`), the one account of it there is. A view, never the
    /// ledger: a declared answer is in no field.
    void emit_task_attached(const tasks::Task& task, std::int64_t after, bool logged,
                            std::int64_t last_seq, const std::optional<tasks::LockHolder>& holder);
    void emit_task_attached(const tasks::Task& task, std::int64_t after, bool logged,
                            std::int64_t last_seq, const std::vector<tasks::LockHolder>& running);

    /// `pipeline_attached` (65c): the first line `train pipeline attach`
    /// writes, before the pipeline's logged lines -- the pipeline
    /// (`pipeline_id`), the cursor it replays after (`after`), its manifest's
    /// `status`, whether a process runs it now (`live`), whether it has an
    /// event log (`logged`; a pipeline run before 65c has none) and the log's
    /// last `seq` (`last_seq`), and `train pipeline status <id>`'s document
    /// (`pipeline`).
    void emit_pipeline_attached(std::string_view pipeline_id, std::int64_t after,
                                std::string_view status, bool live, bool logged,
                                std::int64_t last_seq, const nlohmann::json& pipeline);

    // --- a long job's stream (52b) ------------------------------------------
    //
    // `models pull`, `video generate`, `video compose` and `voice say` under
    // `--output-format stream-json`: the progress each already narrates,
    // framed as events by its one producer -- and since 55h `train pipeline
    // run|resume` and `train cycle run`. `scene` is 0 outside a composer's
    // scene, and `stage` outside a pipeline's, and then omitted.

    /// `job`, first: the verb, and the protocol's and the vocabulary's
    /// versions.
    void begin_job(std::string_view verb);

    /// `stage`: a chain's step -- `index` of `count`, its label -- `started`,
    /// `done` or `failed`. A pipeline's stage (55h) is said as its manifest
    /// records it: `state` the manifest's word, with the pipeline run it
    /// belongs to, its own run once it has one, and its cumulative score once
    /// the gate has scored it -- each left out when empty.
    void emit_stage(std::size_t index, std::size_t count, std::string_view label,
                    std::string_view state, std::string_view pipeline_run_id = {},
                    std::string_view run_id = {},
                    std::optional<double> cumulative_score = std::nullopt);

    /// `bytes`: `done` moved of `total` (left out when unknown -- never
    /// guessed); in a tree of files, the file and its place.
    void emit_bytes(std::int64_t done, std::int64_t total, std::string_view file, std::size_t index,
                    std::size_t count);

    /// `ready`: a runtime loaded -- its device, and its dtype and mode where
    /// the driver says them, and since M24 the engine the run takes (`torch`,
    /// `mlx`) where the job says it.
    void emit_ready(std::string_view device, std::string_view dtype, std::string_view mode,
                    std::size_t scene, std::string_view engine = {});

    /// `step`: a denoising step, `step` of `steps`.
    void emit_step(int step, int steps, std::size_t scene);

    /// `frames`: the driver wrote its frames, `width` x `height`.
    void emit_frames(int frames, int width, int height, std::size_t scene);

    /// `assembling`: the frames going into the clip.
    void emit_assembling(int frames, std::size_t scene);

    /// `segment`: speech, `index` of `of`, its seconds as the driver counted.
    void emit_segment(int index, int of, double seconds, std::size_t scene);

    /// `scene`: a composer's scene, `scene` of `scenes`, at `state` --
    /// `speaking`, `rendering` or `asset` (its asset taken as it is).
    void emit_scene(std::size_t scene, std::size_t scenes, std::string_view state);

    /// `iteration` (55h): a trainer's tick, `iteration` of `iterations` (left
    /// out when the trainer did not say), its loss, learning rate and
    /// throughput -- what the status line shows -- in pipeline stage `stage`.
    void emit_iteration(int iteration, int iterations, double loss, double lr, double throughput,
                        std::size_t stage);

    /// `pass` (55h): a line of a cycle pass's narration, `text`, and where the
    /// pass is, `state`.
    void emit_pass(std::string_view state, std::string_view text);

    /// `document`, last: the verb's own document -- what `--output-format
    /// json` prints, whole.
    void emit_document(const nlohmann::json& document);

    /// Whether any answer text was emitted this run.
    [[nodiscard]] bool wrote_answer() const noexcept;

private:
    void write(nlohmann::json object);

    std::ostream* out_;
    bool wrote_answer_ = false;
    std::optional<std::int64_t> turn_;
    std::string turn_text_;
};

/// How a driver feeds turns in. `--input-format`.
///
/// Separate from `OutputFormat` because the two directions genuinely differ:
/// `text` in means plain lines from a human or a pipe, `text` out means
/// rendered for a terminal. It defaults to whatever `--output-format` is, so
/// the ordinary cases — a human, or a driver — need one flag rather than two.
///
/// On `chat` the two must agree, and disagreeing is an error rather than a
/// silently-ignored flag: a JSONL-emitting REPL has no coherent meaning (slash
/// commands have no protocol event), and a driven session rendering prose gives
/// its driver nothing to parse.
enum class InputFormat : std::uint8_t {
    /// One plain line per user turn.
    Text,
    /// One JSON object per line: user turns and answers to questions.
    StreamJson,
};

[[nodiscard]] std::string_view to_string(InputFormat format) noexcept;
[[nodiscard]] std::optional<InputFormat> input_format_from_string(std::string_view name) noexcept;

/// How a surface renders its output. `--output-format`.
enum class OutputFormat : std::uint8_t {
    /// Human-facing: the terminal renderer.
    Text,
    /// Machine-facing: one JSON object per line on stdout.
    StreamJson,
};

[[nodiscard]] std::string_view to_string(OutputFormat format) noexcept;
[[nodiscard]] std::optional<OutputFormat> output_format_from_string(std::string_view name) noexcept;

/// The words `--output-format` and `--input-format` take -- the two parsers
/// above accept the same pair -- for completion.
[[nodiscard]] std::vector<std::string_view> format_names();

/// How a read command renders: `--output-format` on a read (27j, the
/// convention 28h's reads join). A read prints one JSON document, never a
/// stream -- JSONL stays the turn surfaces' -- so its words are `text` and
/// `json`, and a turn's `stream-json` is refused on a read.
enum class ReadFormat : std::uint8_t {
    /// The human view.
    Text,
    /// One JSON document on stdout, the same facts as the human view, and
    /// nothing else there: diagnostics go to stderr, exit codes as ever.
    Json,
};

/// How a long job renders (52b): `--output-format` on `models pull` and the
/// media runs. `text` is the people's view; `json` the verb's one document,
/// where it has one; `stream-json` its progress as events on stdout, that
/// document last.
enum class JobFormat : std::uint8_t {
    Text,
    Json,
    StreamJson,
};

[[nodiscard]] std::string_view to_string(JobFormat format) noexcept;
[[nodiscard]] std::optional<JobFormat> job_format_from_string(std::string_view name) noexcept;
/// The words a job's `--output-format` takes: `json` only for a verb with a
/// document.
[[nodiscard]] std::vector<std::string_view> job_format_names(bool document);

[[nodiscard]] std::string_view to_string(ReadFormat format) noexcept;
[[nodiscard]] std::optional<ReadFormat> read_format_from_string(std::string_view name) noexcept;
/// The words a read's `--output-format` takes, for its help and completion.
[[nodiscard]] std::vector<std::string_view> read_format_names();

/// Writes `document` to `out` as a read's machine face: one JSON document on
/// one line -- the bytes an admin route serves for the same read, then a
/// newline.
void write_document(std::ostream& out, const nlohmann::json& document);

/// The line `write_document` writes, without its newline (54a): what `apogee
/// mcp serve`'s status reads answer, so a served read and the command's
/// `--output-format json` cannot differ by a byte.
[[nodiscard]] std::string document_text(const nlohmann::json& document);

/// One user turn read from a driver over stdin, in machine mode.
struct DriverMessage {
    enum class Kind : std::uint8_t {
        /// A user turn to answer.
        User,
        /// An answer to a pending `ask_user` question.
        Answer,
        /// A file, folder or glob to attach to the chat (26d); `text` is its
        /// path.
        Attach,
        /// A driver introducing itself (28d) -- its `client` name and version
        /// and what it `wants`, recorded for diagnostics; changes nothing.
        Hello,
        /// Stop the turn in flight, as Ctrl-C would (28f). Read by the
        /// session's stdin reader, never queued.
        Cancel,
        /// Detach an attachment, as `/detach` does (52d); `text` is its name.
        Detach,
        /// Move the session's run settings, as their slash commands do
        /// (52d): `settings`, and the keys `refused`.
        Set,
        /// Compact the conversation's history, as `/compact` does (52d).
        Compact,
        /// Device tools (60b): a device's `tools` declaration, a call's
        /// `tool_result` and `tool_progress` (read by a session), and a
        /// `tool_request` and `tool_cancel` (read by a device's host). Each
        /// is read whole by whoever takes it.
        Tools,
        ToolResult,
        ToolProgress,
        ToolRequest,
        ToolCancel,
        /// A line that parsed but carried no recognised type.
        Unknown,
    };

    Kind kind = Kind::Unknown;
    std::string text;
    /// An `attach` line's `graph` (27p): `code` or `off` as written, the
    /// attach's method over the config's; empty when the line has none. A
    /// value that is not a string arrives as its JSON, to be refused by name.
    std::string graph;
    /// An `attach` line's `images` (APG-29): `true` or `false` as written,
    /// whether a folder's images are read too; empty when the line has none.
    /// Any other value arrives as its JSON, to be refused by name.
    std::string images;
    /// A `hello` line's client (28d): `client.name` and `client.version` as
    /// sent, and `wants` as its JSON -- each empty when absent.
    std::string client_name;
    std::string client_version;
    std::string wants;
    /// A `set` line's settings (52d), in the order they apply -- `model`,
    /// `system`, `think`, `effort`, `temperature`, and since 56a
    /// `permission_mode` -- each value as text (a number as written); and each
    /// key it named that is no setting a session moves, or whose value is
    /// neither a string nor a number.
    std::vector<std::pair<std::string, std::string>> settings;
    std::vector<std::string> refused;
    /// A `user` line's `schema` (59h), as its author wrote it -- the key order
    /// kept, for a grammar (26f); absent when the line sent none or `null`. A
    /// value that is not an object arrives as its JSON, to be refused by name.
    std::optional<std::string> schema;
};

/// A `result` event's fields without its `type` (59h): what `emit_result`
/// writes, and the one document `complete --output-format json` prints -- one
/// shape for every Apogee door.
[[nodiscard]] nlohmann::json result_fields(const harness::ChatResponse& response,
                                           const agentloop::StructuredResult* structured = nullptr,
                                           const agentloop::TurnTools* tools = nullptr);

/// A turn's `tools` (APG-34): `{ran, failed, files_changed, commands}`, every
/// field always present -- zero and empty for a turn that ran no tool.
[[nodiscard]] nlohmann::json turn_tools_json(const agentloop::TurnTools& tools);

/// The run settings a `set` line moves (52d), in the order they apply:
/// exactly the ones the session's slash commands move -- since 56a the
/// permission mode among them, `/permission-mode`'s.
[[nodiscard]] std::vector<std::string_view> settable_keys();

/// What a driver's `hello` is recorded as (28d): one line for the
/// operational log, never a value from the config or a secret -- the client's
/// own words, bounded.
[[nodiscard]] std::string describe_hello(const DriverMessage& hello);

/// Parses one line of driver input.
///
/// Returns `Unknown` rather than failing for anything unrecognised: a driver
/// sending an event type this build does not know must not kill the session,
/// which is the same tolerance this protocol demands of drivers.
///
/// ```jsonl
/// {"type":"user","text":"what is 2+2?"}
/// {"type":"answer","text":"yes"}
/// {"type":"attach","path":"report.pdf"}
/// {"type":"attach","path":"src","graph":"off"}
/// {"type":"attach","path":"src","images":true}
/// {"type":"hello","client":{"name":"my-host","version":"1.2"},"wants":["tools"]}
/// ```
[[nodiscard]] DriverMessage parse_driver_line(std::string_view line);

class DriverInput;

/// An `AskFn` that asks the driver, over the protocol.
///
/// Offered **only** when the driver reads structured input: with plain-line
/// stdin an answer is indistinguishable from the next user turn, and the
/// loop's rule is that the tool exists if and only if there is someone to
/// answer it. Throws if stdin closes with a question outstanding — the loop
/// then rolls the half-turn out of history, which is the honest outcome — and
/// throws `CancelledError` when the driver cancels the turn while it waits
/// (28f), failing the turn the same way without ending the session.
[[nodiscard]] agentloop::AskFn make_driver_ask_fn(JsonReporter& reporter, DriverInput& input);

}  // namespace apogee::commands
