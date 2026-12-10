#include "contracts/behavior.h"

#include <algorithm>

namespace apogee::harness {

bool ModelBehavior::has_opener(std::string_view candidate) const noexcept {
    return std::ranges::any_of(tool_call_openers,
                               [candidate](const std::string& o) { return o == candidate; });
}

std::vector<std::string> instruct_release_candidates(std::string_view repo) {
    if (repo.empty()) {
        return {};
    }
    return {std::string{repo} + "-it", std::string{repo} + "-Instruct"};
}

std::string base_model_words(std::string_view repo, std::string_view release) {
    std::string words =
        "a base (pretrained) model: it continues text and has no chat format, so it cannot hold "
        "a conversation or use tools -- for chat, use its instruction-tuned release";
    if (!release.empty()) {
        return words + ", " + std::string{release};
    }
    if (const std::vector<std::string> candidates = instruct_release_candidates(repo);
        !candidates.empty()) {
        return words + ", perhaps " + candidates.front() + " or " + candidates.back();
    }
    return words + " (usually named '-it' or '-Instruct')";
}

}  // namespace apogee::harness
