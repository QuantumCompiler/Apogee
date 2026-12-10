#include "machine/json_reporter.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <istream>
#include <stdexcept>

#include "contracts/errors.h"
#include "machine/driver_input.h"
#include "tasks/view.h"

namespace apogee::commands {
namespace {

/// Builds an event object with its type already set.
[[nodiscard]] nlohmann::json event(std::string_view type) {
    nlohmann::json object;
    object["type"] = std::string{type};
    return object;
}

/// A bounded copy of a driver's text for the log: a hello is the client's own
/// words, and a log line is not the place for an essay.
[[nodiscard]] std::string bounded(std::string text) {
    constexpr std::size_t kLimit = 200;
    if (text.size() > kLimit) {
        text.resize(kLimit);
        text += "...";
    }
    return text;
}

}  // namespace

JsonReporter::JsonReporter(std::ostream& out) : out_{&out} {}

void JsonReporter::write(nlohmann::json object) {
    // Every event of an open turn carries its number (28f) -- the session
    // event never does: it is before any turn.
    if (turn_.has_value() && object.value("type", std::string{}) != "session") {
        object["turn"] = *turn_;
    }
    // One object per line, flushed immediately. Flushing per event is the point
    // of a streaming protocol: a driver rendering live must not wait for a
    // buffer to fill, and the whole reason this mode exists is that a GUI wants
    // tokens as they arrive.
    //
    // Never a throw for the bytes in it. The answer and its reasoning arrive
    // as whole characters already (the Harness's streams), but an event's
    // other text comes from anywhere -- a vendor CLI's stderr tail cut at a
    // byte bound, a name on disk -- and a writer that threw would end the
    // session over a notice. What is not UTF-8 is said as U+FFFD; valid text is
    // written byte for byte as a strict dump writes it.
    (*out_) << object.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
    out_->flush();
}

void JsonReporter::begin_turn(std::int64_t turn) {
    turn_ = turn;
    turn_text_.clear();
}

void JsonReporter::end_turn() {
    turn_.reset();
    turn_text_.clear();
}

const std::string& JsonReporter::turn_text() const noexcept {
    return turn_text_;
}

void JsonReporter::begin_session(std::string_view model, const MachineCapabilities& capabilities,
                                 std::optional<std::int64_t> next_turn, bool private_chat,
                                 std::string_view chat_id, std::string_view suite,
                                 std::optional<bool> orchestrating) {
    nlohmann::json object = event("session");
    object["protocol_version"] = kMachineProtocolVersion;
    object["model"] = std::string{model};
    nlohmann::json announced = nlohmann::json::object();
    announced["events"] = nlohmann::json::array();
    for (const std::string_view type : machine_event_types()) {
        announced["events"].push_back(std::string{type});
    }
    if (capabilities.served) {
        for (const LineSpec& line : machine_channel_events()) {
            announced["events"].push_back(std::string{line.type});
        }
    }
    announced["accepts"] = nlohmann::json::array();
    for (const std::string_view type : capabilities.accepts) {
        announced["accepts"].push_back(std::string{type});
    }
    announced["tools"] = capabilities.tools;
    announced["ask"] = capabilities.ask;
    announced["structured_output"] = capabilities.structured_output;
    if (capabilities.device_tools) {
        // A network session's child (60b): its device may offer its own
        // tools. Said only there, so a stdio session's bytes are unchanged.
        announced["device_tools"] = true;
    }
    if (capabilities.client_tools) {
        // A session with tools (60c): its driver may declare its own tools,
        // on stdio with no server as over the network.
        announced["client_tools"] = true;
    }
    if (capabilities.device_tools || capabilities.client_tools) {
        // The lines both share, announced once.
        for (const LineSpec& line : machine_device_events()) {
            announced["events"].push_back(std::string{line.type});
        }
        for (const LineSpec& line : machine_device_inbound()) {
            announced["accepts"].push_back(std::string{line.type});
        }
    }
    announced["schema"] = std::string{kMachineSchemaVersion};
    object["capabilities"] = std::move(announced);
    if (next_turn.has_value()) {
        object["next_turn"] = *next_turn;
    }
    if (private_chat) {
        // `chat --private` (52d): nothing of this session is ever written.
        object["private"] = true;
    } else if (!chat_id.empty()) {
        // The chat this session writes (M28), so a driver never guesses it
        // from what `chats list` shows next: a private one writes none.
        object["chat_id"] = std::string{chat_id};
    }
    if (!suite.empty()) {
        // The suite the session runs under (M29), as the chat saves it --
        // never left for a driver to read off stderr's admission line.
        object["suite"] = std::string{suite};
    }
    if (orchestrating.has_value()) {
        // An execute session's: whether its root may play the symphonies on
        // its own (27t).
        object["orchestrating"] = *orchestrating;
    }
    write(object);
}

void JsonReporter::on_thinking() {
    write(event("thinking"));
}

void JsonReporter::on_thinking_budget_reached() {
    // The same event the turn's thinking opened with, now saying the
    // reasoning was ended at its budget (26i) -- an added field, as the
    // protocol grows.
    nlohmann::json object = event("thinking");
    object["budget_reached"] = true;
    write(object);
}

void JsonReporter::on_thinking_token(std::string_view chunk) {
    if (chunk.empty()) {
        return;
    }
    nlohmann::json object = event("thinking_delta");
    object["text"] = std::string{chunk};
    write(object);
}

void JsonReporter::on_side_call(const agentloop::SideCall& call) {
    if (call.done) {
        return;
    }
    nlohmann::json object = event("tool_status");
    object["text"] = call.role + " — " + call.detail;
    write(object);
}

void JsonReporter::on_recall(const std::vector<agentloop::RecalledChat>& chats, int decisions) {
    if (chats.empty() && decisions <= 0) {
        return;
    }
    nlohmann::json object = event("memory");
    object["chats"] = static_cast<int>(chats.size());
    object["decisions"] = decisions;
    if (!chats.empty()) {
        // Which chats (52a): what the model was handed, so a host can link
        // each to its saved session.
        nlohmann::json sessions = nlohmann::json::array();
        for (const agentloop::RecalledChat& chat : chats) {
            sessions.push_back({{"id", chat.id}, {"name", chat.name}, {"updated", chat.updated}});
        }
        object["sessions"] = std::move(sessions);
    }
    write(object);
}

void JsonReporter::on_sources(const std::vector<harness::ExcerptSource>& sources) {
    if (sources.empty()) {
        return;
    }
    nlohmann::json object = event("sources");
    object["sources"] = sources;
    write(object);
}

void JsonReporter::on_todo(const harness::TodoList& todo) {
    nlohmann::json object = event("todo");
    object["items"] = harness::todo_to_json(todo);
    write(object);
}

void JsonReporter::on_notice(std::string_view text) {
    if (text.empty()) {
        return;
    }
    nlohmann::json object = event("notice");
    object["text"] = std::string{text};
    write(object);
}

void JsonReporter::on_queued(const harness::StatusEvent& status) {
    nlohmann::json object = event("queued");
    object["backend"] = status.name;
    object["position"] = status.position.value_or(0);
    object["reason"] = status.detail.empty() ? std::string{"busy"} : status.detail;
    write(object);
}

void JsonReporter::on_tool_status(std::string_view detail) {
    if (detail.empty()) {
        return;
    }
    nlohmann::json object = event("tool_status");
    object["text"] = std::string{detail};
    write(object);
}

void JsonReporter::on_tool_call(const agent::ToolCallReport& report) {
    nlohmann::json object = event("tool_call");
    object["id"] = std::string{report.id};
    object["name"] = std::string{report.name};
    object["state"] = std::string{agent::to_string(report.state)};
    if (!report.target.empty()) {
        object["target"] = std::string{report.target};
    }
    if (!report.device.empty()) {
        // Where the call ran (60b): a connected device's tool.
        object["device"] = std::string{report.device};
    }
    write(object);
}

void JsonReporter::emit_device_line(nlohmann::json line) {
    // A line addressed to one device (60b): `tool_request` or `tool_cancel`,
    // built by the session's devices, written as every event is.
    write(std::move(line));
}

void JsonReporter::on_clear_status() {
    // Erasing a transient indicator is a *terminal* concern -- there is nothing
    // to erase in a stream of records. Emitting an event for it would put a
    // rendering detail into the protocol, which is exactly the kind of leak
    // that makes a second vocabulary grow out of the first.
}

void JsonReporter::on_answer_start() {
    write(event("answer_start"));
}

void JsonReporter::on_answer_token(std::string_view chunk) {
    if (chunk.empty()) {
        return;
    }
    wrote_answer_ = true;
    if (turn_.has_value()) {
        turn_text_ += chunk;
    }
    nlohmann::json object = event("answer_delta");
    object["text"] = std::string{chunk};
    write(object);
}

void JsonReporter::on_answer_end() {
    write(event("answer_end"));
}

void JsonReporter::emit_result(const harness::ChatResponse& response,
                               const agentloop::StructuredResult* structured,
                               const agentloop::TurnTools* tools) {
    nlohmann::json object = event("result");
    object.update(result_fields(response, structured, tools));
    write(object);
}

nlohmann::json turn_tools_json(const agentloop::TurnTools& tools) {
    nlohmann::json object = nlohmann::json::object();
    object["ran"] = tools.ran;
    object["failed"] = tools.failed;
    object["files_changed"] = tools.files_changed;
    object["commands"] = tools.commands;
    return object;
}

nlohmann::json result_fields(const harness::ChatResponse& response,
                             const agentloop::StructuredResult* structured,
                             const agentloop::TurnTools* tools) {
    nlohmann::json object = nlohmann::json::object();
    // The whole answer, so a driver that dropped every delta still has it --
    // the same reason stream_chat returns the complete response as well as
    // streaming it. Reasoning is NOT here: `plain_text()` is the answer, and
    // thinking never reaches the message in the first place.
    object["text"] = response.message.content.plain_text();
    object["model"] = response.model;
    object["finish_reason"] = std::string{harness::to_string(response.finish_reason)};

    if (response.usage.reported()) {
        nlohmann::json usage;
        usage["input_tokens"] = response.usage.prompt_tokens;
        usage["output_tokens"] = response.usage.completion_tokens;
        object["usage"] = std::move(usage);
    }
    if (structured != nullptr) {
        // The verdict (59h), on a turn that carried a schema and no other:
        // the parsed answer when it parsed at all, conforming or not, and
        // `text` above is the raw final answer either way.
        if (structured->json.has_value()) {
            object["json"] = *structured->json;
        }
        object["conforms"] = structured->conforms;
        object["attempts"] = structured->attempts;
        object["errors"] = structured->errors;
    }
    if (tools != nullptr) {
        // What the turn's tools did (APG-34), on a turn of a session whose
        // tools can change something: a turn that ran none says so, so an
        // answer claiming edits can be told from one that made them.
        object["tools"] = turn_tools_json(*tools);
    }
    return object;
}

void JsonReporter::emit_question(const agentloop::QuestionRequest& request) {
    nlohmann::json object = event("question");
    nlohmann::json questions = nlohmann::json::array();
    for (const agentloop::Question& question : request.questions) {
        nlohmann::json entry;
        entry["header"] = question.header;
        entry["question"] = question.question;
        entry["multi_select"] = question.multi_select;

        nlohmann::json options = nlohmann::json::array();
        for (const agentloop::QuestionOption& option : question.options) {
            nlohmann::json rendered;
            rendered["label"] = option.label;
            rendered["description"] = option.description;
            options.push_back(std::move(rendered));
        }
        entry["options"] = std::move(options);
        questions.push_back(std::move(entry));
    }
    object["questions"] = std::move(questions);
    write(object);
}

void JsonReporter::emit_permission_question(const agent::GateRequest& request, bool personal) {
    const std::string tool{request.tool};
    const std::string target{request.target};
    nlohmann::json object = event("question");
    object["kind"] = "permission";
    object["tool"] = tool;
    object["target"] = target;
    if (request.outbound) {
        object["outbound"] = true;
    }
    if (!request.detail.empty()) {
        object["detail"] = std::string{request.detail};
    }
    if (!request.call_id.empty()) {
        // The call it asks about (56a), as its `tool_call` events name it.
        object["tool_call_id"] = std::string{request.call_id};
    }
    nlohmann::json entry;
    entry["header"] = "Permission";
    entry["question"] = request.outbound
                            ? "Allow " + tool + " to reach " + target + "?"
                            : "Allow " + tool + (target.empty() ? "" : " on " + target) + "?";
    entry["multi_select"] = false;
    entry["options"] = nlohmann::json::array(
        {{{"label", "yes"}, {"description", "Allow this once"}},
         {{"label", "no"}, {"description", "Deny"}},
         {{"label", "always"},
          {"description",
           personal ? (request.outbound ? "Allow, and remember this website for you on this "
                                          "server"
                                        : "Allow, and remember it for you on this server")
           : request.outbound ? "Allow, and add the website to tools.allowed_hosts"
                              : "Allow, and remember it in the config"}},
         {{"label", "session"},
          {"description", request.outbound ? "Allow this website for the rest of this session"
                                           : "Allow for the rest of this session"}}});
    object["questions"] = nlohmann::json::array({std::move(entry)});
    write(object);
}

void JsonReporter::emit_error(std::string_view message) {
    nlohmann::json object = event("error");
    object["message"] = std::string{message};
    write(object);
}

void JsonReporter::begin_job(std::string_view verb) {
    nlohmann::json object = event("job");
    object["verb"] = std::string{verb};
    object["protocol_version"] = kMachineProtocolVersion;
    object["schema"] = std::string{kMachineSchemaVersion};
    write(object);
}

void JsonReporter::emit_stage(std::size_t index, std::size_t count, std::string_view label,
                              std::string_view state, std::string_view pipeline_run_id,
                              std::string_view run_id, std::optional<double> cumulative_score) {
    nlohmann::json object = event("stage");
    object["index"] = index;
    object["count"] = count;
    object["label"] = std::string{label};
    object["state"] = std::string{state};
    if (!pipeline_run_id.empty()) {
        object["pipeline_run_id"] = std::string{pipeline_run_id};
    }
    if (!run_id.empty()) {
        object["run_id"] = std::string{run_id};
    }
    if (cumulative_score.has_value()) {
        object["cumulative_score"] = *cumulative_score;
    }
    write(object);
}

void JsonReporter::emit_bytes(std::int64_t done, std::int64_t total, std::string_view file,
                              std::size_t index, std::size_t count) {
    nlohmann::json object = event("bytes");
    object["done"] = done;
    if (total > 0) {
        object["total"] = total;
    }
    if (!file.empty()) {
        object["file"] = std::string{file};
        object["index"] = index;
        object["count"] = count;
    }
    write(object);
}

namespace {

void with_scene(nlohmann::json& object, std::size_t scene) {
    if (scene > 0) {
        object["scene"] = scene;
    }
}

}  // namespace

void JsonReporter::emit_ready(std::string_view device, std::string_view dtype,
                              std::string_view mode, std::size_t scene, std::string_view engine) {
    nlohmann::json object = event("ready");
    object["device"] = std::string{device};
    if (!dtype.empty()) {
        object["dtype"] = std::string{dtype};
    }
    if (!mode.empty()) {
        object["mode"] = std::string{mode};
    }
    if (!engine.empty()) {
        object["engine"] = std::string{engine};
    }
    with_scene(object, scene);
    write(object);
}

void JsonReporter::emit_step(int step, int steps, std::size_t scene) {
    nlohmann::json object = event("step");
    object["step"] = step;
    object["steps"] = steps;
    with_scene(object, scene);
    write(object);
}

void JsonReporter::emit_frames(int frames, int width, int height, std::size_t scene) {
    nlohmann::json object = event("frames");
    object["frames"] = frames;
    object["width"] = width;
    object["height"] = height;
    with_scene(object, scene);
    write(object);
}

void JsonReporter::emit_assembling(int frames, std::size_t scene) {
    nlohmann::json object = event("assembling");
    object["frames"] = frames;
    with_scene(object, scene);
    write(object);
}

void JsonReporter::emit_segment(int index, int of, double seconds, std::size_t scene) {
    nlohmann::json object = event("segment");
    object["index"] = index;
    object["of"] = of;
    object["seconds"] = seconds;
    with_scene(object, scene);
    write(object);
}

void JsonReporter::emit_scene(std::size_t scene, std::size_t scenes, std::string_view state) {
    nlohmann::json object = event("scene");
    object["scene"] = scene;
    object["scenes"] = scenes;
    object["state"] = std::string{state};
    write(object);
}

void JsonReporter::emit_iteration(int iteration, int iterations, double loss, double lr,
                                  double throughput, std::size_t stage) {
    nlohmann::json object = event("iteration");
    object["iteration"] = iteration;
    if (iterations > 0) {
        object["iterations"] = iterations;
    }
    object["loss"] = loss;
    object["lr"] = lr;
    object["throughput"] = throughput;
    if (stage > 0) {
        object["stage"] = stage;
    }
    write(object);
}

void JsonReporter::emit_pass(std::string_view state, std::string_view text) {
    nlohmann::json object = event("pass");
    object["state"] = std::string{state};
    object["text"] = std::string{text};
    write(object);
}

void JsonReporter::emit_document(const nlohmann::json& document) {
    nlohmann::json object = event("document");
    object["document"] = document;
    write(object);
}

void JsonReporter::emit_task_transition(const tasks::Task& task, std::size_t index,
                                        const std::optional<tasks::LockHolder>& holder) {
    std::vector<tasks::LockHolder> running;
    if (holder.has_value()) {
        running.push_back(*holder);
    }
    emit_task_transition(task, index, running);
}

void JsonReporter::emit_task_queued(std::string_view task_id, const std::optional<int>& ahead,
                                    std::string_view queued_at) {
    nlohmann::json object = event("task_queued");
    object["task_id"] = std::string{task_id};
    object["ahead"] = ahead.has_value() ? nlohmann::json(*ahead) : nlohmann::json();
    object["queued_at"] = std::string{queued_at};
    write(object);
}

void JsonReporter::emit_task_transition(const tasks::Task& task, std::size_t index,
                                        const std::vector<tasks::LockHolder>& holder) {
    if (index >= task.transitions.size()) {
        return;
    }
    const tasks::Transition& transition = task.transitions[index];
    const std::string& name = transition.event;
    // The turn a plan or round transition is about: the plan, or the newest
    // round of that number -- a round run again after a restart is the same
    // round, as the ledger keeps it.
    const auto turn = [&task, &transition](bool plan) -> nlohmann::json {
        for (auto round = task.rounds.rbegin(); round != task.rounds.rend(); ++round) {
            if ((round->kind == tasks::kPlanRound) == plan &&
                (plan || round->index == transition.round)) {
                return tasks::to_json(tasks::make_turn_view(*round));
            }
        }
        return nullptr;
    };
    nlohmann::json object;
    if (name == tasks::kStartedEvent || name == tasks::kResumedEvent) {
        object = event("task_started");
        object["resumed"] = name == tasks::kResumedEvent;
        nlohmann::json history = nlohmann::json::array();
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            history.push_back(tasks::transition_to_json(task.transitions[earlier]));
        }
        object["history"] = std::move(history);
        object["task"] = tasks::to_json(tasks::make_task_view(task, holder));
    } else if (name == tasks::kPlanStartedEvent || name == tasks::kPlanRecordedEvent) {
        object = event("task_plan");
        object["round"] = turn(true);
        if (name == tasks::kPlanRecordedEvent) {
            object["plan"] = task.plan;
        }
    } else if (name == tasks::kRoundStartedEvent || name == tasks::kRoundEndedEvent) {
        object = event("task_round");
        object["round"] = turn(false);
        if (name == tasks::kRoundEndedEvent) {
            nlohmann::json checks = nlohmann::json::array();
            for (const tasks::CheckView& check : tasks::make_check_views(task)) {
                checks.push_back(tasks::to_json(check));
            }
            object["checks"] = std::move(checks);
            object["rounds_used"] = tasks::rounds_used(task);
        }
    } else if (name == tasks::kFinishedEvent) {
        object = event("task_finished");
        object["status"] = transition.status;
        object["reason"] = task.reason;
        object["task"] = tasks::to_json(tasks::make_task_view(task, holder));
    } else {
        // `created` is written before any run, and reaches a driver as the
        // history `task_started` carries.
        return;
    }
    object["task_id"] = task.id;
    object["transition"] = tasks::transition_to_json(transition);
    write(object);
}

