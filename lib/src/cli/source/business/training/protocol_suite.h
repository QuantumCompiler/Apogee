#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// The protocol eval's suite (61b): steps cut from 61a's step records, each
/// one decision a model made inside Apogee, and the reference -- what the
/// session did next.
///
/// **A step** is one line of a `*.protocol.jsonl` suite:
///
///     {"session": "<chat id>", "turn": 1, "step": 2,
///      "tools": [<the 60a definitions offered, as 61a's record holds them>],
///      "messages": [<the conversation up to the decision>],
///      "context": {"permission_mode": "...", "ask_offered": true,
///                  "denied": {"name": "...", "arguments": {...}} | null},
///      "reference": {"content": "...", "calls": [{"name": "...", "arguments": {...}}]}}
///
/// It is read from a 61a step record (`messages`, `tools`, `apogee`): the
/// record's last message is the reference, the messages before it the
/// context, and the call just denied -- the last tool result since the
/// person's last turn that carries the gate's refusal -- read from those
/// messages, since a denied step is never itself a 61a completion.
///
/// **The held-out split** keeps whole sessions out of a 61a dataset: a
/// session is held out by a stable hash of its id, so two runs split alike
/// and no session lands in both parts. Lines that are not step records (a
/// session with no record gives plain exchanges, and the mock trainer's
/// script line) stay in the training part.
///
/// Pure: files in, files out, no backend and no surface.
namespace apogee::training {

/// The suite the product ships (61b): `training/suites/apogee-protocol.jsonl`,
/// product text only, so any model can be measured with no personal data.
inline constexpr std::string_view kBundledProtocolSuite = "apogee-protocol";
/// What a held-out suite's file name ends with: `<name>.protocol.jsonl`.
inline constexpr std::string_view kProtocolSuiteSuffix = ".protocol";
/// The held-out share of a 61a dataset, by whole session.
inline constexpr double kDefaultHoldoutFraction = 0.1;
/// The fewest steps a held-out suite may hold: the bundled kits' floor.
inline constexpr int kMinProtocolSteps = 24;
/// The training part a split writes: `<name>-train`.
inline constexpr std::string_view kTrainPartSuffix = "-train";

/// One call, as a step's reference or context names it.
struct ProtocolCall {
    std::string name{};
    /// The arguments as a JSON value; a call whose arguments were not JSON
    /// keeps them as a string.
    nlohmann::json arguments = nlohmann::json::object();
};

struct ProtocolStep {
    /// The reference: the session's id, the turn and the step.
    std::string session{};
    int turn = 0;
    int step = 0;
    /// The definitions offered at that point, as 61a's record holds them
    /// (`{"type": "function", "function": {name, description, parameters}}`).
    nlohmann::json tools = nlohmann::json::array();
    /// The conversation up to the decision, OpenAI-style.
    nlohmann::json messages = nlohmann::json::array();
    std::string permission_mode{};
    bool ask_offered = false;
    /// The call just denied, if any.
    std::optional<ProtocolCall> denied{};
    /// What the session did next: content and/or calls.
    std::string reference_content{};
    std::vector<ProtocolCall> reference_calls{};

    /// `<session>#<turn>.<step>`, how a report names it.
    [[nodiscard]] std::string label() const;
    /// The offered tool's definition named `name`, or nullptr.
    [[nodiscard]] const nlohmann::json* offered(std::string_view name) const;
};

[[nodiscard]] nlohmann::json step_to_json(const ProtocolStep& step);
/// Throws std::runtime_error naming what is wrong.
[[nodiscard]] ProtocolStep step_from_json(const nlohmann::json& json);

/// Whether `line` is a suite step: an object with `messages` and a
/// `reference` object.
[[nodiscard]] bool is_protocol_step(const nlohmann::json& line) noexcept;

/// A 61a step record turned into a step; nullopt with `error` set when it is
/// not one (no `apogee.chat`, no messages, a last message that is not the
/// assistant's).
[[nodiscard]] std::optional<ProtocolStep> step_from_record(const nlohmann::json& record,
                                                           std::string& error);

/// A suite's text, one step per line: blank lines skipped; empty with
/// `error` naming the line when one is not a step.
[[nodiscard]] std::vector<ProtocolStep> parse_protocol_suite(std::string_view text,
                                                             std::string_view origin,
                                                             std::string& error);
[[nodiscard]] std::vector<ProtocolStep> read_protocol_suite(const std::filesystem::path& path,
                                                            std::string& error);
/// The steps as a suite's text.
[[nodiscard]] std::string protocol_suite_text(const std::vector<ProtocolStep>& steps);

/// Whether the file's first non-blank line is a suite step.
[[nodiscard]] bool looks_like_protocol_suite(const std::filesystem::path& path);
/// The same over a suite's text.
[[nodiscard]] bool looks_like_protocol_suite_text(std::string_view text);

/// Whether `session` is held out at `fraction`: the first eight bytes of its
/// SHA-256, read as a number, fall under `fraction` of the range.
[[nodiscard]] bool held_out(std::string_view session, double fraction);

struct HoldoutResult {
    /// Why nothing was split, or empty.
    std::string error{};
    /// The training part's lines, in the dataset's order.
    std::vector<std::string> training{};
    /// The held-out part, as steps.
    std::vector<ProtocolStep> held{};
    /// Sessions in each part.
    int training_sessions = 0;
    int held_sessions = 0;
};

/// The split of a 61a dataset's `lines` (61b): whole sessions held out by
/// `held_out`, the held-out part turned into steps, refused -- naming the
/// count -- below `kMinProtocolSteps`, and refused for a dataset in 61a's
/// `preference` shape, naming it.
[[nodiscard]] HoldoutResult holdout(const std::vector<std::string>& lines, double fraction);

}  // namespace apogee::training
