#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

/// How one model family writes reasoning and calls tools.
///
/// **Plain data on purpose.** The profiles themselves live in the backends
/// layer, which includes this header; declaring the shared shape here is what
/// lets the agent loop ask "how does this model behave?" without the harness
/// ever including backends. That is the layering seam, and it is a Core
/// constraint of this item, not a style preference: the obvious alternative is
/// an include cycle.
namespace apogee::harness {

struct ModelBehavior {
    /// Resolved profile id ("gemma4", "llama3", …), for diagnostics and
    /// session records. Empty when unknown.
    std::string profile;

    /// Literals that begin a tool call for this family.
    ///
    /// The streaming display uses these to decide whether a response is a tool
    /// call (suppressed) or prose (shown), so the list must stay in step with
    /// what the parser accepts: a marker missing here leaks raw markup to the
    /// user, one missing there silently drops the call.
    std::vector<std::string> tool_call_openers;

    /// Whether this family emits control-token tool calls in addition to, or
    /// instead of, an injected text protocol.
    bool native_tool_calls = false;
    /// The model ships no chat template (26r): almost always a base model,
    /// which continues text rather than answering and has no tool format. A
    /// fact read from the file, never a guess from its name -- the session
    /// still runs; the surfaces say so, and offer it no tools.
    bool base_model = false;

    /// Open/close wrappers this family puts private reasoning in. An empty
    /// vector on a KNOWN profile is a verified "this family emits none"; on an
    /// unknown profile it means "no information", and the caller should use
    /// its own defaults. `known()` is what distinguishes the two.
    std::vector<std::pair<std::string, std::string>> reasoning_tags;

    /// The reasoning this backend streams is already the vendor's own summary
    /// of it, not the chain of thought (43): Anthropic's thinking blocks,
    /// OpenAI's reasoning summary, Gemini's thought summaries, and the
    /// vendor CLIs that pass them on. Shown as it is, never summarised again.
    /// False -- the zero value -- for a local model's raw reasoning, and for
    /// a backend that does not say, whose reasoning a summary costs nothing to
    /// gist: the summary runs only on an unmetered member.
    bool reasoning_summarized = false;

    /// Whether a profile was resolved at all.
    ///
    /// **The zero value means unknown, and every consumer must treat unknown as
    /// PERMISSIVE** -- recognise every format it knows. An unrecognised backend
    /// is far more likely uncharacterised than genuinely featureless, and
    /// failing to recognise a tool call is the expensive direction: nothing
    /// dispatches, AND the raw markup is printed to the user as if it were the
    /// answer. Being too eager merely suppresses a line of text.
    [[nodiscard]] bool known() const noexcept {
        return !profile.empty();
    }

    [[nodiscard]] bool has_opener(std::string_view candidate) const noexcept;
};

/// The repositories a base model's instruction-tuned release is most often
/// published as, by name alone (APG-28): `<repo>-it` (Google's naming), then
/// `<repo>-Instruct`. A suggestion's candidates, never a fact: whether one
/// exists is the hub's to say (`models::find_instruct_release`). Empty for an
/// empty `repo`.
[[nodiscard]] std::vector<std::string> instruct_release_candidates(std::string_view repo);

/// What a base (pretrained) model is, in the one wording every surface says
/// it in (APG-28): the pull's and the conversion's note, `config scan
/// --register`, `models info`, llama.cpp's warning and the MLX driver's
/// refusal -- and what a later surface that meets one (`train eval`, APG-42)
/// says. A clause a caller completes: "<what> is " + this, or "… so it is " +
/// this. Read from the files, never a name: the caller has already found no
/// chat template.
///
/// The instruction-tuned release it names: `release`, when the hub said it
/// exists; else `repo`'s candidates as a guess ("perhaps …"); else the
/// naming in general.
[[nodiscard]] std::string base_model_words(std::string_view repo = {},
                                           std::string_view release = {});

}  // namespace apogee::harness
