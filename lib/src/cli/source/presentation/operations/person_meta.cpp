#include "operations/person_meta.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <system_error>
#include <utility>

#include "contracts/layout.h"
#include "tasks/ledger.h"

namespace apogee::operations {
namespace {

[[nodiscard]] PersonRef owner_ref(const secrets::PeopleRegistry& people) {
    const std::string stored = people.owner_name();
    return PersonRef{
        .id = "owner", .name = stored.empty() ? std::string{"owner"} : stored, .folder = {}};
}

[[nodiscard]] PersonRef member_ref(const secrets::Person& person) {
    return PersonRef{.id = person.id, .name = person.name, .folder = person.id};
}

/// The backend a task's conversation runs on, from its file in the
/// person's folder -- read for that one field, the messages never kept.
[[nodiscard]] std::string task_backend(const tasks::Task& task, const PersonRef& person) {
    if (task.session_id.empty()) {
        return {};
    }
    try {
        return logger::load_of(task.session_id, {}, person.folder).session.backend;
    } catch (const std::exception&) {
        return {};
    }
}

}  // namespace

std::vector<PersonRef> people_named(const secrets::PeopleRegistry& people, std::string_view word,
                                    std::string& error) {
    error.clear();
    if (word == "all") {
        std::vector<PersonRef> out{owner_ref(people)};
        for (const secrets::Person& person : people.list()) {
            out.push_back(member_ref(person));
        }
        return out;
    }
    if (secrets::is_owner_word(word)) {
        return {owner_ref(people)};
    }
    if (const std::optional<secrets::Person> found = people.by_name(word)) {
        return {member_ref(*found)};
    }
    const std::string stored = people.owner_name();
    if (!stored.empty() && secrets::clean_person_name(word) == stored) {
        return {owner_ref(people)};
    }
    error = "no person named '" + secrets::clean_person_name(word) + "'";
    return {};
}

ChatMeta chat_meta(const logger::Session& session, const PersonRef& person) {
    std::error_code code;
    const std::uintmax_t size = std::filesystem::file_size(
        harness::sessions_dir_of(person.folder) / (session.chat_id + ".json"), code);
    return ChatMeta{.id = session.chat_id,
                    .person = person.id,
                    .person_name = person.name,
                    .backend = session.backend,
                    .model = session.model,
                    .turns = session.turns,
                    .started_at = session.started_at,
                    .updated_at = session.updated_at,
                    .bytes = code ? 0 : size};
}

nlohmann::json to_json(const ChatMeta& meta) {
    return nlohmann::json{{"object", "chat.meta"},         {"id", meta.id},
                          {"person", meta.person},         {"person_name", meta.person_name},
                          {"backend", meta.backend},       {"model", meta.model},
                          {"turns", meta.turns},           {"started_at", meta.started_at},
                          {"updated_at", meta.updated_at}, {"bytes", meta.bytes}};
}

nlohmann::json chats_person_list(const std::vector<PersonRef>& people) {
    nlohmann::json data = nlohmann::json::array();
    for (const PersonRef& person : people) {
        for (const logger::Session& session : logger::list_sessions_of(person.folder)) {
            data.push_back(to_json(chat_meta(session, person)));
        }
    }
    return nlohmann::json{{"object", "chats.person_list"}, {"data", std::move(data)}};
}

std::vector<tasks::TaskMetaView> task_metas(const PersonRef& person) {
    const std::filesystem::path root = harness::tasks_dir_of(person.folder);
    const std::vector<tasks::LockHolder> holder = tasks::running_tasks(root);
    std::vector<tasks::TaskMetaView> out;
    for (const tasks::Task& task : tasks::list_tasks(root)) {
        tasks::TaskMetaView view = tasks::make_task_meta(task, holder, task_backend(task, person));
        // The folder is the person (63b): a ledger read there is theirs.
        view.person = person.id;
        view.person_name = person.name;
        out.push_back(std::move(view));
    }
    return out;
}

nlohmann::json tasks_person_list(const std::vector<PersonRef>& people) {
    nlohmann::json data = nlohmann::json::array();
    for (const PersonRef& person : people) {
        for (const tasks::TaskMetaView& view : task_metas(person)) {
            data.push_back(tasks::to_json(view));
        }
    }
    return nlohmann::json{{"object", "tasks.person_list"}, {"data", std::move(data)}};
}

nlohmann::json members_task_metas(const secrets::PeopleRegistry& people) {
    nlohmann::json out = nlohmann::json::array();
    for (const secrets::Person& person : people.list()) {
        for (const tasks::TaskMetaView& view : task_metas(member_ref(person))) {
            out.push_back(tasks::to_json(view));
        }
    }
    return out;
}

std::optional<tasks::TaskMetaView> member_task_meta(const secrets::PeopleRegistry& people,
                                                    std::string_view id) {
    for (const secrets::Person& person : people.list()) {
        const PersonRef ref = member_ref(person);
        const std::filesystem::path root = harness::tasks_dir_of(ref.folder);
        std::error_code code;
        if (!std::filesystem::exists(tasks::ledger_path(root, id), code)) {
            continue;
        }
        std::string error;
        const std::optional<tasks::Task> task = tasks::load_task(root, id, error);
        if (!task.has_value()) {
            return std::nullopt;
        }
        tasks::TaskMetaView view =
            tasks::make_task_meta(*task, tasks::running_tasks(root), task_backend(*task, ref));
        view.person = ref.id;
        view.person_name = ref.name;
        return view;
    }
    return std::nullopt;
}

KeptMeta kept_meta(std::string_view person) {
    KeptMeta out;
    if (person.empty()) {
        return out;
    }
    std::error_code code;
    const std::filesystem::path notes = harness::notes_dir_of(person);
    if (std::filesystem::is_directory(notes, code)) {
        for (const auto& entry : std::filesystem::directory_iterator{notes, code}) {
            std::error_code kind;
            if (entry.is_regular_file(kind) && entry.path().extension() == ".txt") {
                ++out.notes;
            }
        }
    }
    for (const std::string& name : harness::own_collection_names(person)) {
        ++out.collections;
        std::error_code size;
        const std::uintmax_t bytes =
            std::filesystem::file_size(harness::embeddings_dir_of(person) / (name + ".db"), size);
        out.collections_bytes += size ? 0 : bytes;
    }
    return out;
}

nlohmann::json to_json(const KeptMeta& meta) {
    return nlohmann::json{{"notes", meta.notes},
                          {"collections", meta.collections},
                          {"collections_bytes", meta.collections_bytes}};
}

}  // namespace apogee::operations
