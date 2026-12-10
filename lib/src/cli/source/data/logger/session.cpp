#include "logger/session.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

#include "contracts/collection_name.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "contracts/paths.h"

namespace apogee::logger {
namespace {

std::string timestamp_now() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t as_time = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &as_time);
#else
    gmtime_r(&as_time, &utc);
#endif
    std::ostringstream out;
    out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    return out.str();
}

/// Reads a string field, recording a warning rather than throwing when it is
/// the wrong shape.
std::string string_field(const nlohmann::json& object, std::string_view key,
                         std::vector<ResumeWarning>& warnings) {
    const auto it = object.find(key);
    if (it == object.end() || it->is_null()) {
        return {};
    }
    if (!it->is_string()) {
        warnings.push_back(ResumeWarning{
            WarningKind::FieldDropped, std::string{key},
            "field '" + std::string{key} + "' had an unexpected shape and was ignored"});
        return {};
    }
    return it->get<std::string>();
}

/// Whether `id`, read from the file at `read`, names that very file
/// (CLI-M57): it passes `chat_id_error`, and `session_path(id)` is the same
/// file -- compared as files, never as spellings, so a case-insensitive
/// filesystem's other spelling of the stem is still the chat's own.
[[nodiscard]] bool names_its_file(const std::string& id, const std::filesystem::path& read) {
    if (!chat_id_error(id).empty()) {
        return false;
    }
    // The folder it was read from (63b: a person's own), joined to its id.
    const std::filesystem::path own = read.parent_path() / (id + ".json");
    if (own == read) {
        return true;  // the same path, as every file Apogee wrote is read
    }
    // The error_code form: a missing file is no match, never a throw.
    std::error_code ec;
    return std::filesystem::equivalent(own, read, ec) && !ec;
}

/// The most of a call's arguments its summary repeats.
constexpr std::size_t kToolSummaryBytes = 120;

[[nodiscard]] std::string trimmed(std::string_view text) {
    std::size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
        ++begin;
    }
    std::size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }
    return std::string{text.substr(begin, end - begin)};
}

/// How many bytes base64 `data` decodes to.
[[nodiscard]] std::uint64_t decoded_bytes(std::string_view data) {
    std::uint64_t padding = 0;
    for (std::size_t at = data.size(); at > 0 && padding < 2 && data[at - 1] == '='; --at) {
        ++padding;
    }
    const std::uint64_t whole = (data.size() / 4) * 3;
    return whole > padding ? whole - padding : 0;
}

/// A medium a message carries itself -- a served client's image, a file
/// written before attachments were the chat's (26d) -- named by its media
/// type, or its URL, and sized; never its bytes.
[[nodiscard]] std::optional<SavedAttachment> carried(const harness::ContentPart& part) {
    if (part.kind == harness::ContentPart::Kind::InputAudio) {
        return SavedAttachment{.name = "audio/" + (part.audio_format.empty() ? std::string{"audio"}
                                                                             : part.audio_format),
                               .files = 1,
                               .bytes = decoded_bytes(part.audio_data)};
    }
    if (part.kind != harness::ContentPart::Kind::ImageUrl) {
        return std::nullopt;
    }
    const std::string_view url = part.image_url;
    if (!url.starts_with("data:")) {
        return SavedAttachment{.name = std::string{url}, .files = 1, .bytes = {}};
    }
    const std::size_t comma = url.find(',');
    const std::string_view head = url.substr(0, comma);  // data:image/png;base64
    const std::string_view payload =
        comma == std::string_view::npos ? std::string_view{} : url.substr(comma + 1);
    std::string_view type = head.substr(std::string_view{"data:"}.size());
    if (const std::size_t semicolon = type.find(';'); semicolon != std::string_view::npos) {
        type = type.substr(0, semicolon);
    }
    if (type.empty()) {
        type = "image";
    }
    return SavedAttachment{.name = std::string{type},
                           .files = 1,
                           .bytes = head.ends_with(";base64")
                                        ? decoded_bytes(payload)
                                        : static_cast<std::uint64_t>(payload.size())};
}

/// An attachment of the chat's, named: never its text or its paths.
[[nodiscard]] SavedAttachment named(const Attachment& attachment) {
    std::uint64_t bytes = 0;
    for (const AttachedFile& file : attachment.files) {
        bytes += file.bytes;
    }
    return SavedAttachment{
        .name = attachment.name, .files = attachment.files.size(), .bytes = bytes};
}

/// An entry as grouped, before it is numbered.
struct Grouped {
    SavedTurn turn{};
    /// The index of the message that opened it.
    std::size_t first = 0;
    /// Opened by a user message: one of the turns the session counts.
    bool opened_by_user = false;
    /// Each listed tool's call id, beside `turn.tools`.
    std::vector<std::string> call_ids{};
};