void JsonReporter::emit_task_grant(const tasks::Task& task, int round,
                                   const tasks::Permit& permit) {
    nlohmann::json object = event("task_grant");
    object["task_id"] = task.id;
    object["round"] = round;
    object["tool"] = permit.tool;
    object["target"] = permit.target;
    object["by"] = permit.by;
    write(object);
}

void JsonReporter::emit_task_attached(const tasks::Task& task, std::int64_t after, bool logged,
                                      std::int64_t last_seq,
                                      const std::optional<tasks::LockHolder>& holder) {
    std::vector<tasks::LockHolder> running;
    if (holder.has_value()) {
        running.push_back(*holder);
    }
    emit_task_attached(task, after, logged, last_seq, running);
}

void JsonReporter::emit_task_attached(const tasks::Task& task, std::int64_t after, bool logged,
                                      std::int64_t last_seq,
                                      const std::vector<tasks::LockHolder>& holder) {
    nlohmann::json object = event("task_attached");
    object["task_id"] = task.id;
    object["after"] = after;
    object["status"] = task.status;
    object["live"] = std::ranges::any_of(holder, [&task](const tasks::LockHolder& one) {
        return one.running && one.task_id == task.id && one.person == task.policy.started_by;
    });
    object["logged"] = logged;
    object["last_seq"] = last_seq;
    object["task"] = tasks::to_json(tasks::make_task_view(task, holder));
    if (!logged) {
        nlohmann::json history = nlohmann::json::array();
        for (const tasks::Transition& transition : task.transitions) {
            history.push_back(tasks::transition_to_json(transition));
        }
        object["history"] = std::move(history);
    }
    write(object);
}

