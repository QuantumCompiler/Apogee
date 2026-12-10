#include "training/session_export.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

namespace apogee::training {
namespace {

using Json = nlohmann::ordered_json;

constexpr std::array<std::string_view, 3> kShapeNames{"steps", "pairs", "both"};

std::string dump(const Json& line) {
    return line.dump(-1, ' ', false, Json::error_handler_t::replace);
}

bool blank(std::string_view text) {
    return std::ranges::all_of(text, [](unsigned char c) { return std::isspace(c) != 0; });
}

/// What a step is, for the dataset (61a).
enum class StepKind : std::uint8_t {
    /// Its message is a completion: a step record.
    Completion,
    /// The person said `no` to its call: half of a pair, never a completion.
    Refused,
    /// Context only: its call was `denied` or `unasked`, returned an error,
    /// or was never recorded.
    Context,
    /// Nothing to learn from: an empty message with no call.
    Empty,
};

struct Classified {
    StepKind kind = StepKind::Context;
    /// The left-out reason for a context step.
    std::string why;
};

/// The definitions recorded for a session, parsed once.
struct Definitions {
    std::map<std::string, nlohmann::json> by_hash;

    /// Each definition scrubbed through `clean` first: a description may
    /// name a root folder (`fs_root`) the scrub writes `~`.
    template <typename Clean>
    Definitions(const SessionRecordView& record, Clean&& clean) {
        for (const auto& [hash, text] : record.definitions) {
            nlohmann::json parsed = nlohmann::json::parse(clean(text), nullptr, false);
            if (!parsed.is_discarded() && parsed.is_object()) {
                by_hash.emplace(hash, std::move(parsed));
            }
        }
    }

    /// The definition offered at `step` under `name`, or null.
    [[nodiscard]] const nlohmann::json* named(const RecordedStepView& step,
                                              std::string_view name) const {
        for (const std::string& hash : step.offered) {
            const auto it = by_hash.find(hash);
            if (it != by_hash.end() && it->second.value("name", std::string{}) == name) {
                return &it->second;
            }
        }
        return nullptr;
    }

    /// The tools offered at `step`, as a chat template reads them: the IR
    /// projection -- name, description, parameters.
    [[nodiscard]] Json tools(const RecordedStepView& step) const {
        Json out = Json::array();
        for (const std::string& hash : step.offered) {
            const auto it = by_hash.find(hash);
            if (it == by_hash.end()) {
                continue;
            }
            const nlohmann::json& definition = it->second;
            Json function{{"name", definition.value("name", std::string{})},
                          {"description", definition.value("description", std::string{})}};
            if (const auto schema = definition.find("input_schema"); schema != definition.end()) {
                function["parameters"] = Json::parse(schema->dump());
            }
            out.push_back(Json{{"type", "function"}, {"function", std::move(function)}});
        }
        return out;
    }
};

Classified classify(const harness::ChatMessage& message, const RecordedStepView* step) {
    if (step == nullptr) {
        return Classified{StepKind::Context, "unrecorded"};
    }
    if (message.tool_calls.empty()) {
        return blank(message.content.plain_text()) ? Classified{StepKind::Empty, {}}
                                                   : Classified{StepKind::Completion, {}};
    }
    std::string why;
    for (const harness::ToolCall& call : message.tool_calls) {
        const auto it = step->calls.find(call.id);
        if (it == step->calls.end()) {
            why = why.empty() ? "unrecorded" : why;
            continue;
        }
        if (it->second.permission == "no") {
            return Classified{StepKind::Refused, "refused"};
        }
        if (why.empty() &&
            (it->second.permission == "denied" || it->second.permission == "unasked")) {
            why = it->second.permission;
        } else if (why.empty() && it->second.error) {
            why = "error";
        }
    }
    return why.empty() ? Classified{StepKind::Completion, {}} : Classified{StepKind::Context, why};
}

/// The path a call's arguments name, when they name one.
std::string named_path(const nlohmann::json& arguments) {
    if (!arguments.is_object()) {
        return {};
    }
    for (const char* key : {"path", "file_path", "file", "filename"}) {
        if (const auto it = arguments.find(key); it != arguments.end() && it->is_string()) {
            return it->get<std::string>();
        }
    }
    return {};
}

/// One session, scrubbed and in the chat shape, built once.
class Conversation {
public:
    Conversation(const SessionView& view, const FindSecrets& finder, ScrubPaths paths,
                 ScrubCounts& counts)
        : view_{view}, finder_{finder}, paths_{std::move(paths)}, counts_{counts} {
        paths_.cwd = view.cwd;
        if (view.record != nullptr) {
            definitions_.emplace(*view.record,
                                 [this](std::string_view text) { return clean(text); });
            // A step is read only where the transcript still holds its
            // message: an assistant message making every call it records.
            // One that no longer matches is unrecorded, never another's.
            for (const RecordedStepView& step : view.record->steps) {
                if (matches(step)) {
                    steps_.emplace(step.message, &step);
                }
            }
        }
        convert();
    }