/// `messages` as entries: each user message opens one, and so does a
/// compaction's summary; everything after it up to the next belongs to it.
/// The model's words before either -- a history that starts mid-turn -- open
/// one of their own. Any other system message is a setting, and no entry's.
[[nodiscard]] std::vector<Grouped> group_turns(const std::vector<harness::ChatMessage>& messages) {
    std::vector<Grouped> out;
    for (std::size_t index = 0; index < messages.size(); ++index) {
        const harness::ChatMessage& message = messages[index];
        if (message.role == harness::Role::User) {
            Grouped entry{.turn = {}, .first = index, .opened_by_user = true};
            entry.turn.user = trimmed(message.content.plain_text());
            for (const harness::ContentPart& part : message.content.parts()) {
                if (std::optional<SavedAttachment> medium = carried(part); medium.has_value()) {
                    entry.turn.attachments.push_back(std::move(*medium));
                }
            }
            out.push_back(std::move(entry));
            continue;
        }
        if (message.role == harness::Role::System) {
            const std::string text = message.content.plain_text();
            if (text.starts_with(kCompactionPreamble)) {
                Grouped entry{.turn = {}, .first = index, .opened_by_user = false};
                entry.turn.compacted =
                    trimmed(std::string_view{text}.substr(kCompactionPreamble.size()));
                out.push_back(std::move(entry));
            }
            continue;
        }
        if (out.empty()) {
            out.push_back(Grouped{.turn = {}, .first = index, .opened_by_user = false});
        }
        Grouped& entry = out.back();
        SavedTurn& turn = entry.turn;
        if (message.role == harness::Role::Assistant) {
            if (std::string text = trimmed(message.content.plain_text()); !text.empty()) {
                turn.answer.push_back(std::move(text));
            }
            for (const harness::ToolCall& call : message.tool_calls) {
                turn.tools.push_back(SavedTool{
                    .name = call.name, .summary = tool_call_summary(call), .result_bytes = {}});
                entry.call_ids.push_back(call.id);
            }
            // The loop ends a turn with a message that calls nothing: the
            // answer. A turn cut short keeps none.
            turn.answered = turn.answered || message.tool_calls.empty();
            continue;
        }
        // A tool's result, sized against the call it answers -- by its id,
        // else the first call still waiting -- and never kept.
        const std::size_t bytes = message.content.plain_text().size();
        std::optional<std::size_t> answers;
        for (std::size_t at = 0; at < turn.tools.size(); ++at) {
            if (turn.tools[at].result_bytes.has_value()) {
                continue;
            }
            if (!message.tool_call_id.empty() && entry.call_ids[at] == message.tool_call_id) {
                answers = at;
                break;
            }
            if (!answers.has_value()) {
                answers = at;
            }
        }
        if (answers.has_value()) {
            turn.tools[*answers].result_bytes = bytes;
        } else {
            // A result whose call the history no longer holds.
            turn.tools.push_back(
                SavedTool{.name = message.name, .summary = {}, .result_bytes = bytes});
            entry.call_ids.push_back(message.tool_call_id);
        }
    }
    return out;
}

/// Whether a chat's `value` -- its backend, its rerank judge -- is to become
/// `new_name` in a rename of `old_name` (CLI-M54): it names that backend case
/// aside, as the config's keys compare (`CaseInsensitiveLess` both ways), and
/// does not already read `new_name` (a change of case). A rerank's `off` and
/// `on` are words, never a backend's name, and the caller leaves them.
[[nodiscard]] bool renames(std::string_view value, std::string_view old_name,
                           std::string_view new_name) {
    const harness::CaseInsensitiveLess less;
    return !less(value, old_name) && !less(old_name, value) && value != new_name;
}

}  // namespace

std::string_view to_string(WarningKind kind) noexcept {
    switch (kind) {
        case WarningKind::SchemaLegacy:
            return "schema_legacy";
        case WarningKind::BackendMissing:
            return "backend_missing";
        case WarningKind::FieldDropped:
            return "field_dropped";
        case WarningKind::RerankBackendMissing:
            return "rerank_backend_missing";
        case WarningKind::SuiteMissing:
            return "suite_missing";
    }
    return "unknown";
}

std::string Session::display_name() const {
    if (!custom_name.empty()) {
        return custom_name;
    }
    if (!title.empty()) {
        return title;
    }
    return chat_id;
}

bool Session::unwritten() const noexcept {
    return never_written || deleted || (new_chat && turns == 0);
}

std::filesystem::path sessions_dir() {
    // Forwards to harness/layout.h -- the single declaration of the layout.
    return harness::sessions_dir();
}

std::filesystem::path session_path(const std::string& chat_id) {
    return sessions_dir() / (chat_id + ".json");
}

std::string chat_id_error(std::string_view id) {
    if (id.empty()) {
        return "a chat needs an id";
    }
    if (id == "." || harness::name_leaves_folder(id)) {
        return "'" + std::string{id} + "' is not a plain chat id";
    }
    return {};
}

std::string new_chat_id() {
    // Time-ordered plus random: the prefix makes a directory listing sort
    // chronologically, and the suffix keeps two sessions started in the same
    // second from colliding.
    const auto now = std::chrono::system_clock::now();
    const std::time_t as_time = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &as_time);
#else
    gmtime_r(&as_time, &utc);
