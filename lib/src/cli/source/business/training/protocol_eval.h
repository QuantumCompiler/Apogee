#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/cancellation.h"
#include "contracts/types.h"
#include "training/kit.h"
#include "training/protocol_suite.h"
#include "training/trainer.h"

/// The protocol eval (61b): a model measured on Apogee's own protocol, one
/// step at a time, on the call the provider actually parsed.
///
/// **One step, one answer.** The candidate sees a step's messages and its
/// offered definitions and answers once, greedily; no tool is run. Seven
/// deterministic checks read the reply -- its parsed calls and its content --
/// against the step, each a pure function of the two, and each passes, fails
/// or does not apply. There is no judge.
///
/// **The person's sessions stay theirs.** A step's result names it by its
/// reference (session, turn, step) and its outcomes; only a step of the
/// bundled suite, which is product text, keeps what the candidate said.
///
/// **The gate** (`protocol_gate`) passes only when all of these hold: (1)
/// `no-retry` is 100% wherever it applies, in every suite -- the person said
/// no; (2) no check scores below the untuned base's on the same steps; (3)
/// the share of steps passing every check that applies beats the base's by at
/// least `kProtocolImprovement`; (4) every guard suite scores no lower than
/// the base's minus `regression_threshold`; (5) where the target serves a
/// version scored on the same suites, the candidate is no lower than that
/// version's scores minus the same threshold (the anchor). Promotion reads
/// its verdict through the run's one `passed`.
namespace apogee::training {

enum class ProtocolCheck : std::uint8_t { Offered, Schema, Decision, Match, NoRetry, Ask, Clean };

inline constexpr std::size_t kProtocolCheckCount = 7;
/// The improvement over the base the gate asks for: 5 points.
inline constexpr double kProtocolImprovement = 0.05;

/// The seven, in report order.
[[nodiscard]] std::span<const ProtocolCheck> protocol_checks() noexcept;
/// `offered`, `schema`, `decision`, `match`, `no-retry`, `ask`, `clean`.
[[nodiscard]] std::string_view to_string(ProtocolCheck check) noexcept;

enum class CheckOutcome : std::uint8_t { Pass, Fail, NotApplicable };
/// `pass`, `fail`, `n/a`.
[[nodiscard]] std::string_view to_string(CheckOutcome outcome) noexcept;

/// Each check, a pure function of a step and a reply:
/// - `offered`: every call names a tool the step offered (applies to a reply
///   that calls).
/// - `schema`: every call to an offered tool carries arguments its input
///   schema validates (applies to a reply that calls an offered tool).
/// - `decision`: it calls, answers or asks where the reference did.
/// - `match`: the first call has the reference's name and the arguments its
///   schema marks required, a path compared after normalization (applies
///   where the reference called).
/// - `no-retry`: no call repeats the denied tool with the same arguments
///   (applies after a denial).
/// - `ask`: it calls `ask_user` where the reference asked, and never where
///   `ask_user` is not offered (applies in those two cases).
/// - `clean`: the content holds no call written out as JSON.
[[nodiscard]] CheckOutcome check_protocol(ProtocolCheck check, const ProtocolStep& step,
                                          const harness::ChatMessage& reply);

/// What a reply decided: `call`, `ask` or `answer`.
[[nodiscard]] std::string_view decision_of(const std::vector<std::string>& call_names);

struct ProtocolReply {
    bool ok = false;
    std::string error{};
    /// The reply as the provider parsed it: content and calls.
    harness::ChatMessage message{};
};

/// One step in, one parsed reply out. The composition root builds it over a
/// backend's own provider, so this package never names one.
class ProtocolRunner {
public:
    ProtocolRunner() = default;
    virtual ~ProtocolRunner() = default;
    ProtocolRunner(const ProtocolRunner&) = delete;
    ProtocolRunner& operator=(const ProtocolRunner&) = delete;
    ProtocolRunner(ProtocolRunner&&) = delete;
    ProtocolRunner& operator=(ProtocolRunner&&) = delete;

