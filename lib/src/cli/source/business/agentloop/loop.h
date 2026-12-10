#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "agent/tool.h"
#include "agentloop/budget.h"
#include "agentloop/content.h"
#include "agentloop/member_call.h"
#include "agentloop/question.h"
#include "agentloop/reasoning_summary.h"
#include "agentloop/reporter.h"
#include "agentloop/tool_selection.h"
#include "agentloop/turn_tools.h"
#include "agentloop/validate.h"
#include "contracts/types.h"
#include "harness/harness.h"
#include "logger/session.h"

/// The model→tool→model loop.
///
/// **Extracted before the surfaces multiply, not after.** That ordering is
/// the most load-bearing sequencing rule here: the loop behind a Reporter is
/// what keeps every front-end consistent, and what makes deleting one a local
/// change. `apogee complete --tools` is the first consumer; chat and serve are
/// thin adapters over the same `run()`.
///
/// The loop operates on the IR only and includes no backend. A provider's tool
/// dialect is translated at the backends boundary, so the loop never learns
/// that Anthropic calls it `tool_use` and OpenAI calls it `tool_calls`.
namespace apogee::agentloop {

/// The identical tool call -- same tool, same arguments -- this many times in
/// one turn is answered with "you already have that result" instead of running
/// again. `max_iterations` bounds the loop; this bounds its commonest waste.
inline constexpr int kRepeatedCallLimit = 3;

struct Options {
    /// Backend or model name; empty means the configured default.
    std::string model;

    std::optional<double> temperature;
    std::optional<std::int64_t> max_tokens;

    /// Whether the model reasons before answering, and for how long (26i).
    /// `auto` is decided once per turn, for its question.
    harness::Thinking thinking;

    /// Show the reasoning as one line, kept current while it streams (43):
    /// the surface draws `on_thinking_summary` in the raw reasoning's place,
    /// and `reasoning_summary_model` -- the utility model -- writes it. The
    /// loop runs it only for raw reasoning, on an unmetered member that is
    /// not the chat model itself; anything else is said once through
    /// `on_thinking_raw`. Off: the reasoning reaches the surface raw, as
    /// before, and nothing new is said.
    bool summarize_reasoning = false;
    std::string reasoning_summary_model;
    /// The summary's cadence is measured on this clock -- a test's; unset is
    /// the steady clock.
    ReasoningSummarizer::Clock summary_clock;
    /// The backend `auto` asks -- the utility model, when the config names
    /// one. Empty decides by rule.
    std::string thinking_judge;

    /// Tools the model may call. Empty means a plain single-turn completion.
    const agent::ToolRegistry* tools = nullptr;

    /// Picks the tools each step offers when the registry is large (26g):
    /// the core, the question's top-ranked tools, and `find_tools` for the
    /// rest. Null -- or one over a registry at or below
    /// `kToolSelectionThreshold` -- offers every tool, as before. The caller
    /// owns it, and a chat keeps one for its whole conversation, so a turn
    /// can keep the last turn's tools and the prompt's start with them.
    ToolSelection* tool_selection = nullptr;

    /// What the selection ranks tools for: the question restated to stand
    /// on its own, where the surface has that (26b). Empty means the last
    /// user message as written.
    std::string selection_query;

    /// Prompts the user. **Null means `ask_user` is never advertised** — not
    /// advertised-and-refused, absent from the request entirely. A model told
    /// it may ask questions on a surface with nobody attached will eventually
    /// ask one, and then either hang or invent the answer.
    AskFn ask;

    /// Gates destructive tools. See agent::permitted — Ask with no confirm
    /// function resolves to deny.
    agent::PermissionChecker permission;
    agent::ConfirmFn confirm;
    /// Why the gate refused, said to the model with the refusal (39b).
    agent::RefusalNote refusal;
    /// The session's permission mode as a word (`manual`, `accept-edits`,
    /// …), read at each step for the turn's record (61a) -- Shift+Tab may
    /// move it mid-turn. Null where no session keeps a mode.
    std::function<std::string()> permission_mode;