#endif

    std::ostringstream out;
    out << std::put_time(&utc, "%Y%m%d-%H%M%S");

    std::random_device entropy;
    out << "-" << std::hex << std::setw(4) << std::setfill('0') << (entropy() & 0xFFFFU);
    return out.str();
}

void SessionRecord::merge(const SessionRecord& turn) {
    for (const auto& [hash, definition] : turn.definitions) {
        definitions.emplace(hash, definition);
    }
    steps.insert(steps.end(), turn.steps.begin(), turn.steps.end());
}

void SessionRecord::move_steps(std::size_t from, std::ptrdiff_t by) {
    for (RecordedStep& step : steps) {
        if (step.message >= from) {
            step.message = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(step.message) + by);
        }
    }
}

namespace {

nlohmann::json record_to_json(const SessionRecord& record) {
    nlohmann::json definitions = nlohmann::json::object();
    for (const auto& [hash, text] : record.definitions) {
        nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
        definitions[hash] = parsed.is_discarded() ? nlohmann::json(text) : std::move(parsed);
    }
    nlohmann::json steps = nlohmann::json::array();
    for (const RecordedStep& step : record.steps) {
        nlohmann::json calls = nlohmann::json::object();
        for (const auto& [id, call] : step.calls) {
            calls[id] = {{"permission", call.permission}, {"error", call.error}};
        }
        nlohmann::json entry{{"message", step.message},
                             {"offered", step.offered},
                             {"ask_offered", step.ask_offered},
                             {"calls", std::move(calls)}};
        if (!step.permission_mode.empty()) {
            entry["permission_mode"] = step.permission_mode;
        }
        steps.push_back(std::move(entry));
    }
    return nlohmann::json{{"definitions", std::move(definitions)}, {"steps", std::move(steps)}};
}

std::optional<SessionRecord> record_from_json(const nlohmann::json& document) {
    if (!document.is_object()) {
        return std::nullopt;
    }
    SessionRecord record;
    if (const auto it = document.find("definitions"); it != document.end()) {
        if (!it->is_object()) {
            return std::nullopt;
        }
        for (const auto& [hash, definition] : it->items()) {
            record.definitions[hash] =
                definition.is_string() ? definition.get<std::string>() : definition.dump();
        }
    }
    if (const auto it = document.find("steps"); it != document.end()) {
        if (!it->is_array()) {
            return std::nullopt;
        }
        for (const nlohmann::json& entry : *it) {
            const auto message = entry.find("message");
            if (!entry.is_object() || message == entry.end() || !message->is_number_unsigned()) {
                return std::nullopt;
            }
            RecordedStep step;
            step.message = message->get<std::size_t>();
            if (const auto offered = entry.find("offered");
                offered != entry.end() && offered->is_array()) {
                for (const nlohmann::json& hash : *offered) {
                    if (hash.is_string()) {
                        step.offered.push_back(hash.get<std::string>());
                    }
                }
            }
            if (const auto mode = entry.find("permission_mode");
                mode != entry.end() && mode->is_string()) {
                step.permission_mode = mode->get<std::string>();
            }
            if (const auto ask = entry.find("ask_offered");
                ask != entry.end() && ask->is_boolean()) {
                step.ask_offered = ask->get<bool>();
            }
            if (const auto calls = entry.find("calls");
                calls != entry.end() && calls->is_object()) {
                for (const auto& [id, call] : calls->items()) {
                    if (!call.is_object()) {
                        continue;
                    }
                    RecordedCall recorded;
                    if (const auto word = call.find("permission");
                        word != call.end() && word->is_string()) {
                        recorded.permission = word->get<std::string>();
                    }
                    if (const auto error = call.find("error");
                        error != call.end() && error->is_boolean()) {
                        recorded.error = error->get<bool>();
                    }
                    step.calls[id] = std::move(recorded);
                }
            }
            record.steps.push_back(std::move(step));
        }
    }
    return record;
}

}  // namespace