void JsonReporter::emit_pipeline_attached(std::string_view pipeline_id, std::int64_t after,
                                          std::string_view status, bool live, bool logged,
                                          std::int64_t last_seq, const nlohmann::json& pipeline) {
    nlohmann::json object = event("pipeline_attached");
    object["pipeline_id"] = std::string{pipeline_id};
    object["after"] = after;
    object["status"] = std::string{status};
    object["live"] = live;
    object["logged"] = logged;
    object["last_seq"] = last_seq;
    object["pipeline"] = pipeline;
    write(object);
}

bool JsonReporter::wrote_answer() const noexcept {
    return wrote_answer_;
}

std::string_view to_string(OutputFormat format) noexcept {
    return format == OutputFormat::StreamJson ? "stream-json" : "text";
}

std::string_view to_string(InputFormat format) noexcept {
    return format == InputFormat::StreamJson ? "stream-json" : "text";
}

std::optional<InputFormat> input_format_from_string(std::string_view name) noexcept {
    if (name == "text" || name.empty()) {
        return InputFormat::Text;
    }
    if (name == "stream-json") {
        return InputFormat::StreamJson;
    }
    return std::nullopt;
}

std::vector<std::string_view> format_names() {
    return {to_string(OutputFormat::Text), to_string(OutputFormat::StreamJson)};
}