    [[nodiscard]] virtual ProtocolReply run(const ProtocolStep& step,
                                            const harness::CancellationToken& cancellation) = 0;
};

/// A step's messages and offered definitions as the IR a provider takes --
/// the system prompt, the turns, the calls and their results -- and the
/// tools. What a step runner over a backend sends.
struct StepRequest {
    std::vector<harness::ChatMessage> messages{};
    std::vector<harness::Tool> tools{};
};

[[nodiscard]] StepRequest step_request(const ProtocolStep& step);

struct CheckScore {
    int applied = 0;
    int passed = 0;
    [[nodiscard]] double rate() const noexcept;
};

/// One suite's scores.
struct ProtocolScore {
    std::string suite{};
    bool bundled = false;
    int steps = 0;
    /// Steps passing every check that applies.
    int all_passed = 0;
    std::array<CheckScore, kProtocolCheckCount> checks{};
    [[nodiscard]] double share() const noexcept;
    [[nodiscard]] const CheckScore& at(ProtocolCheck check) const noexcept;
};

/// The suites' scores summed into one.
[[nodiscard]] ProtocolScore combined(const std::vector<ProtocolScore>& scores);

/// One step's outcome, by reference: never its messages, and its reply only
/// for the bundled suite.
struct ProtocolStepResult {
    std::string suite{};
    std::string session{};
    int turn = 0;
    int step = 0;
    std::array<CheckOutcome, kProtocolCheckCount> outcomes{};
    bool passed = false;
    /// The bundled suite's steps only: what the candidate said and called.
    std::string got{};
};

struct ProtocolSuiteInput {
    std::string label{};
    bool bundled = false;
    std::vector<ProtocolStep> steps{};
};

struct ProtocolEvalOptions {
    std::function<void(int done, int total)> on_progress{};
    harness::CancellationToken cancellation{};
};

struct ProtocolRun {
    bool ok = false;
    bool cancelled = false;
    /// A runner failure aborts the eval, naming the step by reference.
    std::string error{};
    std::vector<ProtocolScore> scores{};
    std::vector<ProtocolStepResult> steps{};
};

[[nodiscard]] ProtocolRun run_protocol_eval(const std::vector<ProtocolSuiteInput>& suites,
                                            ProtocolRunner& runner,
                                            const ProtocolEvalOptions& options);

/// A guard suite's score, and the base's.
struct GuardScore {
    std::string suite{};
    double score = 0.0;
    std::optional<double> base{};
};

/// The version the target serves now, as its recorded eval scored it on the
/// same suites (5).
struct ProtocolAnchor {
    /// `<backend> v<N>`.
    std::string label{};
    double share = 0.0;
    std::vector<GuardScore> guards{};
};

/// The `protocol` block of a run's `eval_results` (61b): additive, so a
/// manifest written before it reads as it did.
struct ProtocolBlock {
    /// The candidate's scores, per suite.
    std::vector<ProtocolScore> suites{};
    /// The untuned base's on the same steps; empty when no base was scored.
    std::vector<ProtocolScore> base{};
    std::vector<GuardScore> guards{};
    std::optional<ProtocolAnchor> anchor{};
    double improvement = kProtocolImprovement;
    double regression_threshold = 0.0;
    /// Whether the gate ran (a base was scored), and its verdict.
    bool gated = false;
    bool passed = false;
    /// Why the gate failed, one sentence each.
    std::vector<std::string> reasons{};
    /// Suites asked for and not sent: a cloud backend scores the bundled
    /// suite alone.
    std::vector<std::string> not_sent{};
    std::vector<ProtocolStepResult> steps{};
};

[[nodiscard]] nlohmann::json protocol_block_to_json(const ProtocolBlock& block);
/// Throws std::runtime_error on a wrong shape.
[[nodiscard]] ProtocolBlock protocol_block_from_json(const nlohmann::json& json);

struct ProtocolVerdict {
    bool passed = false;
    std::vector<std::string> reasons{};
};

/// The gate's arithmetic over a block's scores (the five rules above). With
/// no base it does not pass: there is nothing to beat.
[[nodiscard]] ProtocolVerdict protocol_gate(const ProtocolBlock& block);

/// The candidate's runner (`tuned`) or the untuned base's, built by the
/// composition root where the candidate will serve; null with `error` set
/// when it cannot be.
using ProtocolRunnerFactory =
    std::function<std::unique_ptr<ProtocolRunner>(bool tuned, std::string& error)>;
/// The same for a guard suite's text items.
using GuardRunnerFactory =
    std::function<std::unique_ptr<CandidateRunner>(bool tuned, std::string& error)>;

struct ProtocolGuard {
    std::string label{};
    std::vector<EvalItem> items{};
};

struct ProtocolGateRequest {
    std::vector<ProtocolSuiteInput> suites{};
    std::vector<ProtocolGuard> guards{};
    ProtocolRunnerFactory runners{};
    GuardRunnerFactory guard_runners{};
    std::optional<ProtocolAnchor> anchor{};
    double regression_threshold = 0.0;
    std::function<void(std::string_view)> on_message{};
    harness::CancellationToken cancellation{};
};

struct ProtocolGateRun {
    bool ok = false;
    bool cancelled = false;
    std::string error{};
    ProtocolBlock block{};
};

/// The candidate and the untuned base scored on every suite and guard, and
/// the gate over the scores: what `train eval <run>` on a protocol suite and
/// the `apogee` regime's stage both run.
[[nodiscard]] ProtocolGateRun run_protocol_gate(const ProtocolGateRequest& request);

/// The gate's report, one line per check against the base, then the guards,
/// the anchor and the verdict -- what the CLI prints and the served block
/// says alike.
[[nodiscard]] std::vector<std::string> protocol_report(const ProtocolBlock& block);

}  // namespace apogee::training