std::string serialize(const Session& session) {
    nlohmann::json out{
        {"schema_version", kCurrentSchemaVersion},
        {"chat_id", session.chat_id},
        {"backend", session.backend},
        {"started_at", session.started_at},
        {"updated_at", session.updated_at},
        {"turns", session.turns},
        {"compactions", session.compactions},
        {"messages", session.messages},
    };
    if (!session.model.empty()) {
        out["model"] = session.model;
    }
    if (session.private_chat) {
        out["private"] = true;
    }
    if (!session.custom_name.empty()) {
        out["custom_name"] = session.custom_name;
    }
    if (!session.retriever.empty()) {
        out["retriever"] = session.retriever;
    }
    if (!session.rerank.empty()) {
        out["rerank"] = session.rerank;
    }
    if (session.suite.has_value()) {
        out["suite"] = *session.suite;
    }
    if (!session.task.empty()) {
        out["task"] = session.task;
    }
    // Who began it and where (56c): a chat no ACP host began writes neither.
    if (!session.origin.empty()) {
        out["origin"] = session.origin;
    }
    if (!session.cwd.empty()) {
        out["cwd"] = session.cwd;
    }
    // Whose it is (63b): a member's alone writes it.
    if (!session.person.empty()) {
        out["person"] = session.person;
    }
    if (!session.todo.empty()) {
        out["todo"] = harness::todo_to_json(session.todo);
    }
    if (!session.title.empty()) {
        out["title"] = session.title;
    }
    if (!session.provider_session_id.empty()) {
        out["provider_session_id"] = session.provider_session_id;
    }
    if (!session.attachments.empty()) {
        nlohmann::json attachments = nlohmann::json::array();
        for (const Attachment& attachment : session.attachments) {
            nlohmann::json files = nlohmann::json::array();
            for (const AttachedFile& file : attachment.files) {
                files.push_back({{"name", file.name},
                                 {"path", file.path},
                                 {"sha256", file.sha256},
                                 {"reader", file.reader},
                                 {"bytes", file.bytes}});
            }
            nlohmann::json entry{{"name", attachment.name}, {"files", std::move(files)}};
            if (attachment.inline_at.has_value()) {
                entry["inline_at"] = *attachment.inline_at;
            }
            if (const std::optional<std::size_t> at = attachment.map_at; at.has_value()) {
                entry["map_at"] = *at;
            }
            if (const std::optional<AttachmentGraph> part = attachment.graph; part.has_value()) {
                // Which part of the index's code graph is this attachment's,
                // and what its notice said (27n) -- never the graph itself.
                nlohmann::json graph = nlohmann::json::object();
                if (!part->label.empty()) {
                    graph["label"] = part->label;
                    graph["supported"] = part->supported;
                    graph["skipped"] = part->skipped;
                }
                if (!part->absent.empty()) {
                    graph["absent"] = part->absent;
                }
                entry["graph"] = std::move(graph);
            }
            if (!attachment.unread_images.empty()) {
                entry["unread_images"] = attachment.unread_images;  // APG-29
            }
            attachments.push_back(std::move(entry));
        }
        out["attachments"] = std::move(attachments);
    }

    // What the tool turns did (61a): a chat that never offered a tool has
    // none, and writes nothing.
    if (!session.record.empty()) {
        out["record"] = record_to_json(session.record);
    }

    nlohmann::json params = nlohmann::json::object();
    if (session.params.temperature.has_value()) {
        params["temperature"] = *session.params.temperature;
    }
    if (session.params.max_tokens.has_value()) {
        params["max_tokens"] = *session.params.max_tokens;
    }
    if (session.params.thinking.has_value()) {
        params["think"] = harness::to_string(*session.params.thinking);
    }
    if (session.params.thinking_budget.has_value()) {
        params["think_budget"] = *session.params.thinking_budget;
    }
    if (session.params.effort.has_value()) {
        params["effort"] = harness::to_string(*session.params.effort);
    }
    if (!session.params.system_prompt.empty()) {
        params["system_prompt"] = session.params.system_prompt;
    }
    if (!params.empty()) {
        out["params"] = std::move(params);
    }

    // Indented: a session file is something a user opens to see what was said,
    // and a one-line blob is not that.
    return out.dump(2) + "\n";
}