    /// Injected into each outgoing request at `transient_at`, never appended to
    /// history. The seam RAG will ride; see splice_transient. The tools'
    /// environment note (`ToolRegistry::environment`) is put ahead of it.
    /// Each message says what it is (57q), so a trim names what it cut.
    std::vector<Injected> transient_prefix;
    std::size_t transient_at = 0;

    /// Where in `history` the turn this run continues starts (57q): a
    /// corrective schema turn continues the turn it corrects, so the results
    /// that answer was built on are this turn's -- sent whole unless the
    /// window overflows -- not an earlier turn's stubs. Unset: the last user
    /// message, a new turn.
    std::optional<std::size_t> turn_start;

    /// Whether the final answer is delivered live through the Reporter.
    /// Status reporting happens either way.
    bool stream_answer = true;

    /// A JSON Schema the answer must satisfy, asked of the provider on every
    /// request through `ChatRequest::Transient::response_schema`. Each wire
    /// translates it where the API has a native mode and ignores it where
    /// not; `run_structured` validates the answer either way. Empty means
    /// prose.
    std::string response_schema;

    /// This run is not a turn of the caller's conversation -- a clerk
    /// distilling a chat, a background summary -- and is marked so on every
    /// request (`ChatRequest::Transient::side_request`): a local backend
    /// runs it on its own context, and the session's cache is untouched.
    bool side_request = false;

    /// Attachments inlined whole (26d), each prepended to the user message it
    /// rides in what is sent -- never in `history`. The budget trims them
    /// last; `RunResult::inline_dropped` names any it could not send.
    std::vector<InlineAttachment> inline_attachments;

    /// The utility backend that summarises a tool result over
    /// `kToolSummaryThreshold` before the model reads it (26b). Empty -- the
    /// default, and whenever no utility model is set -- leaves results as the
    /// tool returned them.
    std::string summary_model;

    /// The conversation's member calls (27f): the run opens a turn on it --
    /// the per-turn count starting over, a call narrated through this run's
    /// Reporter and cancelled with it -- for as long as it runs. Set wherever
    /// the `consult` tool is registered; null for none. The caller owns it.
    ///
    /// It is also where the active suite's validation runs (27g): with it
    /// set, a `validate:` block's `tool_args` checks a gated tool's
    /// arguments before the call runs, and `answers: always` checks the
    /// turn's answer once it is given -- each spending from this same
    /// count. With no suite, no block, or a seam off, nothing changes.
    MemberCalls* member_calls = nullptr;

    /// Hard ceiling on model→tool→model cycles.
    ///
    /// A model can loop calling the same tool forever, and without a bound the
    /// only symptom is a request that never returns while spending money. When
    /// it trips, the loop asks for a final answer with tools withdrawn rather
    /// than erroring — the user gets something usable instead of nothing.
    int max_iterations = 12;

    harness::CancellationToken cancellation;

    /// Hand a client's own tools' calls back rather than run them (60c): a
    /// call to a tool marked `runs: client` is never dispatched -- the step's
    /// other calls run as any do, then the run returns with the client's in
    /// `RunResult::pending_calls`, before the model is called again. The
    /// OpenAI door's mode. Off, such a tool is dispatched like any other: a
    /// live connection's, whose `run` asks the app over its link.
    bool hand_back = false;

    /// With `hand_back`, only the step's first client call is handed back
    /// (OpenAI's `parallel_tool_calls: false`): the rest leave the step
    /// unrun, said in a notice.
    bool hand_back_one = false;
};

struct RunResult {
    /// The final assistant text.
    std::string answer;

    /// Tokens across every model call in the run. `estimated` is true if ANY
    /// call fell back to estimation — a partly-exact total is an estimate.
    TokenCount tokens;

    /// The same accounting split into prompt and completion, summed over the
    /// calls that REPORTED usage and nothing else. `reported()` is false when
    /// no call did -- a served response then omits its usage block rather
    /// than sending zeros, because absent is not zero.
    harness::Usage usage;

