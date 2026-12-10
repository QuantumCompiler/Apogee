#include "machine/protocol.h"

#include <nlohmann/json.hpp>

#include <array>
#include <initializer_list>
#include <string>
#include <vector>

namespace apogee::commands {

namespace {

// --- the fields --------------------------------------------------------------
//
// Each event's fields beside `type`. Every event but `session` may also carry
// `turn` (28f): added once, where the schema is rendered, not restated here.

constexpr std::array<FieldSpec, 8> kCapabilities{{
    {"events", "array", true, "Every event type this build can write.", {}, "string"},
    {"accepts", "array", true, "The line types this session reads on stdin.", {}, "string"},
    {"tools", "boolean", true, "Whether the model can call tools in this session.", {}, {}},
    {"ask",
     "boolean",
     true,
     "Whether ask_user and the permission prompt reach the driver as question events.",
     {},
     {}},
    {"schema", "string", true, "The vocabulary's version, a date.", {}, {}},
    {"structured_output",
     "boolean",
     true,
     "Whether a user line may carry a schema for its answer (59h).",
     {},
     {}},
    {"device_tools",
     "boolean",
     false,
     "A network session's (60b): its devices may offer their own tools with a tools line. "
     "Absent elsewhere.",
     {},
     {}},
    {"client_tools",
     "boolean",
     false,
     "A session with tools (60c): its driver -- an app -- may declare its own tools with a "
     "tools line whose definitions run on the client, and answer each tool_request. Absent "
     "where the session has no tools.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 8> kSession{{
    {"protocol_version",
     "integer",
     true,
     "Bumped only when an existing event's meaning changes.",
     {},
     {}},
    {"model", "string", true, "The backend answering.", {}, {}},
    {"capabilities", "object", true, "What this session can do.", kCapabilities, {}},
    {"next_turn",
     "integer",
     false,
     "A session of user lines: the number its next turn will carry.",
     {},
     {}},
    {"private",
     "boolean",
     false,
     "true for chat --private: nothing of the session is ever written.",
     {},
     {}},
    {"chat_id",
     "string",
     false,
     "The chat this session writes, as chats list, chats show and --resume name it; absent when "
     "it writes none (chat --private).",
     {},
     {}},
    {"suite",
     "string",
     false,
     "The suite the session runs under, fresh or resumed; absent when it runs under none.",
     {},
     {}},
    {"orchestrating",
     "boolean",
     false,
     "An execute session's: whether its root model may play the symphonies on its own.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 1> kThinking{{
    {"budget_reached",
     "boolean",
     false,
     "The reasoning reached its thinking budget and was ended there.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 1> kText{{
    {"text", "string", true, "The text, to concatenate or display as it arrives.", {}, {}},
}};

constexpr std::array<FieldSpec, 3> kRecalledChat{{
    {"id", "string", true, "The chat's id, as chats list and --resume take it.", {}, {}},
    {"name", "string", true, "Its title when it was summarised; empty when it had none.", {}, {}},
    {"updated", "string", true, "When it was last updated before that, ISO 8601.", {}, {}},
}};

constexpr std::array<FieldSpec, 3> kMemory{{
    {"chats", "integer", true, "Past chats' summaries recalled for this turn.", {}, {}},
    {"decisions", "integer", true, "Knowledge records recalled for this turn.", {}, {}},
    {"sessions",
     "array",
     false,
     "Each past chat recalled, in the order sent; absent when chats is 0.",
     kRecalledChat,
     {}},
}};

constexpr std::array<FieldSpec, 6> kSource{{
    {"file", "string", true, "The file as its index names it.", {}, {}},
    {"pages", "array", false, "First and last page, when the excerpt records them.", {}, "integer"},
    {"lines", "array", false, "First and last line, when the excerpt records them.", {}, "integer"},
    {"times", "array", false, "A recording's span, in seconds.", {}, "number"},
    {"score", "number", true, "Its score, on its retriever's scale.", {}, {}},
    {"retriever",
     "string",
     true,
     "lexical, vector or hybrid: the scale the score is on; scales do not compare.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 1> kSources{{
    {"sources", "array", true, "Each excerpt sent, in the order sent.", kSource, {}},
}};

constexpr std::array<FieldSpec, 2> kTodoItem{{
    {"text", "string", true, "What is to be done, in a short line.", {}, {}},
    {"state", "string", true, "pending, active (being done now) or done.", {}, {}},
}};

constexpr std::array<FieldSpec, 1> kTodo{{
    {"items", "array", true, "The whole list, in order; empty when cleared.", kTodoItem, {}},
}};

constexpr std::array<FieldSpec, 2> kUsage{{
    {"input_tokens", "integer", true, "Tokens sent.", {}, {}},
    {"output_tokens", "integer", true, "Tokens generated.", {}, {}},
}};

constexpr std::array<FieldSpec, 4> kTurnTools{{
    {"ran", "integer", true, "Tool calls that reached their tool and ran.", {}, {}},
    {"failed",
     "integer",
     true,
     "Tool calls that ended failed, as their tool_call events say: an error result, or a call "
     "refused unrun.",
     {},
     {}},
    {"files_changed",
     "array",
     true,
     "The files the turn's file-editing calls changed, each once, in order; empty when none "
     "did.",
     {},
     "string"},
    {"commands",
     "array",
     true,
     "The commands the turn ran, in order, as the permission gate names them; empty when none "
     "ran.",
     {},
     "string"},
}};

constexpr std::array<FieldSpec, 9> kResult{{
    {"text", "string", true, "The whole answer, reasoning never in it.", {}, {}},
    {"model", "string", true, "The model that answered.", {}, {}},
    {"finish_reason",
     "string",
     true,
     "Why the turn ended: stop, length, tool_calls, content_filter, cancelled (a cancel "
     "ended it), other -- more may be added.",
     {},
     {}},
    {"usage",
     "object",
     false,
     "Absent when the provider reported none -- absent is not zero.",
     kUsage,
     {}},
    {"json",
     "object|array",
     false,
     "A turn that carried a schema (59h): the answer parsed, conforming or not; absent when it "
     "did not parse.",
     {},
     {}},
    {"conforms",
     "boolean",
     false,
     "A turn that carried a schema: whether the final answer conforms to it.",
     {},
     {}},
    {"attempts",
     "integer",
     false,
     "A turn that carried a schema: model answers taken, 1, or 2 after the one correction.",
     {},
     {}},
    {"errors",
     "array",
     false,
     "A turn that carried a schema: the validator's complaints about the final answer, pointer "
     "first; empty when it conforms.",
     {},
     "string"},
    {"tools",
     "object",
     false,
     "What the turn's tools did (APG-34), on a turn of a session offering tools that can change "
     "something: zero and empty when none ran. Absent elsewhere, and from an older build.",
     kTurnTools,
     {}},
}};

constexpr std::array<FieldSpec, 2> kOption{{
    {"label", "string", true, "The option, as an answer would give it.", {}, {}},
    {"description", "string", true, "What choosing it means.", {}, {}},
}};

constexpr std::array<FieldSpec, 4> kQuestionEntry{{
    {"header", "string", true, "A short label for the question.", {}, {}},
    {"question", "string", true, "The question.", {}, {}},
    {"multi_select", "boolean", true, "Whether more than one option may be chosen.", {}, {}},
    {"options", "array", true, "Offered answers -- free text is always accepted too.", kOption, {}},
}};

constexpr std::array<FieldSpec, 5> kToolCall{{
    {"id",
     "string",
     true,
     "The model's id for the call, as every later event of it names it. It can repeat where "
     "the provider's wire gives none (Gemini's API uses the tool's name): a pending event "
     "under an id seen before is a new call.",
     {},
     {}},
    {"name", "string", true, "The tool.", {}, {}},
    {"state",
     "string",
     true,
     "pending (before its gate), running, done or failed (an error, a refusal, no such tool, "
     "a turn stopped while its permission prompt waited) -- every pending call ends done or "
     "failed; more may be added.",
     {},
     {}},
    {"target",
     "string",
     false,
     "What it acts on, as the gate is told: a path, a command, a host; absent when the tool "
     "names none.",
     {},
     {}},
    {"device",
     "string",
     false,
     "Where the call ran (60b): the connected device -- or, since 60c, the client app -- whose "
     "tool it is; absent for a tool that runs here.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 7> kQuestion{{
    {"questions",
     "array",
     true,
     "Each to be answered by one answer line, in order.",
     kQuestionEntry,
     {}},
    {"kind",
     "string",
     false,
     "permission for the permission gate's question; absent for "
     "ask_user.",
     {},
     {}},
    {"tool", "string", false, "A permission question: the tool asking.", {}, {}},
    {"target", "string", false, "A permission question: its path, command or host.", {}, {}},
    {"outbound", "boolean", false, "A permission question about data leaving the machine.", {}, {}},
    {"detail",
     "string",
     false,
     "An outbound question: the whole URL. A write_file or edit_file question: the change as "
     "a unified diff, cut at 32 KB with a last line saying so.",
     {},
     {}},
    {"tool_call_id",
     "string",
     false,
     "A permission question: the id of the tool_call it asks about.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 1> kError{{
    {"message", "string", true, "Why the turn failed.", {}, {}},
}};

constexpr std::array<FieldSpec, 5> kTaskStarted{{
    {"resumed", "boolean", true, "Whether this run resumed the task.", {}, {}},
    {"history", "array", true, "Every transition before this one.", {}, "object"},
    {"task", "object", true, "The task's whole view.", {}, {}},
    {"task_id", "string", true, "The task.", {}, {}},
    {"transition", "object", true, "The transition, as the ledger wrote it.", {}, {}},
}};

constexpr std::array<FieldSpec, 4> kTaskPlan{{
    {"round", "object|null", true, "The plan turn.", {}, {}},
    {"plan", "string", false, "Once recorded: the plan.", {}, {}},
    {"task_id", "string", true, "The task.", {}, {}},
    {"transition", "object", true, "The transition, as the ledger wrote it.", {}, {}},
}};

constexpr std::array<FieldSpec, 5> kTaskRound{{
    {"round", "object|null", true, "The round.", {}, {}},
    {"checks", "array", false, "Once the round ended: each check's state.", {}, "object"},
    {"rounds_used", "integer", false, "Once the round ended: rounds used of the budget.", {}, {}},
    {"task_id", "string", true, "The task.", {}, {}},
    {"transition", "object", true, "The transition, as the ledger wrote it.", {}, {}},
}};

constexpr std::array<FieldSpec, 5> kTaskGrant{{
    {"task_id", "string", true, "The task.", {}, {}},
    {"round", "integer", true, "The round the grant was used in.", {}, {}},
    {"tool", "string", true, "The tool the grant let through.", {}, {}},
    {"target", "string", true, "What it was let at.", {}, {}},
    {"by", "string", true, "The authority: grant.", {}, {}},
}};

constexpr std::array<FieldSpec, 5> kTaskFinished{{
    {"status", "string", true, "How the task ended.", {}, {}},
    {"reason", "string", true, "Why, in words.", {}, {}},
    {"task", "object", true, "The task's final view.", {}, {}},
    {"task_id", "string", true, "The task.", {}, {}},
    {"transition", "object", true, "The transition, as the ledger wrote it.", {}, {}},
}};

constexpr std::array<FieldSpec, 3> kTaskQueued{{
    {"task_id", "string", true, "The task.", {}, {}},
    {"ahead",
     "integer|null",
     true,
     "How many tasks start before it -- a count, never a name; null where it would never start.",
     {},
     {}},
    {"queued_at", "string", true, "When it joined the line.", {}, {}},
}};

// A long job's events (52b).

constexpr std::array<FieldSpec, 3> kJob{{
    {"verb", "string", true, "The verb running: models pull, video generate, ...", {}, {}},
    {"protocol_version", "integer", true, "As the session event's.", {}, {}},
    {"schema", "string", true, "The vocabulary's version, a date.", {}, {}},
}};

constexpr std::array<FieldSpec, 7> kStage{{
    {"index", "integer", true, "Which step of the chain -- a pipeline's stage -- from 1.", {}, {}},
    {"count", "integer", true, "How many steps the chain has.", {}, {}},
    {"label",
     "string",
     true,
     "The step, in the chain's words: a pipeline's, the stage's name.",
     {},
     {}},
    {"state",
     "string",
     true,
     "started, done or failed; a pipeline's stage, its manifest's word -- pending, training, "
     "evaluating, fusing, passed, failed.",
     {},
     {}},
    {"pipeline_run_id", "string", false, "A pipeline's stage: the pipeline run.", {}, {}},
    {"run_id",
     "string",
     false,
     "A pipeline's stage: its own run, once it has one -- what train eval and train promote take.",
     {},
     {}},
    {"cumulative_score",
     "number",
     false,
     "A pipeline's stage: its cumulative gate's score, 0 to 1, once the gate has scored it.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 5> kBytes{{
    {"done", "integer", true, "Bytes moved so far.", {}, {}},
    {"total", "integer", false, "Bytes in all; absent when unknown, never guessed.", {}, {}},
    {"file", "string", false, "In a tree of files: the one moving.", {}, {}},
    {"index", "integer", false, "Its place in the tree, from 1.", {}, {}},
    {"count", "integer", false, "Files in the tree.", {}, {}},
}};

constexpr FieldSpec kScene{
    "scene", "integer", false, "In a composition: the scene this belongs to, from 1.", {}, {}};

constexpr std::array<FieldSpec, 5> kReady{{
    {"device", "string", true, "Where the runtime runs: cuda, mps, cpu.", {}, {}},
    {"dtype", "string", false, "The precision it loaded in, when the driver says.", {}, {}},
    {"mode", "string", false, "A clip's: t2v or i2v.", {}, {}},
    {"engine", "string", false, "The engine the run takes: torch or mlx.", {}, {}},
    kScene,
}};

constexpr std::array<FieldSpec, 3> kStep{{
    {"step", "integer", true, "Denoising steps done.", {}, {}},
    {"steps", "integer", true, "Steps in all.", {}, {}},
    kScene,
}};

constexpr std::array<FieldSpec, 4> kFrames{{
    {"frames", "integer", true, "Frames written.", {}, {}},
    {"width", "integer", true, "Their width, in pixels.", {}, {}},
    {"height", "integer", true, "Their height, in pixels.", {}, {}},
    kScene,
}};

constexpr std::array<FieldSpec, 2> kAssembling{{
    {"frames", "integer", true, "Frames going into the clip.", {}, {}},
    kScene,
}};

constexpr std::array<FieldSpec, 4> kSegment{{
    {"index", "integer", true, "Which segment of speech, from 1.", {}, {}},
    {"of", "integer", true, "Segments in all.", {}, {}},
    {"seconds", "number", true, "Its length, as the driver counted.", {}, {}},
    kScene,
}};

constexpr std::array<FieldSpec, 3> kSceneEvent{{
    {"scene", "integer", true, "The scene, from 1.", {}, {}},
    {"scenes", "integer", true, "Scenes in the composition.", {}, {}},
    {"state",
     "string",
     true,
     "speaking (its narration), rendering (its clip) or asset (its asset taken as it is).",
     {},
     {}},
}};

// A pipeline's and a cycle pass's (55h).

constexpr std::array<FieldSpec, 6> kIteration{{
    {"iteration", "integer", true, "Training iterations done.", {}, {}},
    {"iterations",
     "integer",
     false,
     "Iterations in all; absent when the trainer did not say.",
     {},
     {}},
    {"loss", "number", true, "The training loss the trainer reported.", {}, {}},
    {"lr", "number", true, "The learning rate it reported.", {}, {}},
    {"throughput", "number", true, "Iterations a second, as it reported.", {}, {}},
    {"stage", "integer", false, "In a pipeline: the stage this belongs to, from 1.", {}, {}},
}};

constexpr std::array<FieldSpec, 2> kPass{{
    {"state",
     "string",
     true,
     "Where the pass is: collecting, merging, training, gating, promoting -- or how it ended: "
     "skipped, failed, halted (the circuit breaker tripped on it), passed.",
     {},
     {}},
    {"text", "string", true, "The line, as the terminal says it.", {}, {}},
}};

constexpr std::array<FieldSpec, 1> kDocument{{
    {"document",
     "object",
     true,
     "The verb's own document, whole: what --output-format json prints.",
     {},
     {}},
}};

// Inbound lines.

constexpr std::array<FieldSpec, 2> kUserLine{{
    {"text", "string", true, "The user's message: one turn.", {}, {}},
    {"schema",
     "object",
     false,
     "A JSON Schema (draft-07) this turn's answer must satisfy (59h): checked, corrected once, "
     "and the verdict on its result.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 1> kAnswerLine{{
    {"text", "string", true, "The answer to the oldest unanswered question.", {}, {}},
}};

constexpr std::array<FieldSpec, 3> kAttachLine{{
    {"path", "string", true, "A file, folder or glob to attach.", {}, {}},
    {"graph", "string", false, "A folder of code: code or off, over the config's.", {}, {}},
    {"images",
     "boolean",
     false,
     "A folder's images read by a model too; by default they are listed, not read.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 2> kClient{{
    {"name", "string", false, "The host application.", {}, {}},
    {"version", "string", false, "Its version.", {}, {}},
}};

constexpr std::array<FieldSpec, 2> kHelloLine{{
    {"client", "object", false, "Who is driving.", kClient, {}},
    {"wants",
     "array",
     false,
     "Words for what the host wants -- recorded, not acted on.",
     {},
     "string"},
}};

constexpr std::array<FieldSpec, 1> kDetachLine{{
    {"path", "string", true, "The attachment to detach, by the name it was attached as.", {}, {}},
}};

constexpr std::array<FieldSpec, 6> kSetLine{{
    {"model",
     "string",
     false,
     "A backend, a roster model, or backend:model, as /model takes it.",
     {},
     {}},
    {"system", "string", false, "The system prompt, replaced whole, as /system takes it.", {}, {}},
    {"think", "string", false, "on, off or auto, as /think takes it.", {}, {}},
    {"effort", "string", false, "An effort level or auto, as /effort takes it.", {}, {}},
    {"temperature",
     "number|string",
     false,
     "The sampling temperature, as /temperature takes it.",
     {},
     {}},
    {"permission_mode",
     "string",
     false,
     "manual, accept-edits, plan, dont-ask or bypass, as --permission-mode takes it; bypass "
     "only in a session launched allowing it.",
     {},
     {}},
}};

// --- the network transport's lines (59b) -------------------------------------
//
// What `serve`'s relay adds on a paired device's connection: never on stdio.

constexpr std::array<FieldSpec, 8> kNetConnectLine{{
    {"session",
     "string",
     true,
     "new to start a session, a live session's id to attach to it, or a saved chat's id to "
     "resume it.",
     {},
     {}},
    {"after",
     "integer",
     false,
     "The last seq this device holds: the events after it are replayed, then it goes live. "
     "Absent replays every event kept.",
     {},
     {}},
    {"command", "string", false, "A new session's command: chat (the default) or execute.", {}, {}},
    {"model", "string", false, "A new session's -m: a backend, as -m takes it.", {}, {}},
    {"suite", "string", false, "A new session's --suite.", {}, {}},
    {"private",
     "boolean",
     false,
     "A new chat that writes nothing (--private); it can be attached while live, never resumed.",
     {},
     {}},
    {"permission_mode",
     "string",
     false,
     "A new session's --permission-mode; bypass is refused over the network.",
     {},
     {}},
    {"cwd",
     "string",
     false,
     "The folder a new session runs in, under a folder serve --workspace names; the first "
     "workspace when absent.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 6> kNetConnected{{
    {"session", "string", true, "The session this connection is attached to, by its id.", {}, {}},
    {"command", "string", true, "chat or execute.", {}, {}},
    {"state", "string", true, "running, waiting (a question is outstanding) or idle.", {}, {}},
    {"last_seq", "integer", true, "The seq of the last event the session has written.", {}, {}},
    {"device", "string", true, "This connection's device, as the registry names it.", {}, {}},
    {"devices",
     "array",
     true,
     "Every device attached to the session, this one included.",
     {},
     "string"},
}};

constexpr std::array<FieldSpec, 3> kNetReplayGap{{
    {"from", "integer", true, "The first seq the replay could not send.", {}, {}},
    {"to", "integer", true, "The last seq the replay could not send.", {}, {}},
    {"read",
     "string",
     false,
     "The read that holds those turns (chats show); absent for a private chat.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 3> kNetAnswered{{
    {"question_seq", "integer", true, "The seq of the question that was answered.", {}, {}},
    {"device", "string", true, "The device whose answer was taken.", {}, {}},
    {"person",
     "string",
     false,
     "The person whose device answered, by name (63d): always the session's own.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 1> kNetEndLine{{
    {"session",
     "string",
     false,
     "The owner's device ending a member's live session it is not attached to (63d); absent, "
     "the session this connection is attached to.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 2> kNetRefused{{
    {"reason", "string", true, "Why the line or the connection was refused.", {}, {}},
    {"line_id", "string", false, "The refused line's line_id, when it carried one.", {}, {}},
}};

constexpr std::array<FieldSpec, 8> kTaskAttached{{
    {"task_id", "string", true, "The task.", {}, {}},
    {"after", "integer", true, "The cursor: the log's lines after this seq follow.", {}, {}},
    {"status", "string", true, "The task's status now.", {}, {}},
    {"live",
     "boolean",
     true,
     "Whether a process runs the task now: its lines follow live.",
     {},
     {}},
    {"logged",
     "boolean",
     true,
     "Whether the task has an event log; a task run before the log existed has none.",
     {},
     {}},
    {"last_seq", "integer", true, "The seq of the log's last line now, or 0.", {}, {}},
    {"task", "object", true, "The task's whole view.", {}, {}},
    {"history",
     "array",
     false,
     "A task with no log: every transition its ledger holds.",
     {},
     "object"},
}};

constexpr std::array<FieldSpec, 7> kPipelineAttached{{
    {"pipeline_id", "string", true, "The pipeline run.", {}, {}},
    {"after", "integer", true, "The cursor: the log's lines after this seq follow.", {}, {}},
    {"status", "string", true, "The pipeline's status now, as its manifest says it.", {}, {}},
    {"live",
     "boolean",
     true,
     "Whether a process runs the pipeline now (holds its lock): its lines follow live.",
     {},
     {}},
    {"logged",
     "boolean",
     true,
     "Whether the pipeline has an event log; a pipeline run before the log existed has none.",
     {},
     {}},
    {"last_seq", "integer", true, "The seq of the log's last line now, or 0.", {}, {}},
    {"pipeline", "object", true, "train pipeline status <id>'s document.", {}, {}},
}};

constexpr std::array<FieldSpec, 2> kNetAttachLine{{
    {"task_id", "string", true, "The task to follow.", {}, {}},
    {"after",
     "integer",
     false,
     "The last seq this device holds of the task's log: the lines after it are sent, then the "
     "live ones. Absent sends every line.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 3> kQueued{{
    {"backend", "string", true, "The backend the model call waits for.", {}, {}},
    {"position",
     "integer",
     true,
     "How many calls are ahead of it; 0 once it runs (said once, when it does).",
     {},
     {}},
    {"reason",
     "string",
     true,
     "busy (the backend's lane is in use) or memory (its load waits for room).",
     {},
     {}},
}};

// --- the capability document (59g) ---------------------------------------------
//
// One read, not a line of the stream: `$defs/capability_document`. Each
// entry names a configured thing by name, with kinds, counts and booleans --
// never a value (a key, a path, a prompt).

constexpr std::array<FieldSpec, 2> kCapCaller{{
    {"kind",
     "string",
     true,
     "local (the stdio verb), device or app -- a string that may grow.",
     {},
     {}},
    {"name", "string", false, "The paired device's or app's name; absent for local.", {}, {}},
}};

constexpr std::array<FieldSpec, 9> kCapBackend{{
    {"name", "string", true, "The backend's key, as a request names it.", {}, {}},
    {"type", "string", true, "Its type: mock, llamacpp, mlx, anthropic, openai, ...", {}, {}},
    {"kind",
     "string",
     true,
     "local, api (a provider's API by key) or subscription (a vendor CLI) -- may grow.",
     {},
     {}},
    {"model",
     "string",
     false,
     "The model it names, for an entry that picks its model by name; absent for local weights.",
     {},
     {}},
    {"default", "boolean", true, "Where a request naming no backend lands.", {}, {}},
    {"generates",
     "boolean",
     true,
     "Whether it answers a chat; false for an embedding-only model.",
     {},
     {}},
    {"embeds", "boolean", true, "Whether it embeds (the Harness's own probe).", {}, {}},
    {"sees",
     "boolean",
     true,
     "Whether it accepts images; true for a provider that does not declare the capability.",
     {},
     {}},
    {"openai",
     "boolean",
     true,
     "Whether the OpenAI door (/v1/chat/completions) serves it; false on the stdio form.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 4> kCapCollection{{
    {"name", "string", true, "The collection's name.", {}, {}},
    {"chunks", "integer", true, "Its chunks.", {}, {}},
    {"sources", "integer", true, "Its sources, counted, never named.", {}, {}},
    {"graph", "boolean", true, "Whether a knowledge graph is built over it.", {}, {}},
}};

constexpr std::array<FieldSpec, 2> kCapGraph{{
    {"name", "string", true, "The named graph.", {}, {}},
    {"collections", "array", true, "Its member collections.", {}, "string"},
}};

constexpr std::array<FieldSpec, 4> kCapTool{{
    {"name", "string", true, "The tool's name.", {}, {}},
    {"description", "string", true, "What it does.", {}, {}},
    {"input_schema", "object", true, "Its arguments' JSON Schema.", {}, {}},
    {"read_only", "boolean", true, "Neither writes nor reaches a website.", {}, {}},
}};

constexpr std::array<FieldSpec, 1> kCapNamed{{
    {"name", "string", true, "Its name.", {}, {}},
}};

constexpr std::array<FieldSpec, 4> kCapRecipe{{
    {"name", "string", true, "The recipe, as task run --recipe names it.", {}, {}},
    {"description", "string", true, "What it does.", {}, {}},
    {"input", "string", true, "What --input is for; empty when it takes none.", {}, {}},
    {"tools", "boolean", true, "Whether its turns are offered tools.", {}, {}},
}};

constexpr std::array<FieldSpec, 3> kCapAgent{{
    {"name", "string", true, "The agent.", {}, {}},
    {"description", "string", true, "What it does.", {}, {}},
    {"output_schema", "boolean", true, "Whether it answers to an output schema.", {}, {}},
}};

constexpr std::array<FieldSpec, 2> kCapCommand{{
    {"family", "string", true, "The command's first word.", {}, {}},
    {"leaves", "array", true, "The commands of the family the caller may run.", {}, "string"},
}};

constexpr std::array<FieldSpec, 3> kCapProblem{{
    {"kind",
     "string",
     true,
     "What could not be read: backend, collection, recipe -- may grow.",
     {},
     {}},
    {"name", "string", false, "Its name, when it has one.", {}, {}},
    {"message", "string", true, "What happened, never why (a reason may carry a path).", {}, {}},
}};

// --- the tool definition (60a) --------------------------------------------------
//
// One tool, described: `agent::to_json`'s form, `$defs/tool_definition`. No
// event carries one yet; a device's offer (60b) is the first.

constexpr std::array<FieldSpec, 3> kToolHints{{
    {"read_only", "boolean", true, "It changes nothing.", {}, {}},
    {"destructive",
     "boolean",
     true,
     "It may change or delete what is there (meaningful when not read-only).",
     {},
     {}},
    {"open_world", "boolean", true, "It reaches beyond the machine: a website, a service.", {}, {}},
}};

constexpr std::array<FieldSpec, 2> kToolOrigin{{
    {"kind",
     "string",
     true,
     "native, mcp, served, symphony, device or client -- a string that may grow.",
     {},
     {}},
    {"server",
     "string",
     false,
     "The MCP server, device or client app it came from (stdio for a local driver, 60c); absent "
     "for any other origin.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 10> kToolDefinition{{
    {"name", "string", true, "The tool's name, as a model calls it.", {}, {}},
    {"title", "string", false, "A human title; absent when none was given.", {}, {}},
    {"description", "string", true, "What it does, as a model is shown it.", {}, {}},
    {"input_schema", "object", true, "Its arguments' JSON Schema.", {}, {}},
    {"hints",
     "object",
     true,
     "What it says of itself, MCP's hints by Apogee's names: never trusted for safety.",
     kToolHints,
     {}},
    {"permission",
     "string",
     true,
     "What the gate does with a call: read (never asks), edit (accept-edits runs it), write, "
     "outbound (asked per host), listed (allowed where the config lists it) or client (a client "
     "app's own, which it decides, 60c) -- may grow.",
     {},
     {}},
    {"kind",
     "string",
     true,
     "ACP's ToolKind word: read, edit, delete, move, search, execute, think, fetch, "
     "switch_mode or other -- may grow.",
     {},
     {}},
    {"target_is_path",
     "boolean",
     true,
     "The target it names is a path, drawn as the call's location.",
     {},
     {}},
    {"runs",
     "string",
     true,
     "harness (the process whose loop calls it), device (a connected device) or client (a "
     "client app's own code, never run by Apogee, 60c) -- may grow.",
     {},
     {}},
    {"origin", "object", true, "Where the definition came from.", kToolOrigin, {}},
}};

// Device tools (60b): a connected device's own tools, declared, called and
// answered over the session's connection -- and, since 60c, a client app's
// own tools, on the same lines.
constexpr std::array<FieldSpec, 4> kToolsLine{{
    {"device",
     "string",
     false,
     "The device -- or client app -- offering them. Over the network the relay names it, "
     "whatever the line says; over stdio it is the driver's word (local when absent, or stdio "
     "for a client's own tools).",
     {},
     {}},
    {"grant", "string", false, "The folder the device's person granted.", {}, {}},
    {"tools",
     "array",
     true,
     "Every tool offered, each a tool definition (#/$defs/tool_definition); an empty list "
     "withdraws them. Definitions marked runs: client make the line a client app's own tools "
     "(60c), kept by their own names.",
     kToolDefinition,
     {}},
    {"disconnected",
     "boolean",
     false,
     "Written by the relay alone, with an empty list: the device's connection dropped.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 4> kToolRequest{{
    {"call_id", "string", true, "The call, as its progress, result and cancel name it.", {}, {}},
    {"device", "string", true, "The device -- or client app -- whose tool it is.", {}, {}},
    {"name", "string", true, "The tool, by the name it was declared by.", {}, {}},
    {"arguments",
     "object|string",
     true,
     "The model's arguments: an object, or the text the model wrote when it was none.",
     {},
     {}},
}};

constexpr std::array<FieldSpec, 2> kToolCancel{{
    {"call_id", "string", true, "The call the turn's cancel ended.", {}, {}},
    {"device", "string", true, "The device -- or client app -- whose tool it is.", {}, {}},
}};

constexpr std::array<FieldSpec, 3> kToolProgress{{
    {"call_id", "string", true, "The call.", {}, {}},
    {"text", "string", true, "A line of progress -- droppable.", {}, {}},
    {"device", "string", false, "Named by the relay over the network.", {}, {}},
}};

constexpr std::array<FieldSpec, 4> kToolResult{{
    {"call_id", "string", true, "The call it answers.", {}, {}},
    {"content", "string", true, "The tool's result, as the model reads it.", {}, {}},
    {"is_error", "boolean", true, "Whether it is a failure the model reads.", {}, {}},
    {"device", "string", false, "Named by the relay over the network.", {}, {}},
}};

// --- the audit log (62f) --------------------------------------------------------
//
// One read: `$defs/audit_document`, what `apogee audit list --output-format
// json` prints and `GET /v1/admin/audit` answers. Names and outcomes only --
// no field for a prompt, an argument, a key or a token.

constexpr std::array<FieldSpec, 7> kAuditActor{{
    {"kind",
     "string",
     true,
     "local, admin, device, app, anonymous or unknown -- a string that may grow (person, 63a).",
     {},
     {}},
    {"name", "string", false, "A device's or app's registry name.", {}, {}},
    {"device", "string", false, "An app's device.", {}, {}},
    {"user", "string", false, "A local actor's OS account.", {}, {}},
    {"via", "string", false, "A local actor's channel: terminal, pipe or machine.", {}, {}},
    {"peer", "string", false, "An HTTP actor's peer address, the socket's own.", {}, {}},
    {"task", "string", false, "The task the act ran inside.", {}, {}},
}};

constexpr std::array<FieldSpec, 3> kAuditTokens{{
    {"prompt", "integer", true, "Prompt tokens.", {}, {}},
    {"completion", "integer", true, "Completion tokens.", {}, {}},
    {"estimated", "boolean", true, "Estimated, where the backend reported none.", {}, {}},
}};

constexpr std::array<FieldSpec, 14> kAuditEntry{{
    {"v", "integer", true, "The entry's shape version; it only grows.", {}, {}},
    {"time", "string", true, "UTC with milliseconds.", {}, {}},
    {"actor", "object", true, "Who acted.", kAuditActor, {}},
    {"door",
     "string",
     true,
     "cli, admin, inference, harness, command or task -- may grow.",
     {},
     {}},
    {"action",
     "string",
     true,
     "The command's words without arguments, or the method and route pattern.",
     {},
     {}},
    {"target", "array", true, "What it touched, by name.", {}, "string"},
    {"detail",
     "object",
     false,
     "Allow-listed values only (a permission's level, a host, a role pointer), as strings.",
     {},
     {}},
    {"outcome", "string", true, "ok, refused or error.", {}, {}},
    {"status", "integer", false, "The HTTP status, over HTTP.", {}, {}},
    {"reason", "string", false, "The error's type, never its message.", {}, {}},
    {"backend", "string", false, "The backend that served an inference request.", {}, {}},
    {"session", "string", false, "Its session id.", {}, {}},
    {"tokens", "object", false, "Its usage.", kAuditTokens, {}},
    {"count", "integer", false, "Identical refusals collapsed into this entry.", {}, {}},
}};

constexpr std::array<FieldSpec, 7> kAuditDocument{{
    {"object", "string", true, "Always audit.", {}, {}},
    {"entries", "array", true, "The entries that match, newest first.", kAuditEntry, {}},
    {"keep_days", "integer", true, "audit.keep_days: how many days are kept.", {}, {}},
    {"oldest",
     "string|null",
     true,
     "The oldest day file kept, YYYY-MM-DD; null with none.",
     {},
     {}},
    {"newest", "string|null", true, "The newest day file, YYYY-MM-DD; null with none.", {}, {}},
    {"skipped", "integer", true, "Lines that did not parse, skipped and left as written.", {}, {}},
    {"truncated", "boolean", true, "More entries matched than the limit.", {}, {}},
}};

constexpr std::array<FieldSpec, 14> kCapabilityDocument{{
    {"object", "string", true, "Always capabilities.", {}, {}},
    {"protocol_version", "integer", true, "The machine protocol's version.", {}, {}},
    {"schema", "string", true, "The vocabulary's version, a date.", {}, {}},
    {"version", "string", true, "This binary's version.", {}, {}},
    {"caller", "object", true, "Who asked.", kCapCaller, {}},
    {"backends", "array", true, "The backends the caller may use.", kCapBackend, {}},
    {"collections",
     "array",
     true,
     "The collections on disk the caller may read.",
     kCapCollection,
     {}},
    {"graphs", "array", true, "The named graphs over the caller's collections.", kCapGraph, {}},
    {"tools", "array", true, "The tools Apogee runs for the caller.", kCapTool, {}},
    {"mcp_servers",
     "array",
     true,
     "The enabled MCP servers, by name; their tools not enumerated.",
     kCapNamed,
     {}},
    {"recipes", "array", true, "The task recipes the caller may run.", kCapRecipe, {}},
    {"agents", "array", true, "The agents the caller may run.", kCapAgent, {}},
    {"commands",
     "array",
     true,
     "The command families the caller may run, with their leaves.",
     kCapCommand,
     {}},
    {"problems",
     "array",
     true,
     "Entries that could not be read, left out of their list.",
     kCapProblem,
     {}},
}};

// --- the lines -----------------------------------------------------------------

constexpr std::array<LineSpec, 33> kOutbound{{
    LineSpec{"session",
             "Once, first, unprompted: the protocol version, the model, the session's "
             "capabilities.",
             kSession},
    LineSpec{"thinking", "The model began reasoning; again with budget_reached when it ran out.",
             kThinking},
    LineSpec{"thinking_delta", "A chunk of reasoning -- droppable.", kText},
    LineSpec{"memory", "What a turn was handed from earlier conversations.", kMemory},
    LineSpec{"sources", "The excerpts retrieval sent the model, before the answer.", kSources},
    LineSpec{"tool_status", "A tool running, or another model call the turn makes.", kText},
    LineSpec{"tool_call", "One tool call's state, as it moves: pending, running, done, failed.",
             kToolCall},
    LineSpec{"notice", "A line for the user that is neither progress nor an error.", kText},
    LineSpec{"todo", "The session's todo, whole, as the model last wrote it.", kTodo},
    LineSpec{"answer_start", "An answer begins.", {}},
    LineSpec{"answer_delta", "A chunk of answer text.", kText},
    LineSpec{"answer_end", "The answer ended.", {}},
    LineSpec{"result", "Ends a turn, with the whole answer.", kResult},
    LineSpec{"question", "A question that waits for answer lines.", kQuestion},
    LineSpec{"error", "A turn failed: ends it in place of a result.", kError},
    LineSpec{"task_queued", "A served task waits for a slot, and its place in line.", kTaskQueued},
    LineSpec{"task_started", "A task run started or resumed.", kTaskStarted},
    LineSpec{"task_plan", "A task's plan turn started, or its plan was recorded.", kTaskPlan},
    LineSpec{"task_round", "A task's round started or ended.", kTaskRound},
    LineSpec{"task_grant", "A call a task's grant let through.", kTaskGrant},
    LineSpec{"task_finished", "A task ended.", kTaskFinished},
    LineSpec{"job", "A long job's first event: the verb and the versions.", kJob},
    LineSpec{"stage", "A step of a job's chain -- a pipeline's stage, as its manifest records it.",
             kStage},
    LineSpec{"bytes", "Bytes a job has moved, and of how many when known.", kBytes},
    LineSpec{"ready", "A job's runtime loaded, and on what.", kReady},
    LineSpec{"step", "A denoising step done.", kStep},
    LineSpec{"frames", "A clip's frames written.", kFrames},
    LineSpec{"assembling", "A clip's frames going into it.", kAssembling},
    LineSpec{"segment", "A segment of speech made.", kSegment},
    LineSpec{"scene", "A composition's scene begun: speaking, rendering or its asset.",
             kSceneEvent},
    LineSpec{"iteration", "A training iteration done, as the trainer reported it.", kIteration},
    LineSpec{"pass", "A line of a cycle pass's narration, with where the pass is.", kPass},
    LineSpec{"document", "A job's last event: the verb's own document.", kDocument},
}};

constexpr std::array<LineSpec, 8> kInbound{{
    LineSpec{"user", "A user turn.", kUserLine},
    LineSpec{"answer", "An answer to a pending question.", kAnswerLine},
    LineSpec{"attach", "Something to attach to the chat.", kAttachLine},
    LineSpec{"hello", "An optional first line: who is driving.", kHelloLine},
    LineSpec{"cancel", "Stop the turn in flight, as Ctrl-C would.", {}},
    LineSpec{"detach", "Detach an attachment, as /detach does.", kDetachLine},
    LineSpec{"set",
             "Move the session's run settings from the next turn, as their slash commands do.",
             kSetLine},
    LineSpec{"compact", "Compact the conversation's history now, as /compact does.", {}},
}};

constexpr std::array<LineSpec, 4> kNetworkOutbound{{
    LineSpec{"net_connected",
             "The connection is attached: the replay is sent, and live events follow.",
             kNetConnected},
    LineSpec{"net_replay_gap",
             "Events the replay no longer keeps, after the session event: read them with chats "
             "show.",
             kNetReplayGap},
    LineSpec{"net_answered",
             "A question was answered from a device: close its card. In the session's log.",
             kNetAnswered},
    LineSpec{"net_refused", "A line or the connection refused, and why.", kNetRefused},
}};

constexpr std::array<LineSpec, 1> kChannelOutbound{{
    LineSpec{"queued",
             "A served session's model call waits its turn on the server, or runs now: only a "
             "session whose model calls go through serve's lanes (a network session) says it.",
             kQueued},
}};

constexpr std::array<LineSpec, 2> kAttachOutbound{{
    LineSpec{"task_attached",
             "task attach's first line: the task, its view and the cursor its log's lines "
             "follow from. Only task attach writes it.",
             kTaskAttached},
    LineSpec{"pipeline_attached",
             "train pipeline attach's first line: the pipeline, its status document and the "
             "cursor its log's lines follow from. Only train pipeline attach writes it.",
             kPipelineAttached},
}};

constexpr std::array<LineSpec, 4> kNetworkInbound{{
    LineSpec{"net_connect", "Start, attach to or resume a session, from a cursor.",
             kNetConnectLine},
    LineSpec{"net_attach", "Follow a task's event log from a cursor, as task attach does.",
             kNetAttachLine},
    LineSpec{"net_leave", "Detach this connection; the session runs on.", {}},
    LineSpec{"net_end", "End the session: its child's stdin is closed.", kNetEndLine},
}};

constexpr std::array<LineSpec, 2> kDeviceOutbound{{
    LineSpec{"tool_request",
             "A call to a connected device's own tool (60b), or a client app's (60c), for it "
             "alone: run it under its own gate and answer with tool_result.",
             kToolRequest},
    LineSpec{"tool_cancel",
             "The turn was cancelled while a device's or client's call was out (60b, 60c): stop "
             "it if you can; its result will be dropped.",
             kToolCancel},
}};

constexpr std::array<LineSpec, 3> kDeviceInbound{{
    LineSpec{"tools",
             "A device's own tools offered to the session it drives (60b) -- or a client app's "
             "own, marked runs: client (60c) -- for its next turn; an empty list withdraws them.",
             kToolsLine},
    LineSpec{"tool_progress", "Progress on a device's or client's call -- droppable.",
             kToolProgress},
    LineSpec{"tool_result", "A device's or client's call answered.", kToolResult},
}};

template <std::size_t N>
[[nodiscard]] constexpr std::array<std::string_view, N> types_of(
    const std::array<LineSpec, N>& lines) {
    std::array<std::string_view, N> out{};
    for (std::size_t i = 0; i < N; ++i) {
        out[i] = lines[i].type;
    }
    return out;
}

constexpr std::array<std::string_view, kOutbound.size()> kOutboundTypes = types_of(kOutbound);
constexpr std::array<std::string_view, kInbound.size()> kInboundTypes = types_of(kInbound);

constexpr FieldSpec kTurn{"turn",
                          "integer",
                          false,
                          "In a driven chat or execute: the turn this event belongs to, the "
                          "number of its user line.",
                          {},
                          {}};

constexpr FieldSpec kSeq{"seq",
                         "integer",
                         false,
                         "On the network transport (59b): the event's number in its session, "
                         "from 1. A cursor is the last seq a device holds. On task attach's "
                         "lines (59e): the line's number in its task's event log, from 1; on "
                         "train pipeline attach's (65c), in its pipeline's.",
                         {},
                         {}};

constexpr FieldSpec kLineId{"line_id",
                            "string",
                            false,
                            "On the network transport (59b): a client-chosen id; a resend of an "
                            "id the session has seen is dropped. Removed before the child reads "
                            "the line.",
                            {},
                            {}};

[[nodiscard]] nlohmann::json type_of(std::string_view type) {
    const std::size_t bar = type.find('|');
    if (bar == std::string_view::npos) {
        return std::string{type};
    }
    return nlohmann::json::array(
        {std::string{type.substr(0, bar)}, std::string{type.substr(bar + 1)}});
}

[[nodiscard]] nlohmann::json object_of(std::span<const FieldSpec> fields,
                                       std::span<const FieldSpec* const> extras = {});

[[nodiscard]] nlohmann::json field_schema(const FieldSpec& field) {
    nlohmann::json schema = nlohmann::json::object();
    schema["type"] = type_of(field.type);
    schema["description"] = std::string{field.description};
    const std::span<const FieldSpec> nested_fields{field.properties.begin(),
                                                   field.properties.end()};
    if (field.type.starts_with("object") && !nested_fields.empty()) {
        nlohmann::json nested = object_of(nested_fields);
        schema["properties"] = nested["properties"];
        schema["required"] = nested["required"];
        schema["additionalProperties"] = true;
    }
    if (field.type == "array") {
        if (!nested_fields.empty()) {
            schema["items"] = object_of(nested_fields);
        } else if (!field.items.empty()) {
            schema["items"] = nlohmann::json{{"type", std::string{field.items}}};
        }
    }
    return schema;
}

nlohmann::json object_of(std::span<const FieldSpec> fields,
                         std::span<const FieldSpec* const> extras) {
    nlohmann::json schema = nlohmann::json::object();
    schema["type"] = "object";
    nlohmann::json properties = nlohmann::json::object();
    nlohmann::json required = nlohmann::json::array();
    for (const FieldSpec& field : fields) {
        properties[std::string{field.name}] = field_schema(field);
        if (field.required) {
            required.push_back(std::string{field.name});
        }
    }
    for (const FieldSpec* extra : extras) {
        if (!properties.contains(std::string{extra->name})) {
            properties[std::string{extra->name}] = field_schema(*extra);
        }
    }
    schema["properties"] = std::move(properties);
    schema["required"] = std::move(required);
    // The stability promise: a field a later build adds validates.
    schema["additionalProperties"] = true;
    return schema;
}

/// A line's definition: its fields, and its `type` pinned to its name.
[[nodiscard]] nlohmann::json line_schema(const LineSpec& line, bool outbound) {
    // Every event but `session` may carry `turn` (28f); every event `seq`, and
    // every inbound line `line_id`, on the network transport (59b).
    static constexpr std::array<const FieldSpec*, 2> kEventExtras{&kTurn, &kSeq};
    static constexpr std::array<const FieldSpec*, 1> kSessionExtras{&kSeq};
    static constexpr std::array<const FieldSpec*, 1> kInboundExtras{&kLineId};
    const std::span<const FieldSpec* const> extras =
        !outbound                       ? std::span<const FieldSpec* const>{kInboundExtras}
        : line.type == "session"        ? std::span<const FieldSpec* const>{kSessionExtras}
        : line.type.starts_with("net_") ? std::span<const FieldSpec* const>{kSessionExtras}
                                        : std::span<const FieldSpec* const>{kEventExtras};
    nlohmann::json schema = object_of(line.fields, extras);
    schema["description"] = std::string{line.description};
    schema["properties"]["type"] = nlohmann::json{{"const", std::string{line.type}}};
    schema["required"].insert(schema["required"].begin(), "type");
    return schema;
}

/// One direction: an object with a string `type`, and a known type held to
/// its definition -- an unknown one validates, as the promise says it must.
[[nodiscard]] nlohmann::json direction(std::initializer_list<std::span<const LineSpec>> groups,
                                       std::string_view prefix, std::string_view description) {
    nlohmann::json schema = nlohmann::json::object();
    schema["description"] = std::string{description};
    schema["type"] = "object";
    schema["required"] = nlohmann::json::array({"type"});
    schema["properties"] = nlohmann::json{{"type", {{"type", "string"}}}};
    nlohmann::json each = nlohmann::json::array();
    std::vector<const LineSpec*> all;
    for (const std::span<const LineSpec> group : groups) {
        for (const LineSpec& line : group) {
            all.push_back(&line);
        }
    }
    for (const LineSpec* known : all) {
        const LineSpec& line = *known;
        nlohmann::json when = nlohmann::json::object();
        when["if"] = nlohmann::json{{"properties", {{"type", {{"const", std::string{line.type}}}}}},
                                    {"required", nlohmann::json::array({"type"})}};
        when["then"] =
            nlohmann::json{{"$ref", "#/$defs/" + std::string{prefix} + std::string{line.type}}};
        each.push_back(std::move(when));
    }
    schema["allOf"] = std::move(each);
    return schema;
}

}  // namespace

std::span<const LineSpec> machine_events() noexcept {
    return kOutbound;
}

std::span<const LineSpec> machine_inbound() noexcept {
    return kInbound;
}

std::span<const LineSpec> machine_network_events() noexcept {
    return kNetworkOutbound;
}

std::span<const LineSpec> machine_channel_events() noexcept {
    return kChannelOutbound;
}

std::span<const LineSpec> machine_attach_events() noexcept {
    return kAttachOutbound;
}

std::span<const LineSpec> machine_network_inbound() noexcept {
    return kNetworkInbound;
}

std::span<const LineSpec> machine_device_events() noexcept {
    return kDeviceOutbound;
}

std::span<const LineSpec> machine_device_inbound() noexcept {
    return kDeviceInbound;
}

std::span<const FieldSpec> capability_document_fields() noexcept {
    return kCapabilityDocument;
}

std::span<const FieldSpec> audit_document_fields() noexcept {
    return kAuditDocument;
}

std::span<const FieldSpec> tool_definition_fields() noexcept {
    return kToolDefinition;
}

std::span<const std::string_view> machine_event_types() noexcept {
    return kOutboundTypes;
}

std::span<const std::string_view> machine_inbound_types() noexcept {
    return kInboundTypes;
}

nlohmann::json machine_schema() {
    nlohmann::json schema = nlohmann::json::object();
    schema["$schema"] = "https://json-schema.org/draft/2020-12/schema";
    schema["$id"] = "https://github.com/QuantumCompiler/Apogee/machine-schema/" +
                    std::string{kMachineSchemaVersion};
    schema["title"] = "Apogee machine mode";
    schema["description"] =
        "One JSON object per line. The root validates a line Apogee writes on stdout, or on a "
        "paired device's connection to serve; #/$defs/inbound a line a driver writes on stdin "
        "or that connection. An unknown type validates, and every "
        "line admits fields it does not name: ignore what you do not know.";
    schema["x-apogee"] = nlohmann::json{{"protocol_version", kMachineProtocolVersion},
                                        {"schema", std::string{kMachineSchemaVersion}}};
    nlohmann::json defs = nlohmann::json::object();
    defs["outbound"] =
        direction({kOutbound, kChannelOutbound, kAttachOutbound, kNetworkOutbound, kDeviceOutbound},
                  "event_", "A line Apogee writes.");
    defs["inbound"] =
        direction({kInbound, kNetworkInbound, kDeviceInbound}, "line_", "A line a driver writes.");
    for (const LineSpec& line : kOutbound) {
        defs["event_" + std::string{line.type}] = line_schema(line, true);
    }
    for (const LineSpec& line : kNetworkOutbound) {
        defs["event_" + std::string{line.type}] = line_schema(line, true);
    }
    for (const LineSpec& line : kChannelOutbound) {
        defs["event_" + std::string{line.type}] = line_schema(line, true);
    }
    for (const LineSpec& line : kAttachOutbound) {
        defs["event_" + std::string{line.type}] = line_schema(line, true);
    }
    for (const LineSpec& line : kDeviceOutbound) {
        defs["event_" + std::string{line.type}] = line_schema(line, true);
    }
    for (const LineSpec& line : kInbound) {
        defs["line_" + std::string{line.type}] = line_schema(line, false);
    }
    for (const LineSpec& line : kDeviceInbound) {
        defs["line_" + std::string{line.type}] = line_schema(line, false);
    }
    for (const LineSpec& line : kNetworkInbound) {
        defs["line_" + std::string{line.type}] = line_schema(line, false);
    }
    // The capability document (59g): a read of its own, beside the lines.
    nlohmann::json capabilities = object_of(kCapabilityDocument);
    capabilities["description"] =
        "What the caller may use: apogee __capabilities and GET /v1/harness/capabilities. Every "
        "list is present ([] when empty); what a scope does not name is absent, never denied.";
    capabilities["properties"]["object"] = nlohmann::json{{"const", "capabilities"}};
    defs["capability_document"] = std::move(capabilities);
    // One tool, described (60a): what every surface reads, and what a
    // device's offer will carry (60b).
    nlohmann::json tool = object_of(kToolDefinition);
    tool["description"] =
        "One tool, described once: what it is, what it may do, what the gate does with it and "
        "where it runs (tools.md, One definition for every tool). A device's tools line "
        "carries them (60b).";
    defs["tool_definition"] = std::move(tool);
    // The audit log (62f): a read of its own.
    nlohmann::json audit = object_of(kAuditDocument);
    audit["description"] =
        "Who changed, approved or used what: the audit list verb's JSON and GET /v1/admin/audit. "
        "Names and outcomes, never contents or a secret.";
    audit["properties"]["object"] = nlohmann::json{{"const", "audit"}};
    defs["audit_document"] = std::move(audit);
    schema["$defs"] = std::move(defs);
    schema["$ref"] = "#/$defs/outbound";
    return schema;
}

}  // namespace apogee::commands