LoadedSession deserialize(std::string_view text, const KnownDependencies& known) {
    LoadedSession loaded;

    const nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        throw std::runtime_error("the session file is not valid JSON");
    }

    Session& session = loaded.session;
    session.schema_version = parsed.value("schema_version", 0);
    session.chat_id = string_field(parsed, "chat_id", loaded.warnings);
    session.custom_name = string_field(parsed, "custom_name", loaded.warnings);
    session.title = string_field(parsed, "title", loaded.warnings);
    session.backend = string_field(parsed, "backend", loaded.warnings);
    session.model = string_field(parsed, "model", loaded.warnings);
    session.retriever = string_field(parsed, "retriever", loaded.warnings);
    session.rerank = string_field(parsed, "rerank", loaded.warnings);
    // A judge that has since been deleted: resume without reranking, and say
    // so. `off` is a setting, not a backend, and is never checked.
    if (!known.backends.empty() && !session.rerank.empty() && session.rerank != "off" &&
        std::find(known.backends.begin(), known.backends.end(), session.rerank) ==
            known.backends.end()) {
        loaded.warnings.push_back({WarningKind::RerankBackendMissing, session.rerank,
                                   "rerank backend '" + session.rerank +
                                       "' is no longer configured -- resuming without reranking"});
        session.rerank.clear();
    }
    if (const auto it = parsed.find("suite"); it != parsed.end() && !it->is_null()) {
        if (it->is_string()) {
            session.suite = it->get<std::string>();
        } else {
            loaded.warnings.push_back(
                ResumeWarning{WarningKind::FieldDropped, "suite",
                              "field 'suite' had an unexpected shape and was ignored"});
        }
    }
    // A suite since deleted: resume under the config's default, and say so.
    // "" is a suite turned off, not a name, and is never checked.
    if (known.check_suites && session.suite.has_value() && !session.suite->empty() &&
        std::none_of(known.suites.begin(), known.suites.end(), [&](const std::string& name) {
            return name.size() == session.suite->size() &&
                   std::equal(name.begin(), name.end(), session.suite->begin(), [](char a, char b) {
                       return std::tolower(static_cast<unsigned char>(a)) ==
                              std::tolower(static_cast<unsigned char>(b));
                   });
        })) {
        loaded.warnings.push_back({WarningKind::SuiteMissing, *session.suite,
                                   "suite '" + *session.suite +
                                       "' is no longer configured -- resuming under the "
                                       "config's default suite, if it has one"});
        session.suite.reset();
    }
    session.task = string_field(parsed, "task", loaded.warnings);
    // An older file has neither (56c): a chat begun elsewhere.
    session.origin = string_field(parsed, "origin", loaded.warnings);
    session.cwd = string_field(parsed, "cwd", loaded.warnings);
    session.person = string_field(parsed, "person", loaded.warnings);
    // The todo (41d): an older file has none; a malformed entry is left out,
    // never fatal.
    if (const auto todo = parsed.find("todo"); todo != parsed.end()) {
        session.todo = harness::todo_from_json(*todo);
    }
    session.provider_session_id = string_field(parsed, "provider_session_id", loaded.warnings);
    session.started_at = string_field(parsed, "started_at", loaded.warnings);
    session.updated_at = string_field(parsed, "updated_at", loaded.warnings);
    session.turns = parsed.value("turns", 0);
    session.compactions = parsed.value("compactions", 0);
    if (const auto it = parsed.find("private"); it != parsed.end() && it->is_boolean()) {
        session.private_chat = it->get<bool>();
    }
    // The record (61a): an older file has none; a malformed one is dropped
    // with a warning, never fatal.
    if (const auto it = parsed.find("record"); it != parsed.end()) {
        if (std::optional<SessionRecord> record = record_from_json(*it); record.has_value()) {
            session.record = std::move(*record);
        } else {
            loaded.warnings.push_back(
                ResumeWarning{WarningKind::FieldDropped, "record",
                              "field 'record' had an unexpected shape and was ignored"});
        }
    }

    if (const auto params = parsed.find("params"); params != parsed.end() && params->is_object()) {
        if (const auto it = params->find("temperature"); it != params->end() && it->is_number()) {
            session.params.temperature = it->get<double>();
        }
        if (const auto it = params->find("max_tokens");
            it != params->end() && it->is_number_integer()) {
            session.params.max_tokens = it->get<std::int64_t>();
        }
        if (const auto it = params->find("think"); it != params->end() && it->is_string()) {
            session.params.thinking = harness::thinking_mode_from_string(it->get<std::string>());
        }
        if (const auto it = params->find("think_budget");
            it != params->end() && it->is_number_integer()) {
            session.params.thinking_budget = it->get<std::int64_t>();
        }
        if (const auto it = params->find("effort"); it != params->end() && it->is_string()) {
            session.params.effort = harness::effort_from_string(it->get<std::string>());
        }
        session.params.system_prompt = string_field(*params, "system_prompt", loaded.warnings);
    }

    if (const auto messages = parsed.find("messages");
        messages != parsed.end() && messages->is_array()) {
        for (const auto& entry : *messages) {
            try {
                session.messages.push_back(entry.get<harness::ChatMessage>());
            } catch (const std::exception&) {
                // One unreadable message must not cost the whole conversation.
                loaded.warnings.push_back(
                    ResumeWarning{WarningKind::FieldDropped, "messages",
                                  "a message could not be read and was skipped"});
            }
        }
    }

    if (const auto attachments = parsed.find("attachments");
        attachments != parsed.end() && attachments->is_array()) {
        for (const auto& entry : *attachments) {
            try {
                Attachment attachment;
                attachment.name = entry.at("name").get<std::string>();
                for (const auto& file : entry.at("files")) {
                    attachment.files.push_back(
                        AttachedFile{.name = file.at("name").get<std::string>(),
                                     .path = file.value("path", std::string{}),
                                     .sha256 = file.at("sha256").get<std::string>(),
                                     .reader = file.value("reader", std::string{}),
                                     .bytes = file.value("bytes", std::uint64_t{0})});
                }
                if (const auto at = entry.find("inline_at");
                    at != entry.end() && at->is_number_unsigned()) {
                    attachment.inline_at = at->get<std::size_t>();
                }
                if (const auto at = entry.find("map_at");
                    at != entry.end() && at->is_number_unsigned()) {
                    attachment.map_at = at->get<std::size_t>();
                }
                if (const auto unread = entry.find("unread_images");
                    unread != entry.end() && unread->is_array()) {
                    for (const auto& name : *unread) {
                        if (name.is_string()) {
                            attachment.unread_images.push_back(name.get<std::string>());
                        }
                    }
                }
                if (const auto graph = entry.find("graph");
                    graph != entry.end() && graph->is_object()) {
                    // A graph record that cannot be read costs the graph's
                    // line, never the attachment: the next attach rebuilds it.
                    try {
                        AttachmentGraph read;
                        read.label = graph->value("label", std::string{});
                        read.absent = graph->value("absent", std::string{});
                        if (const auto supported = graph->find("supported");
                            supported != graph->end() && supported->is_object()) {
                            read.supported = supported->get<std::map<std::string, std::int64_t>>();
                        }
                        if (const auto skipped = graph->find("skipped");
                            skipped != graph->end() && skipped->is_object()) {
                            read.skipped = skipped->get<std::map<std::string, std::int64_t>>();
                        }
                        if (!read.label.empty() || !read.absent.empty()) {
                            attachment.graph = std::move(read);
                        }
                    } catch (const std::exception&) {
                        attachment.graph.reset();
                    }
                }
                session.attachments.push_back(std::move(attachment));
            } catch (const std::exception&) {
                loaded.warnings.push_back(
                    ResumeWarning{WarningKind::FieldDropped, "attachments",
                                  "an attachment could not be read and was skipped"});
            }
        }
    }

    // One count (55b): a file whose count is short of the answers it holds
    // -- older than the count, or a served client's several exchanges at
    // once -- carries the answers', so `chats list`, `chats show` and a
    // resumed session's `next_turn` agree.
    session.turns = counted_turns(session);

    if (session.schema_version == 0) {
        loaded.warnings.push_back(ResumeWarning{
            WarningKind::SchemaLegacy,
            {},
            "this chat predates session metadata; resuming best-effort with current defaults"});
    }

    if (!known.backends.empty() && !session.backend.empty() &&
        std::find(known.backends.begin(), known.backends.end(), session.backend) ==
            known.backends.end()) {
        loaded.warnings.push_back(
            ResumeWarning{WarningKind::BackendMissing, session.backend,
                          "backend '" + session.backend +
                              "' is no longer configured; using the default instead"});
    }

    return loaded;
}

