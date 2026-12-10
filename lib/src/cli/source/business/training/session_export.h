#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "training/datasets.h"
#include "training/scrub.h"

/// Apogee's own sessions as training data (61a): the chats a person names,
/// turned into step records (SFT) and preference pairs, scrubbed before a
/// byte is staged.
///
/// **A step record** is one line per assistant step the session's record
/// kept: `messages` holds the session's own system prompt (if set) and the
/// conversation through that step -- the calls and their results as the
/// model saw them, scrubbed -- `tools` the definitions offered at it, and
/// `apogee` where it came from. Its last message is the completion, as
/// `train_peft.py` reads a chat line.
///
/// **A step is never a completion** when the person said `no` to its call,
/// when its call was `denied` or `unasked`, or when its call returned an
/// error. Each stays in the context of the steps after it.
///
/// **A preference pair** has `prompt` (the conversation before the rejected
/// step), `rejected` (that step) and `chosen` (the first assistant step after
/// the person's following turn, when that step was not itself refused).
/// Pairs come from the person's `no` alone here, and from `datasets review
/// --pair` -- never from the words of a reply.
///
/// **A session with no record** -- written before 61a, or one that never
/// offered a tool -- gives plain exchanges, never step records: its outcomes
/// and offered tools were never kept, and a denial's words are no outcome.
///
/// Pure: the sessions arrive as views and the known secrets as a closure.
namespace apogee::training {

/// What is exported (61a): named chats, or a collection -- a filter over the
/// store -- or every written, non-private chat.
struct ExportSelection {
    /// Chat ids or names. A `/private` one is refused, never skipped.
    std::vector<std::string> chats{};
    /// The collection's filter: backend, dates (the person is unused here).
    SessionFilter filter{};
    /// A task's chats (27h), by its id.
    std::string task{};
    bool all = false;

    /// Whether the selection names a collection by filter.
    [[nodiscard]] bool filtered() const noexcept {
        return !filter.backend.empty() || !filter.since.empty() || !filter.until.empty() ||
               !task.empty();
    }
};

/// What an export writes: step records, pairs, or both.
enum class ExportShape : std::uint8_t { Steps, Pairs, Both };

[[nodiscard]] std::optional<ExportShape> export_shape_from_string(std::string_view word) noexcept;
/// `steps`, `pairs`, `both`: what `--shape` takes.
[[nodiscard]] std::span<const std::string_view> export_shape_names() noexcept;

/// The most bytes one staged line may hold: a longer one is left out and
/// counted (`too_long`).
inline constexpr std::size_t kMostExportLineBytes = std::size_t{256} * 1024;

struct ExportResult {
    /// Why nothing was exported -- a selection that names nothing, an
    /// unknown or ambiguous chat, a `/private` one named -- or empty.
    std::string error;
    /// Step records and plain exchanges, one JSON line each.
    std::vector<std::string> steps;
    /// For each step record, the index in `steps` of the step `--pair` would
    /// pair it with: the first after the person's following turn. Unset for
    /// none.
    std::vector<std::optional<std::size_t>> pair_with;
    /// Preference pairs from the person's `no`, one JSON line each.
    std::vector<std::string> pairs;
    /// The chats exported, by id, in order.
    std::vector<std::string> chats;
    /// How many plain exchanges `steps` holds (sessions with no record).
    int plain = 0;
    /// What was left out, and why: `private`, `refused`, `denied`,
    /// `unasked`, `error`, `unrecorded`, `unpaired`, `too_long`.
    std::map<std::string, int> left_out;
    /// What the scrub did, over every session exported.
    ScrubCounts scrub;
};

/// The export of `selection` from `views`, scrubbed through `finder` and
/// `paths` (each session's own `cwd` laid over them). `shape` decides which
/// of `steps` and `pairs` are filled.
[[nodiscard]] ExportResult export_sessions(const std::vector<SessionView>& views,
                                           const ExportSelection& selection, ExportShape shape,
                                           const FindSecrets& finder, const ScrubPaths& paths);

/// A pair made in review (61a, `--pair N`): `step` is a staged step record
/// whose answer the person marks rejected, `chosen` the one it pairs with.
/// The pair's line, or empty when either is not a step record.
[[nodiscard]] std::string pair_from_steps(std::string_view step, std::string_view chosen);

}  // namespace apogee::training