std::string_view to_string(JobFormat format) noexcept {
    switch (format) {
        case JobFormat::Json:
            return "json";
        case JobFormat::StreamJson:
            return "stream-json";
        case JobFormat::Text:
            break;
    }
    return "text";
}

std::optional<JobFormat> job_format_from_string(std::string_view name) noexcept {
    if (name == "text" || name.empty()) {
        return JobFormat::Text;
    }
    if (name == "json") {
        return JobFormat::Json;
    }
    if (name == "stream-json") {
        return JobFormat::StreamJson;
    }
    return std::nullopt;
}

std::vector<std::string_view> job_format_names(bool document) {
    if (!document) {
        return {to_string(JobFormat::Text), to_string(JobFormat::StreamJson)};
    }
    return {to_string(JobFormat::Text), to_string(JobFormat::Json),
            to_string(JobFormat::StreamJson)};
}

std::string_view to_string(ReadFormat format) noexcept {
    return format == ReadFormat::Json ? "json" : "text";
}

std::optional<ReadFormat> read_format_from_string(std::string_view name) noexcept {
    if (name == "text" || name.empty()) {
        return ReadFormat::Text;
    }
    if (name == "json") {
        return ReadFormat::Json;
    }
    return std::nullopt;
}

std::vector<std::string_view> read_format_names() {
    return {to_string(ReadFormat::Text), to_string(ReadFormat::Json)};
}

