#include "operations/dataset_core.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

#include "agentloop/loop.h"
#include "agentloop/reporter.h"
#include "contracts/config_edit.h"
#include "contracts/errors.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "logger/session.h"
#include "operations/backend_names.h"
#include "operations/session_export_core.h"
#include "platform/platform.h"

namespace apogee::commands {

struct LoadedSessions::Owned {
    std::vector<logger::Session> sessions;
    /// Each session's record as the training core reads it (61a), one per
    /// session, in order.
    std::vector<training::SessionRecordView> records;
};

namespace {

training::SessionRecordView record_view(const logger::SessionRecord& record) {
    training::SessionRecordView view;
    view.definitions = record.definitions;
    view.steps.reserve(record.steps.size());
    for (const logger::RecordedStep& step : record.steps) {
        training::RecordedStepView& out = view.steps.emplace_back();
        out.message = step.message;
        out.offered = step.offered;
        out.permission_mode = step.permission_mode;
        out.ask_offered = step.ask_offered;
        for (const auto& [id, call] : step.calls) {
            out.calls.emplace(id, training::RecordedCallView{call.permission, call.error});
        }
    }
    return view;
}

}  // namespace

bool datasets_consented(std::string_view person) {
    if (person.empty()) {
        return false;
    }
    std::error_code code;
    try {
        return std::filesystem::is_regular_file(harness::datasets_consent_path(person), code);
    } catch (const std::invalid_argument&) {
        return false;
    }
}

void set_datasets_consent(bool on) {
    const std::string person = harness::process_person();
    if (person.empty()) {
        throw std::runtime_error(
            "datasets consent is a member's own say over their chats: the owner's chats are "
            "the owner's to train on, so there is nothing to consent to here");
    }
    const std::filesystem::path file = harness::datasets_consent_path(person);
    if (on) {
        // The member's own file, in their own root, owner-only (63g).
        harness::write_file_atomically(
            file, platform::utc_time(std::chrono::system_clock::now(), "%Y-%m-%dT%H:%M:%SZ") + "\n",
            /*private_mode=*/true);
        return;
    }
    std::error_code code;
    std::filesystem::remove(file, code);
    if (code) {
        throw std::runtime_error("could not remove " + file.string() + ": " + code.message());
    }
}

std::span<const std::string_view> consent_states() noexcept {
    static constexpr std::array<std::string_view, 2> kStates{"on", "off"};
    return kStates;
}

std::string consent_refusal(std::string_view name) {
    const std::string command = harness::render(harness::SuggestedCommand{
        .verbs = {"datasets", "consent"}, .parts = {harness::operand("on")}});
    if (name.empty()) {
        return "your chats join a dataset only with your own consent, and it is not on -- turn "
               "it on with " +
               command;
    }
    const std::string who{name};
    return who + "'s chats join a dataset only with " + who +
           "'s own consent, and it is not on -- " + who +
           " turns it on themselves, from their own device: " + command;
}

LoadedSessions load_session_views(std::string_view person, std::string_view name) {
    // Whose chats (63g): the run's own, or a member the owner named -- a
    // member's only with their own recorded consent, a member's own run
    // included, since a dataset is their text the owner could then read.
    const std::string own = harness::process_person();
    const std::string whose = person.empty() ? own : std::string{person};
    if (!whose.empty() && !datasets_consented(whose)) {
        throw std::runtime_error(consent_refusal(person.empty() ? std::string_view{} : name));
    }
    LoadedSessions loaded;
    loaded.keep = std::make_shared<LoadedSessions::Owned>();
    loaded.keep->sessions =
        person.empty() ? logger::list_sessions() : logger::list_sessions_of(person);
    loaded.views.reserve(loaded.keep->sessions.size());
    loaded.keep->records.reserve(loaded.keep->sessions.size());
    for (const logger::Session& session : loaded.keep->sessions) {
        const training::SessionRecordView& record =
            loaded.keep->records.emplace_back(record_view(session.record));
        loaded.views.push_back(training::SessionView{.backend = session.backend,
                                                     .started_at = session.started_at,
                                                     .messages = &session.messages,
                                                     .chat_id = session.chat_id,
                                                     .name = session.custom_name,
                                                     .private_chat = session.private_chat,
                                                     .cwd = session.cwd,
                                                     .system_prompt = session.params.system_prompt,
                                                     .task = session.task,
                                                     .record = &record});
    }
    return loaded;
}

DatasetCreateResult create_dataset(const training::DatasetStore& store,
                                   const DatasetCreateRequest& request) {
    // The create rule before any work (CLI-M56): no session is mined, and
    // nothing is written, for a name some verb would misread -- `--force`
    // over such a file included.
    if (const std::string refused = training::dataset_create_error(request.name);
        !refused.empty()) {
        throw std::runtime_error(refused);
    }
    DatasetCreateResult result;
    std::vector<std::string> lines;
    if (!request.lines.empty()) {
        lines = request.lines;
    } else {
        switch (request.source) {
            case training::CreateSource::Template:
                lines = training::template_lines();
                break;
            case training::CreateSource::Empty:
                break;
            case training::CreateSource::Sessions: {
                if (const std::string error = training::validate_session_filter(request.filter);
                    !error.empty()) {
                    throw std::runtime_error(error);
                }
                const LoadedSessions loaded =
                    load_session_views(request.filter.person, request.person_name);
                // Scrubbed (61a): the request's scrub, or, when a caller
                // brought none, the one for the default config.
                const SessionScrub scrub = request.scrub.finder != nullptr
                                               ? request.scrub
                                               : session_scrub(harness::resolve_config_path({}));
                const training::MinedSessions mined = training::mine_sessions(
                    loaded.views, request.filter, scrub.find(), scrub.paths);
                lines = mined.lines;
                result.sessions = mined.sessions;
                result.skipped = mined.skipped;
                break;
            }
        }
    }
    if (const std::string error = store.write(request.name, lines, request.force, &result.path);
        !error.empty()) {
        throw std::runtime_error(error);
    }
    result.examples = static_cast<int>(lines.size());
    return result;
}

TeacherResolution resolve_teacher(const harness::Config& config, std::string_view name) {
    TeacherResolution resolution;
    if (name.empty()) {
        resolution.error = "a teacher is required: pass --teacher <backend>";
        return resolution;
    }
    const std::string key = configured_backend_key(config, name);
    if (key.empty()) {
        resolution.error = "teacher '" + std::string{name} + "' is not a configured backend";
        return resolution;
    }
    const harness::BackendConfig* backend = config.find_backend(key);
    if (backend == nullptr) {
        resolution.error = "teacher '" + std::string{name} + "' is not a configured backend";
        return resolution;
    }
    if (harness::is_vendor_cli(backend->type)) {
        resolution.error =
            "'" + key +
            "' is a vendor-CLI backend -- the teacher runs inside Apogee's own loop as a direct "
            "API or local call; pick an API-billing or local backend";
        return resolution;
    }
    resolution.key = key;
    resolution.parallel_safe = backend->type == harness::BackendType::Anthropic ||
                               backend->type == harness::BackendType::OpenAI ||
                               backend->type == harness::BackendType::Google;
    return resolution;
}

training::GenerateFn make_teacher(const harness::Harness& harness, std::string key) {
    return [&harness, key = std::move(key)](std::string_view system, std::string_view user,
                                            double temperature, int max_tokens,
                                            const harness::CancellationToken& cancellation) {
        training::GenerateOutcome outcome;
        std::vector<harness::ChatMessage> history{harness::ChatMessage::system(std::string{system}),
                                                  harness::ChatMessage::user(std::string{user})};
        agentloop::Options options;
        options.model = key;
        options.temperature = temperature;
        options.max_tokens = max_tokens;
        options.stream_answer = false;
        // Not a turn of anyone's conversation: a local backend runs it on its
        // own context and a session's cache is never touched.
        options.side_request = true;
        options.cancellation = cancellation;
        agentloop::NullReporter reporter;
        try {
            outcome.text = agentloop::run(harness, history, options, reporter).answer;
            outcome.ok = true;
        } catch (const harness::CancelledError& e) {
            outcome.error = e.what();
            outcome.retryable = false;
        } catch (const harness::ProviderError& e) {
            // The transport already retried a 429 with its retry-after; a
            // failure that survived that is still worth one more round of
            // longer waits before the batch is given up.
            outcome.error = e.what();
            outcome.retryable = true;
        } catch (const harness::HarnessError& e) {
            outcome.error = e.what();
            outcome.retryable = false;
        }
        return outcome;
    };
}

int effective_parallel(const TeacherResolution& teacher, int requested) noexcept {
    if (requested < 1) {
        requested = 1;
    }
    return teacher.parallel_safe ? std::min(requested, 16) : 1;
}

nlohmann::json dataset_json(const training::DatasetInfo& info) {
    return nlohmann::json{{"name", info.name},
                          {"path", info.path.string()},
                          {"lines", info.lines},
                          {"bytes", info.bytes},
                          {"shape", info.shape}};
}

nlohmann::json kit_json(const training::KitSummary& kit) {
    nlohmann::json out{{"name", kit.name},
                       {"path", kit.path.string()},
                       {"description", kit.description},
                       {"eval_items", kit.eval_items}};
    if (!kit.error.empty()) {
        out["error"] = kit.error;
    }
    return out;
}

}  // namespace apogee::commands