    /// Why the FINAL model call stopped, as the provider reported it. A served
    /// response passes it on, because a client reads `length` as "the answer
    /// was cut short" -- and an empty answer from a reasoning model that spent
    /// its whole budget thinking is exactly that, not a `stop`.
    harness::FinishReason finish_reason = harness::FinishReason::Stop;

    /// Model→tool→model cycles performed.
    int iterations = 0;

    /// Whether max_iterations was hit and the answer came from the
    /// tools-withdrawn final call.
    bool hit_iteration_limit = false;

    /// The client's calls handed back (60c, `Options::hand_back`), in the
    /// model's order; empty when the run answered. Non-empty, `answer` is the
    /// step's text, `finish_reason` is `ToolCalls`, and `history` ends with
    /// the assistant message and any results the server ran: a run started
    /// on it with the client's `tool` results appended continues the turn.
    std::vector<harness::ToolCall> pending_calls;

    /// Inlined attachments some request of the run could not send (26d): the
    /// caller retrieves them from then on.
    std::vector<std::string> inline_dropped;

    /// What the turn's tool steps did (61a): one step per assistant message
    /// the run produced while it offered tools, its offered definitions and
    /// its calls' permission words and error flags -- empty for a run that
    /// offered none. A session's driver merges it into `Session::record`
    /// before the turn's save.
    logger::SessionRecord record;

    /// What the turn's tools did (APG-34): the calls that ran and failed,
    /// the files changed and the commands run, classified by the registry's
    /// flags -- all zero and empty for a turn that ran none.
    TurnTools tools;

    /// The standing answer check (27g), when the active suite's
    /// `validate.answers` is `always` and the answer was checked. Said
    /// through the Reporter as it happened; never in `history`.
    std::optional<Validated> answer_check;
};

/// Drives the loop until the model stops asking for tools.
///
/// `history` is extended in place with every turn, so a caller that persists a
/// conversation gets exactly what was said. **Injected transient content never
/// lands there.**
///
/// On an aborted tool phase — the user cancelling an `ask_user` prompt — the
/// half-turn is rolled back out of history before the exception propagates, so
/// no dangling assistant message with unanswered tool calls is left behind.
[[nodiscard]] RunResult run(const harness::Harness& harness,
                            std::vector<harness::ChatMessage>& history, const Options& options,
                            Reporter& reporter);

/// The producer's side of the answer seam (27g): `model`, shown `objection`
/// to the answer that ends `history`, answers it once -- a corrected answer,
/// or why its answer stands -- on a side request over a copy of the
/// conversation, so the transcript is untouched. Empty when it said
/// nothing; a provider's failure throws as `harness.chat` does.
[[nodiscard]] std::string answer_objection(const harness::Harness& harness,
                                           const std::string& model,
                                           const std::vector<harness::ChatMessage>& history,
                                           std::string_view objection,
                                           std::optional<std::int64_t> max_tokens,
                                           const harness::CancellationToken& cancellation);

/// Checks the answer that ends `history` (27g), through `verifier` -- a
/// `/check`, or the loop's standing check: the brief-only verifier call
/// once, and on an objection `model`'s one answer to it, narrated through
/// `narrate`. Nothing is added to `history`.
[[nodiscard]] Validated check_answer(const harness::Harness& harness, const std::string& model,
                                     const std::vector<harness::ChatMessage>& history,
                                     const Verifier& verifier, const SideCallSink& narrate,
                                     std::optional<std::int64_t> max_tokens,
                                     const harness::CancellationToken& cancellation);

/// Convenience overload for callers that want no output at all.
[[nodiscard]] RunResult run(const harness::Harness& harness,
                            std::vector<harness::ChatMessage>& history, const Options& options);

/// The tool definitions for a request under `options`: the registry's tools,
/// plus `ask_user` when an AskFn is present. With a tool selection on, each
/// step offers the part of these it has chosen (26g); this is the whole.
///
/// Exposed for testing the advertisement rule directly — it is a contract, not
/// an implementation detail.
[[nodiscard]] std::vector<harness::Tool> advertised_tools(const Options& options);

}  // namespace apogee::agentloop
