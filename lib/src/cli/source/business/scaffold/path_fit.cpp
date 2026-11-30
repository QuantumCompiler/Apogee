#include "scaffold/path_fit.h"

#include <cstddef>
#include <system_error>

#include "contracts/config_edit.h"

namespace apogee::scaffold {

std::string path_fit_refusal(std::string_view noun, std::string_view name,
                             const std::vector<PlannedPath>& planned,
                             const platform::PathLimits& limits) {
    std::filesystem::path worst_path;
    bool worst_is_directory = false;
    std::size_t worst_excess = 0;
    for (const PlannedPath& candidate : planned) {
        // Measured as Windows resolves it: absolute, its own separators.
        std::error_code code;
        std::filesystem::path measured = std::filesystem::absolute(candidate.path, code);
        if (code) {
            measured = candidate.path;
        }
        measured.make_preferred();
        const std::size_t appended = candidate.is_directory ? 0 : harness::kAtomicTempSuffixMax;
        const std::size_t excess =
            platform::path_length_excess(measured, candidate.is_directory, limits, appended);
        if (excess > worst_excess) {
            worst_is_directory = candidate.is_directory;
            worst_path = measured;
            worst_excess = excess;
        }
    }
    if (worst_excess == 0) {
        return {};
    }
    const std::size_t length = platform::utf16_length(worst_path) +
                               (worst_is_directory ? 0 : harness::kAtomicTempSuffixMax);
    const std::size_t limit = worst_is_directory ? limits.directory : limits.file;
    std::string words = std::string{noun} + " '" + std::string{name} + "' needs " +
                        worst_path.string() + " (" + std::to_string(length) + " characters" +
                        (worst_is_directory ? "" : " with its temporary suffix") + "), " +
                        std::to_string(worst_excess) + " past the " + std::to_string(limit) +
                        " Windows holds a " + (worst_is_directory ? "directory" : "path") +
                        " to -- ";
    if (worst_excess >= name.size()) {
        return words + "no " + std::string{noun} + " fits this home";
    }
    return words + "a name of at most " + std::to_string(name.size() - worst_excess) +
           " bytes fits this home";
}

}  // namespace apogee::scaffold