void write_document(std::ostream& out, const nlohmann::json& document) {
    out << document_text(document) << "\n";
    out.flush();
}

std::string document_text(const nlohmann::json& document) {
    return document.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::optional<OutputFormat> output_format_from_string(std::string_view name) noexcept {
    if (name == "text" || name.empty()) {
        return OutputFormat::Text;
    }
    if (name == "stream-json") {
        return OutputFormat::StreamJson;
    }
    return std::nullopt;
}

DriverMessage parse_driver_line(std::string_view line) {
    DriverMessage message;

    // Non-throwing, and an unrecognised line is Unknown rather than an error:
    // a driver sending something this build does not know must not kill the
    // session. It is the same tolerance this protocol demands of drivers,
    // applied in the other direction.
    const nlohmann::json root = nlohmann::json::parse(line, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return message;
    }

    const std::string type = root.value("type", std::string{});
    if (type == "user") {
        message.kind = DriverMessage::Kind::User;
    } else if (type == "answer") {
        message.kind = DriverMessage::Kind::Answer;
    } else if (type == "cancel") {
        message.kind = DriverMessage::Kind::Cancel;
        return message;
    } else if (type == "tools" || type == "tool_result" || type == "tool_progress" ||
               type == "tool_request" || type == "tool_cancel") {
        // Device tools (60b): read whole by the one who takes them -- the
        // session's devices, or a device's host.
        message.kind = type == "tools"           ? DriverMessage::Kind::Tools
                       : type == "tool_result"   ? DriverMessage::Kind::ToolResult
                       : type == "tool_progress" ? DriverMessage::Kind::ToolProgress
                       : type == "tool_request"  ? DriverMessage::Kind::ToolRequest
                                                 : DriverMessage::Kind::ToolCancel;
        return message;
    } else if (type == "hello") {
        // A driver introducing itself (28d): recorded, never acted on in this
        // cut -- and a malformed field is just absent.
        message.kind = DriverMessage::Kind::Hello;
        if (const auto client = root.find("client"); client != root.end() && client->is_object()) {
            const auto text_of = [&client](const char* key) {
                const auto found = client->find(key);
                return found != client->end() && found->is_string() ? found->get<std::string>()
                                                                    : std::string{};
            };
            message.client_name = text_of("name");
            message.client_version = text_of("version");
        }
        if (const auto wants = root.find("wants"); wants != root.end()) {
            message.wants = wants->dump();
        }
        return message;
    } else if (type == "detach") {
        // An attachment's name, as `/detach` takes it (52d).
        message.kind = DriverMessage::Kind::Detach;
        message.text = root.value("path", std::string{});
        return message;
    } else if (type == "set") {
        // The run settings, applied in the slash commands' order (52d); a
        // key that is none, or a value that is no text, is refused by name.
        message.kind = DriverMessage::Kind::Set;
        for (const std::string_view key : settable_keys()) {
            const auto found = root.find(std::string{key});
            if (found == root.end()) {
                continue;
            }
            if (found->is_string()) {
                message.settings.emplace_back(key, found->get<std::string>());
            } else if (found->is_number()) {
                message.settings.emplace_back(key, found->dump());
            } else {
                message.refused.emplace_back(key);
            }
        }
        const std::vector<std::string_view> settable = settable_keys();
        for (const auto& [key, value] : root.items()) {
            if (key != "type" &&
                std::ranges::find(settable, std::string_view{key}) == settable.end()) {
                message.refused.push_back(key);
            }
        }
        return message;
    } else if (type == "compact") {
        message.kind = DriverMessage::Kind::Compact;
        return message;
    } else if (type == "attach") {
        // A file, folder or glob to attach, as `/attach` takes one (26d),
        // and its method, as `/attach`'s `--graph` (27p).
        message.kind = DriverMessage::Kind::Attach;
        message.text = root.value("path", std::string{});
        if (const auto graph = root.find("graph"); graph != root.end() && !graph->is_null()) {
            message.graph = graph->is_string() ? graph->get<std::string>() : graph->dump();
        }
        // Whether a folder's images are read too (APG-29).
        if (const auto images = root.find("images"); images != root.end() && !images->is_null()) {
            message.images = images->dump();
        }
        return message;
    } else {
        return message;
    }

    message.text = root.value("text", std::string{});
    if (const auto schema = root.find("schema"); schema != root.end() && !schema->is_null()) {
        // Read again, ordered (59h): the parsed line sorts an object's keys,
        // and a grammar writes the answer in the order its schema lists them
        // (26f). The line parsed above, so this one does too.
        const nlohmann::ordered_json ordered = nlohmann::ordered_json::parse(line, nullptr, false);
        message.schema =
            ordered.at("schema").dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    }
    return message;
}

std::vector<std::string_view> settable_keys() {
    return {"model", "system", "think", "effort", "temperature", "permission_mode"};
}

std::string describe_hello(const DriverMessage& hello) {
    std::string out = "hello from " + (hello.client_name.empty() ? std::string{"an unnamed client"}
                                                                 : bounded(hello.client_name));
    if (!hello.client_version.empty()) {
        out += " " + bounded(hello.client_version);
    }
    if (!hello.wants.empty()) {
        out += ", wants " + bounded(hello.wants);
    }
    return out;
}

agentloop::AskFn make_driver_ask_fn(JsonReporter& reporter, DriverInput& input) {
    return [&reporter, &input](const agentloop::QuestionRequest& request) {
        reporter.emit_question(request);

        agentloop::Answers answers;
        while (answers.values.size() < request.questions.size()) {
            bool cancelled = false;
            const std::optional<DriverLine> line = input.next_line_in_turn(cancelled);
            if (cancelled) {
                // The driver cancelled the turn while it was asked (28f): it
                // fails as a closed stdin fails it, the half-turn rolled
                // back, and the session goes on.
                throw harness::CancelledError();
            }
            if (!line.has_value()) {
                break;
            }
            const DriverMessage message = parse_driver_line(line->text);
            if (message.kind == DriverMessage::Kind::Answer) {
                answers.values.push_back(message.text);
            }
            // Anything else is dropped while a question is outstanding: a
            // driver may not interleave a new user turn into a pending
            // question, and an unknown type is never fatal.
        }

        if (answers.values.size() < request.questions.size()) {
            // The driver hung up mid-question. Throwing is what the seam asks
            // for -- the loop rolls the half-turn out of history, so nothing
            // dangling is persisted. Fabricating an answer would be worse than
            // failing, which is the whole reason the AskFn may throw at all.
            throw std::runtime_error("the driver closed stdin with a question unanswered");
        }
        return answers;
    };
}

}  // namespace apogee::commands