Saved save(Session& session) {
    if (session.unwritten()) {
        // A private chat (52d): nothing written, ever. A new chat with no
        // turn (M28): nothing yet -- there is nothing in it to resume. One
        // deleted while it ran (55b): nothing more.
        return Saved::Unwritten;
    }
    // Whose it is (63b): stamped once, from the process a member's chat runs
    // in; a served session arrives stamped with its caller's.
    if (session.person.empty()) {
        session.person = harness::process_person();
    }
    const std::filesystem::path path = session_file(session);
    if (session.filed_name.has_value()) {
        // The one store is edited from outside too (55b): what the file
        // holds now is read before it is replaced. Gone, it was deleted --
        // and stays so. A name other than the one this process left there
        // was given outside, and wins over this session's copy.
        std::error_code missing;
        if (!std::filesystem::exists(path, missing)) {
            session.deleted = true;
            return Saved::Deleted;
        }
        std::string text;
        {
            // Closed before the rewrite below: Windows refuses to replace a
            // file this process still holds open.
            std::ifstream in(path, std::ios::binary);
            std::ostringstream buffer;
            buffer << in.rdbuf();
            text = buffer.str();
        }
        // A file that does not parse is no edit to keep: this session's
        // record replaces it.
        const nlohmann::json filed = nlohmann::json::parse(text, nullptr, false);
        if (filed.is_object()) {
            const auto name = filed.find("custom_name");
            const std::string now =
                name != filed.end() && name->is_string() ? name->get<std::string>() : std::string{};
            if (now != *session.filed_name) {
                session.custom_name = now;
            }
        }
    }
    Session stamped = session;
    stamped.schema_version = kCurrentSchemaVersion;
    if (stamped.started_at.empty()) {
        stamped.started_at = timestamp_now();
    }
    stamped.updated_at = timestamp_now();

    // The same atomic path the config engine uses: an interrupted write leaves
    // the previous session intact rather than a truncated file.
    // Private before its first byte (63b, with 63g's writer half): a
    // transcript is whatever its person typed.
    harness::write_file_atomically(path, serialize(stamped), /*private_mode=*/true);
    session.filed_name = session.custom_name;
    return Saved::Written;
}

bool filed_and_gone(const Session& session) {
    if (session.never_written || !session.filed_name.has_value()) {
        return false;
    }
    std::error_code missing;
    return !std::filesystem::exists(session_file(session), missing);
}

bool learn_deleted(Session& session) {
    if (!session.deleted && filed_and_gone(session)) {
        session.deleted = true;
    }
    return session.deleted;
}

int counted_turns(const Session& session) {
    const std::vector<Grouped> grouped = group_turns(session.messages);
    const auto answered = static_cast<int>(std::ranges::count_if(
        grouped, [](const Grouped& entry) { return entry.opened_by_user && entry.turn.answered; }));
    return std::max(session.turns, answered);
}

LoadedSession load(const std::string& name, const KnownDependencies& known) {
    return load_of(name, known, harness::process_person());
}