    [[nodiscard]] const std::vector<harness::ChatMessage>& messages() const {
        return *view_.messages;
    }

    [[nodiscard]] bool matches(const RecordedStepView& step) const {
        if (step.message >= messages().size() ||
            messages()[step.message].role != harness::Role::Assistant) {
            return false;
        }
        const std::vector<harness::ToolCall>& made = messages()[step.message].tool_calls;
        return std::ranges::all_of(step.calls, [&made](const auto& recorded) {
            return std::ranges::any_of(made, [&recorded](const harness::ToolCall& call) {
                return call.id == recorded.first;
            });
        });
    }

    [[nodiscard]] const RecordedStepView* step(std::size_t index) const {
        const auto it = steps_.find(index);
        return it == steps_.end() ? nullptr : it->second;
    }

    /// The system prompt (if set) and messages `[0, end)`, as converted.
    [[nodiscard]] Json through(std::size_t end) const {
        Json out = Json::array();
        if (!system_.is_null()) {
            out.push_back(system_);
        }
        for (std::size_t index = 0; index < end && index < converted_.size(); ++index) {
            out.push_back(converted_[index]);
        }
        return out;
    }

    [[nodiscard]] const Json& at(std::size_t index) const {
        return converted_.at(index);
    }

    [[nodiscard]] Json tools(const RecordedStepView& step) const {
        return definitions_.has_value() ? definitions_->tools(step) : Json::array();
    }

    /// Where each call of the step's message ran (60b), each word once.
    [[nodiscard]] Json runs(const RecordedStepView& step,
                            const harness::ChatMessage& message) const {
        Json out = Json::array();
        for (const harness::ToolCall& call : message.tool_calls) {
            const nlohmann::json* definition =
                definitions_.has_value() ? definitions_->named(step, call.name) : nullptr;
            const std::string runs = definition != nullptr
                                         ? definition->value("runs", std::string{"harness"})
                                         : std::string{"harness"};
            if (std::ranges::find(out, Json(runs)) == out.end()) {
                out.push_back(runs);
            }
        }
        return out;
    }

    /// The turn a message belongs to: the user messages through it.
    [[nodiscard]] int turn_of(std::size_t index) const {
        int turn = 0;
        for (std::size_t i = 0; i <= index && i < messages().size(); ++i) {
            turn += messages()[i].role == harness::Role::User ? 1 : 0;
        }
        return turn;
    }

    /// Its place among the turn's assistant messages, from 1.
    [[nodiscard]] int step_of(std::size_t index) const {
        int step = 0;
        for (std::size_t i = index + 1; i-- > 0;) {
            if (messages()[i].role == harness::Role::User) {
                break;
            }
            step += messages()[i].role == harness::Role::Assistant ? 1 : 0;
        }
        return step;
    }

