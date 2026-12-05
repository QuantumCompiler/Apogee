#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "platform/platform.h"

/// One rule for both scaffolds (CLI-M65, ADR 0002): before any file, every
/// path a create will write is measured against the platform's path limits
/// -- Windows' 259 characters for a file, its temporary sibling's suffix
/// included, and 247 for a folder -- so a name whose files this home cannot
/// hold is refused rather than half written. `create_agent` and
/// `create_mcp_server` each ask `path_fit_refusal`, and the HTTP twins reach
/// it through them.
namespace apogee::scaffold {

/// A path a scaffold will make: a file, written through
/// `harness::write_file_atomically` (so measured with its widest temporary
/// suffix), or a folder it creates.
struct PlannedPath {
    std::filesystem::path path;
    bool is_directory = false;
};

/// The one-line refusal for `name` when a path in `planned` passes `limits`,
/// else empty. It names the path that passes by most (the first of equals),
/// written absolute and as the platform spells it, its length, the limit, the
/// excess, and the longest name this home holds -- `name`'s length less the
/// excess, since each path holds the name once and a name is ASCII (the
/// sanitizer's rule), one byte to a UTF-16 unit:
///
///   <noun> '<name>' needs <path> (<n> characters with its temporary suffix),
///   <e> past the <limit> Windows holds a path to -- a name of at most <k>
///   bytes fits this home
///
/// A folder says "(<n> characters)" and "a directory to"; a home that holds
/// no name says "-- no <noun> fits this home".
[[nodiscard]] std::string path_fit_refusal(std::string_view noun, std::string_view name,
                                           const std::vector<PlannedPath>& planned,
                                           const platform::PathLimits& limits);

}  // namespace apogee::scaffold