LoadedSession load_of(const std::string& name, const KnownDependencies& known,
                      std::string_view person) {
    std::filesystem::path found;
    const std::filesystem::path folder = harness::sessions_dir_of(person);
    const auto file_for = [&folder](const std::string& id) { return folder / (id + ".json"); };

    // A chat is named, never pathed (CLI-M57): only a name the rule passes
    // is joined to the folder. Any other is a custom name or a title -- and
    // so is one the filesystem cannot answer for (longer than a file name
    // may be): names are free text.
    std::error_code unanswered;
    if (chat_id_error(name).empty() && std::filesystem::exists(file_for(name), unanswered)) {
        found = file_for(name);
    } else {
        // Not an id: try a custom name or title. A user who renamed a chat
        // should be able to resume it by the name they gave it. The empty
        // name is none (CLI-M57): every chat never renamed has an empty
        // custom name, and `chats delete ""` once deleted the newest.
        for (const Session& candidate : list_sessions_of(person)) {
            if (!name.empty() && (candidate.custom_name == name || candidate.title == name)) {
                found = file_for(candidate.chat_id);
                break;
            }
        }
    }

    if (found.empty()) {
        throw std::runtime_error("no chat named '" + name + "'");
    }

    std::string text;
    {
        // Closed before the file is compared below, which opens it again.
        std::ifstream in(found, std::ios::binary);
        if (!in) {
            throw std::runtime_error(found.string() + ": cannot open");
        }
        std::ostringstream buffer;
        buffer << in.rdbuf();
        text = buffer.str();
    }
    LoadedSession loaded = deserialize(text, known);
    // Every write and delete keys on the id (CLI-M57): a file whose id names
    // another file is not a chat this home saved, and is refused by name.
    if (!names_its_file(loaded.session.chat_id, found)) {
        throw std::runtime_error(found.string() +
                                 " is not a chat this home saved: its id names another file");
    }
    // A chat is its person's, and lives in their folder (63b): one whose
    // person is not this folder's -- this process's -- is refused, never
    // read as the folder's.
    if (loaded.session.person != person) {
        throw std::runtime_error(found.string() +
                                 " is not a chat of this folder's person -- it is refused");
    }
    // The file as this process found it (55b): what its next save compares.
    loaded.session.filed_name = loaded.session.custom_name;
    return loaded;
}

namespace {
void rename_in(const std::filesystem::path& directory, std::string_view old_name,
               std::string_view new_name, SessionSweep& sweep);
}  // namespace

SessionSweep rename_session_backend(std::string_view old_name, std::string_view new_name) {
    SessionSweep sweep;
    // The owner's folder, then every member's (63b): a backend renamed in
    // the one config is renamed in every chat that names it.
    std::vector<std::filesystem::path> folders{sessions_dir()};
    std::error_code listing;
    for (const auto& person : std::filesystem::directory_iterator{
             harness::apogee_home() / harness::kPeopleDir, listing}) {
        folders.push_back(person.path() / "sessions");
    }
    for (const std::filesystem::path& directory : folders) {
        rename_in(directory, old_name, new_name, sweep);
    }
    return sweep;
}

namespace {

void rename_in(const std::filesystem::path& directory, std::string_view old_name,
               std::string_view new_name, SessionSweep& sweep) {
    std::error_code ec;
    if (!std::filesystem::exists(directory, ec)) {
        return;
    }
    for (const auto& entry : std::filesystem::directory_iterator{directory, ec}) {
        if (ec || !entry.is_regular_file() || entry.path().extension() != ".json") {
            continue;
        }
        std::string text;
        {
            // Closed before the rewrite below: Windows refuses to replace a
            // file this process still holds open.
            std::ifstream in(entry.path(), std::ios::binary);
            std::ostringstream buffer;
            buffer << in.rdbuf();
            text = buffer.str();
        }
        Session session;
        try {
            session = deserialize(text, {}).session;
        } catch (const std::exception&) {
            continue;  // not ours to rewrite: a corrupt file stays as it is
        }
        // A chat names the backend in any case, as the config does (CLI-M54).
        const bool backend = renames(session.backend, old_name, new_name);
        const bool rerank = session.rerank != harness::kRerankOff &&
                            session.rerank != harness::kRerankOn &&
                            renames(session.rerank, old_name, new_name);
        if (!backend && !rerank) {
            continue;
        }
        if (backend) {
            session.backend = std::string{new_name};
        }
        if (rerank) {
            session.rerank = std::string{new_name};
        }
        try {
            // `serialize`, never `save`: `updated_at` is the last turn's.
            harness::write_file_atomically(entry.path(), serialize(session),
                                           /*private_mode=*/true);
            ++sweep.renamed;
        } catch (const std::exception&) {
            sweep.failed.push_back(session.chat_id);
        }
    }
}

}  // namespace

