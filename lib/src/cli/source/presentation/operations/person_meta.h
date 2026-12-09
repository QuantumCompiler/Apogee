#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "logger/session.h"
#include "secrets/people.h"
#include "tasks/view.h"

/// The owner's reads of whose a chat or a task is (63b): metadata, never
/// contents. `chats list --person` and `task list --person` print these
/// documents, and `GET /v1/admin/tasks` answers a member's tasks with the
/// same meta view, so the CLI, the admin plane and the people screen (darwin
/// 10c) read one definition.
///
/// **Never contents.** `ChatMeta` and `tasks::TaskMetaView` are types with
/// no field for a message, a chat's title or name (drawn from the
/// conversation), a task's goal, plan, checks or policy -- so no owner read
/// can be written that returns them. Said honestly beside them: these files
/// sit on the server Mac's disk under the owner's account, and the promise
/// is that Apogee never shows them, not that it encrypts them.
namespace apogee::operations {

/// A person a `--person` word named: the owner (`folder` empty, `id`
/// `owner`) or a member.
struct PersonRef {
    /// `owner`, or the member's `p_` id.
    std::string id;
    /// The owner's stored name (or `owner`), or the member's.
    std::string name;
    /// Whose folder the rows are in: empty for the owner, else `id`.
    std::string folder;
};

/// The people `word` names: `all` (the owner, then every member), `owner`
/// or the owner's stored name, or a member's name (case ignored). Empty with
/// `error` saying why for a name nobody has.
[[nodiscard]] std::vector<PersonRef> people_named(const secrets::PeopleRegistry& people,
                                                  std::string_view word, std::string& error);

/// A saved chat as the owner sees it: id, person, backend and model, turns,
/// started and updated, size on disk.
struct ChatMeta {
    std::string id;
    std::string person;
    std::string person_name;
    std::string backend;
    std::string model{};
    int turns = 0;
    std::string started_at;
    std::string updated_at;
    std::uintmax_t bytes = 0;
};

[[nodiscard]] ChatMeta chat_meta(const logger::Session& session, const PersonRef& person);

/// `{object: "chat.meta", id, person, person_name, backend, model, turns,
/// started_at, updated_at, bytes}`.
[[nodiscard]] nlohmann::json to_json(const ChatMeta& meta);

/// `{object: "chats.person_list", data: [chat.meta...]}`: each person's
/// saved chats, newest first within each, the people in `people`'s order.
[[nodiscard]] nlohmann::json chats_person_list(const std::vector<PersonRef>& people);

/// `person`'s tasks as meta views, newest first; each one's backend read
/// from its conversation's file.
[[nodiscard]] std::vector<tasks::TaskMetaView> task_metas(const PersonRef& person);

/// `{object: "tasks.person_list", data: [task.meta...]}`.
[[nodiscard]] nlohmann::json tasks_person_list(const std::vector<PersonRef>& people);

/// What a member keeps of their own, as the owner sees it (63f): counts and
/// a size -- a type with no field for a note's key or text, a collection's
/// name or its chunks.
struct KeptMeta {
    std::size_t notes = 0;
    std::size_t collections = 0;
    std::uintmax_t collections_bytes = 0;
};

/// `person`'s (a member's id) notes and own collections, counted.
[[nodiscard]] KeptMeta kept_meta(std::string_view person);

/// `{notes, collections, collections_bytes}`.
[[nodiscard]] nlohmann::json to_json(const KeptMeta& meta);

/// Every member's tasks as meta views (the owner's are read in full
/// elsewhere): what `GET /v1/admin/tasks` adds as `members`.
[[nodiscard]] nlohmann::json members_task_metas(const secrets::PeopleRegistry& people);

/// The member's task `id`, as its meta view, or nullopt when no member holds
/// one by that id.
[[nodiscard]] std::optional<tasks::TaskMetaView> member_task_meta(
    const secrets::PeopleRegistry& people, std::string_view id);

}  // namespace apogee::operations