    /// The first assistant message after the person's turn that follows
    /// `index`, when there is one.
    [[nodiscard]] std::optional<std::size_t> after_correction(std::size_t index) const {
        std::size_t at = index + 1;
        while (at < messages().size() && messages()[at].role != harness::Role::User) {
            ++at;
        }
        for (++at; at < messages().size(); ++at) {
            if (messages()[at].role == harness::Role::User) {
                return std::nullopt;
            }
            if (messages()[at].role == harness::Role::Assistant) {
                return at;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] std::string clean(std::string_view text) {
        Scrubbed result = scrub(text, finder_, paths_);
        counts_.add(result.counts);
        return std::move(result.text);
    }

private:
    void convert() {
        if (!view_.system_prompt.empty()) {
            const bool carried = !messages().empty() &&
                                 messages().front().role == harness::Role::System &&
                                 messages().front().content.plain_text() == view_.system_prompt;
            if (!carried) {
                system_ = Json{{"role", "system"}, {"content", clean(view_.system_prompt)}};
            }
        }
        // Each call's tool and arguments, for its result's withholding.
        std::map<std::string, std::pair<std::string, nlohmann::json>> calls;
        std::map<std::string, const RecordedStepView*> call_steps;
        for (std::size_t index = 0; index < messages().size(); ++index) {
            const harness::ChatMessage& message = messages()[index];
            switch (message.role) {
                case harness::Role::System:
                    converted_.push_back(
                        Json{{"role", "system"}, {"content", clean(message.content.plain_text())}});
                    break;
                case harness::Role::User:
                    converted_.push_back(
                        Json{{"role", "user"}, {"content", clean(message.content.plain_text())}});
                    break;
                case harness::Role::Assistant: {
                    Json line{{"role", "assistant"},
                              {"content", clean(message.content.plain_text())}};
                    if (!message.tool_calls.empty()) {
                        Json list = Json::array();
                        for (const harness::ToolCall& call : message.tool_calls) {
                            const std::string arguments = clean(call.arguments);
                            const nlohmann::json parsed =
                                nlohmann::json::parse(call.arguments, nullptr, false);
                            calls[call.id] = {call.name,
                                              parsed.is_discarded() ? nlohmann::json{} : parsed};
                            call_steps[call.id] = step(index);
                            const Json scrubbed = Json::parse(arguments, nullptr, false);
                            list.push_back(
                                Json{{"id", call.id},
                                     {"type", "function"},
                                     {"function",
                                      {{"name", call.name},
                                       {"arguments",
                                        scrubbed.is_discarded() ? Json(arguments) : scrubbed}}}});
                        }
                        line["tool_calls"] = std::move(list);
                    }
                    converted_.push_back(std::move(line));
                    break;
                }
                case harness::Role::Tool: {
                    std::string content;
                    const auto call = calls.find(message.tool_call_id);
                    const std::string path =
                        call == calls.end() ? std::string{} : named_path(call->second.second);
                    if (!path.empty() && credential_file(path) &&
                        is_read(call->second.first, call_steps[message.tool_call_id])) {
                        content = withheld_mark(clean(path));
                        ++counts_.withheld;
                    } else {
                        content = clean(message.content.plain_text());
                    }
                    converted_.push_back(Json{{"role", "tool"},
                                              {"tool_call_id", message.tool_call_id},
                                              {"content", std::move(content)}});
                    break;
                }
            }
        }
    }

    /// Whether `name` reads: its recorded class says `read`, or, unrecorded,
    /// its name says so.
    [[nodiscard]] bool is_read(const std::string& name, const RecordedStepView* at) const {
        if (at != nullptr && definitions_.has_value()) {
            if (const nlohmann::json* definition = definitions_->named(*at, name);
                definition != nullptr) {
                return definition->value("permission", std::string{}) == "read";
            }
        }
        return name.find("read") != std::string::npos;
    }

    const SessionView& view_;
    const FindSecrets& finder_;
    ScrubPaths paths_;
    ScrubCounts& counts_;
    std::optional<Definitions> definitions_;
    std::map<std::size_t, const RecordedStepView*> steps_;
    Json system_;
    std::vector<Json> converted_;
};

bool in_filter(const SessionView& view, const ExportSelection& selection) {
    if (selection.all) {
        return true;
    }
    const SessionFilter& filter = selection.filter;
    if (!filter.backend.empty() && view.backend != filter.backend) {
        return false;
    }
    const std::string date = view.started_at.substr(0, 10);
    if (!filter.since.empty() && date < filter.since) {
        return false;
    }
    if (!filter.until.empty() && date > filter.until) {
        return false;
    }
    return selection.task.empty() || view.task == selection.task;
}

/// The views a selection names, or the refusal.
std::vector<const SessionView*> select(const std::vector<SessionView>& views,
                                       const ExportSelection& selection, ExportResult& result) {
    std::vector<const SessionView*> chosen;
    if (selection.chats.empty() && !selection.filtered() && !selection.all) {
        result.error =
            "name what to export: chats with --chat, a collection with --backend, --since, "
            "--until or --task, or every chat with --all";
        return chosen;
    }
    if (!selection.chats.empty() && (selection.filtered() || selection.all)) {
        result.error = "name chats with --chat, or a collection -- not both";
        return chosen;
    }
    if (!selection.chats.empty()) {
        for (const std::string& name : selection.chats) {
            std::vector<const SessionView*> matches;
            for (const SessionView& view : views) {
                if (view.chat_id == name) {
                    matches = {&view};
                    break;
                }
                if (!name.empty() && view.name == name) {
                    matches.push_back(&view);
                }
            }
            if (matches.empty()) {
                result.error = "no chat named '" + name + "'";
                return {};
            }
            if (matches.size() > 1) {
                result.error = "'" + name + "' names " + std::to_string(matches.size()) +
                               " chats -- name one by its id";
                return {};
            }
            if (matches.front()->private_chat) {
                result.error =
                    "'" + name + "' is a /private chat, and a private chat is never exported";
                return {};
            }
            if (std::ranges::find(chosen, matches.front()) == chosen.end()) {
                chosen.push_back(matches.front());
            }
        }
        return chosen;
    }
    for (const SessionView& view : views) {
        if (view.messages == nullptr || !in_filter(view, selection)) {
            continue;
        }
        if (view.private_chat) {
            ++result.left_out["private"];
            continue;
        }
        chosen.push_back(&view);
    }
    return chosen;
}

/// A session with no record: its plain exchanges, scrubbed.
void plain_exchanges(Conversation& conversation, ExportResult& result, bool steps) {
    std::optional<std::size_t> pending;
    const auto& messages = conversation.messages();
    for (std::size_t index = 0; index < messages.size(); ++index) {
        const harness::ChatMessage& message = messages[index];
        if (message.role == harness::Role::User) {
            pending = index;
            continue;
        }
        if (message.role != harness::Role::Assistant || !pending.has_value() ||
            blank(message.content.plain_text())) {
            continue;
        }
        // The text as converted: scrubbed once, counted once.
        const std::string question = conversation.at(*pending).value("content", std::string{});
        if (!blank(question) && steps) {
            const std::string line =
                chat_line(question, conversation.at(index).value("content", std::string{}));
            if (line.size() > kMostExportLineBytes) {
                ++result.left_out["too_long"];
            } else {
                result.steps.push_back(line);
                result.pair_with.emplace_back();
                ++result.plain;
            }
        }
        pending.reset();
    }
}

}  // namespace

std::optional<ExportShape> export_shape_from_string(std::string_view word) noexcept {
    for (std::size_t i = 0; i < kShapeNames.size(); ++i) {
        if (kShapeNames[i] == word) {
            return static_cast<ExportShape>(i);
        }
    }
    return std::nullopt;
}

std::span<const std::string_view> export_shape_names() noexcept {
    return kShapeNames;
}

ExportResult export_sessions(const std::vector<SessionView>& views,
                             const ExportSelection& selection, ExportShape shape,
                             const FindSecrets& finder, const ScrubPaths& paths) {
    ExportResult result;
    if (const std::string error = validate_session_filter(selection.filter); !error.empty()) {
        result.error = error;
        return result;
    }
    const std::vector<const SessionView*> chosen = select(views, selection, result);
    if (!result.error.empty()) {
        return result;
    }
    const bool want_steps = shape != ExportShape::Pairs;
    const bool want_pairs = shape != ExportShape::Steps;
    for (const SessionView* view : chosen) {
        if (view->messages == nullptr) {
            continue;
        }
        result.chats.push_back(view->chat_id);
        Conversation conversation{*view, finder, paths, result.scrub};
        if (view->record == nullptr || view->record->steps.empty()) {
            plain_exchanges(conversation, result, want_steps);
            continue;
        }
        const auto& messages = conversation.messages();
        // Each message's kind first, so a pair can ask its chosen step's.
        std::map<std::size_t, Classified> kinds;
        for (std::size_t index = 0; index < messages.size(); ++index) {
            if (messages[index].role == harness::Role::Assistant) {
                kinds.emplace(index, classify(messages[index], conversation.step(index)));
            }
        }
        std::map<std::size_t, std::size_t> line_of;  // message -> index in result.steps
        std::vector<std::pair<std::size_t, std::size_t>> candidates;  // line -> chosen message
        for (const auto& [index, kind] : kinds) {
            const RecordedStepView* step = conversation.step(index);
            const Json apogee{{"chat", view->chat_id},
                              {"turn", conversation.turn_of(index)},
                              {"step", conversation.step_of(index)},
                              {"permission_mode", step != nullptr ? step->permission_mode : ""},
                              {"ask_offered", step != nullptr && step->ask_offered},
                              {"runs", step != nullptr ? conversation.runs(*step, messages[index])
                                                       : Json::array()}};
            switch (kind.kind) {
                case StepKind::Empty:
                    break;
                case StepKind::Context:
                    ++result.left_out[kind.why];
                    break;
                case StepKind::Completion: {
                    if (!want_steps) {
                        break;
                    }
                    const std::string line =
                        dump(Json{{"messages", conversation.through(index + 1)},
                                  {"tools", conversation.tools(*step)},
                                  {"apogee", apogee}});
                    if (line.size() > kMostExportLineBytes) {
                        ++result.left_out["too_long"];
                        break;
                    }
                    line_of[index] = result.steps.size();
                    result.steps.push_back(line);
                    result.pair_with.emplace_back();
                    if (const std::optional<std::size_t> next =
                            conversation.after_correction(index);
                        next.has_value()) {
                        candidates.emplace_back(result.steps.size() - 1, *next);
                    }
                    break;
                }
                case StepKind::Refused: {
                    ++result.left_out["refused"];
                    if (!want_pairs) {
                        break;
                    }
                    const std::optional<std::size_t> next = conversation.after_correction(index);
                    // The chosen side: the next step after the person's
                    // turn, unless it was itself refused (or says nothing).
                    if (!next.has_value() || kinds.at(*next).kind == StepKind::Refused ||
                        kinds.at(*next).kind == StepKind::Empty) {
                        ++result.left_out["unpaired"];
                        break;
                    }
                    Json from = apogee;
                    from["source"] = "no";
                    from["rejected_message"] = index;
                    from["chosen_message"] = *next;
                    const std::string line =
                        dump(Json{{"prompt", conversation.through(index)},
                                  {"chosen", Json::array({conversation.at(*next)})},
                                  {"rejected", Json::array({conversation.at(index)})},
                                  {"tools", conversation.tools(*step)},
                                  {"apogee", std::move(from)}});
                    if (line.size() > kMostExportLineBytes) {
                        ++result.left_out["too_long"];
                        break;
                    }
                    result.pairs.push_back(line);
                    break;
                }
            }
        }
        for (const auto& [line, message] : candidates) {
            if (const auto it = line_of.find(message); it != line_of.end()) {
                result.pair_with[line] = it->second;
            }
        }
    }
    return result;
}

std::string pair_from_steps(std::string_view step, std::string_view chosen) {
    const nlohmann::ordered_json rejected_line = Json::parse(step, nullptr, false);
    const nlohmann::ordered_json chosen_line = Json::parse(chosen, nullptr, false);
    const auto messages_of = [](const Json& line) -> const Json* {
        if (!line.is_object()) {
            return nullptr;
        }
        const auto it = line.find("messages");
        return it != line.end() && it->is_array() && !it->empty() ? &*it : nullptr;
    };
    const Json* rejected = messages_of(rejected_line);
    const Json* better = messages_of(chosen_line);
    if (rejected == nullptr || better == nullptr) {
        return {};
    }
    Json prompt = *rejected;
    prompt.erase(prompt.size() - 1);
    Json from = rejected_line.value("apogee", Json::object());
    from["source"] = "review";
    return dump(Json{{"prompt", std::move(prompt)},
                     {"chosen", Json::array({better->back()})},
                     {"rejected", Json::array({rejected->back()})},
                     {"tools", rejected_line.value("tools", Json::array())},
                     {"apogee", std::move(from)}});
}

}  // namespace apogee::training