namespace {

/// The sessions in `directory` that are `person`'s, newest first.
[[nodiscard]] std::vector<Session> sessions_in(const std::filesystem::path& directory,
                                               std::string_view person) {
    std::vector<Session> sessions;

    std::error_code ec;
    if (!std::filesystem::exists(directory, ec)) {
        return sessions;
    }

    for (const auto& entry : std::filesystem::directory_iterator{directory, ec}) {
        if (ec || !entry.is_regular_file() || entry.path().extension() != ".json") {
            continue;
        }
        std::string text;
        {
            // Closed before the file is compared below, which opens it again.
            std::ifstream in(entry.path(), std::ios::binary);
            if (!in) {
                continue;
            }
            std::ostringstream buffer;
            buffer << in.rdbuf();
            text = buffer.str();
        }
        try {
            // A corrupt file is skipped rather than fatal: one bad session must
            // not make `apogee chat list` unusable.
            Session session = deserialize(text, {}).session;
            // So is one whose id names another file (CLI-M57): `load` refuses
            // it, so nothing that lists offers it.
            if (!names_its_file(session.chat_id, entry.path())) {
                continue;
            }
            // Nor one whose person is not this folder's (63b).
            if (session.person != person) {
                continue;
            }
            sessions.push_back(std::move(session));
        } catch (const std::exception&) {
            continue;
        }
    }

    // Newest first. Two saved in the same second fall to their ids, newest
    // started first, never to the directory's order, which differs by
    // filesystem: the listing reads the same everywhere.
    std::ranges::sort(sessions, [](const Session& a, const Session& b) {
        if (a.updated_at != b.updated_at) {
            return a.updated_at > b.updated_at;
        }
        return a.chat_id > b.chat_id;
    });
    return sessions;
}

}  // namespace

std::vector<Session> list_sessions() {
    return sessions_in(sessions_dir(), harness::process_person());
}

std::vector<Session> list_sessions_of(std::string_view person) {
    return sessions_in(harness::sessions_dir_of(person), person);
}

std::filesystem::path session_file(const Session& session) {
    return session.person.empty() || session.person == harness::process_person()
               ? session_path(session.chat_id)
               : harness::sessions_dir_of(session.person) / (session.chat_id + ".json");
}

std::optional<Session> most_recent() {
    const std::vector<Session> sessions = list_sessions();
    if (sessions.empty()) {
        return std::nullopt;
    }
    return sessions.front();
}

std::string transcript_text(const std::vector<harness::ChatMessage>& messages) {
    std::string out;
    const auto said = [&out](std::string_view label, const std::string& text) {
        out += out.empty() ? "" : "\n\n";
        out += label;
        out += text;
    };
    for (const Grouped& entry : group_turns(messages)) {
        if (!entry.turn.user.empty()) {
            said("User: ", entry.turn.user);
        }
        // An assistant message that only called tools has no part.
        for (const std::string& part : entry.turn.answer) {
            said("Assistant: ", part);
        }
    }
    return out;
}

std::string tool_call_summary(const harness::ToolCall& call) {
    const nlohmann::json parsed = nlohmann::json::parse(call.arguments, nullptr, false);
    std::string arguments = parsed.is_discarded() ? call.arguments : parsed.dump();
    // A compact dump escapes its line breaks; text that is not JSON has its
    // own made spaces, so the summary is one line whatever the model wrote.
    std::ranges::replace_if(
        arguments, [](char c) { return c == '\n' || c == '\r' || c == '\t'; }, ' ');
    if (arguments.size() > kToolSummaryBytes) {
        std::size_t cut = kToolSummaryBytes;
        while (cut > 0 && (static_cast<unsigned char>(arguments[cut]) & 0xC0U) == 0x80U) {
            --cut;  // never inside a character
        }
        arguments = arguments.substr(0, cut) + "...";
    }
    return arguments;
}

std::vector<SavedTurn> saved_turns(const Session& session) {
    std::vector<Grouped> grouped = group_turns(session.messages);

    // What the chat attached rides the user message at its anchor (26d,
    // 26q): named on the entry that holds that message. An attachment
    // retrieved rather than inlined has no anchor, and a compaction clears
    // them all; `saved_attachments` names every one regardless.
    for (const Attachment& attachment : session.attachments) {
        std::optional<std::size_t> holder;
        for (const std::optional<std::size_t> at : {attachment.inline_at, attachment.map_at}) {
            if (!at.has_value() || *at >= session.messages.size() || holder.has_value()) {
                continue;
            }
            for (std::size_t index = grouped.size(); index > 0; --index) {
                if (grouped[index - 1].first <= *at) {
                    holder = index - 1;
                    break;
                }
            }
        }
        if (holder.has_value()) {
            grouped[*holder].turn.attachments.push_back(named(attachment));
        }
    }

    // Numbered by the one count (55b), backward from it: the last answered
    // turn is `counted_turns`, so a resumed session's `next_turn` follows the
    // last entry. Turns a compaction folded are in that count and not in the
    // history; a count short of the history's own answers -- a file older
    // than the count, a served client's several messages at once -- is the
    // answers', and numbers from 1.
    const auto counted = [](const Grouped& entry) {
        return entry.opened_by_user && entry.turn.answered;
    };
    const auto answered = static_cast<std::int64_t>(std::ranges::count_if(grouped, counted));
    std::int64_t count = std::int64_t{counted_turns(session)} - answered;
    std::vector<SavedTurn> out;
    out.reserve(grouped.size());
    for (Grouped& entry : grouped) {
        if (counted(entry)) {
            ++count;
        }
        entry.turn.turn = count;
        out.push_back(std::move(entry.turn));
    }
    return out;
}

std::vector<SavedAttachment> saved_attachments(const Session& session) {
    std::vector<SavedAttachment> out;
    out.reserve(session.attachments.size());
    for (const Attachment& attachment : session.attachments) {
        out.push_back(named(attachment));
    }
    return out;
}

}  // namespace apogee::logger
