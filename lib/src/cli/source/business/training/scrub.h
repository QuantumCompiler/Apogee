#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

/// The scrub (61a): what a session's text becomes before the first byte of
/// it is staged or written into a dataset -- the export, `datasets create
/// --from sessions` and the cycle's `sessions` source alike, one function.
///
/// **Pure.** The known secrets arrive as a closure (`FindSecrets`, built in
/// `secrets/` from the one resolver's rungs and the admin token, holding
/// digests alone), so this package never includes `secrets/`, never holds a
/// key, and gives back text in which none can remain.
namespace apogee::training {

/// Where each known secret sits in a text: a position and a length in bytes,
/// in order. Never the secret.
using FindSecrets =
    std::function<std::vector<std::pair<std::size_t, std::size_t>>(std::string_view text)>;

/// What the paths table rewrites. Empty fields rewrite nothing.
struct ScrubPaths {
    /// The home folder, which becomes `~`.
    std::string home{};
    /// The account's name, which becomes `<user>` where it is a path's
    /// segment (`/Users/<user>/`) or names a login (`<user>@host`).
    std::string user{};
    /// The machine's name -- and, for a dotted one, its first label -- which
    /// becomes `<host>` wherever it stands as a word.
    std::string host{};
    /// An ACP chat's folder (56c), which becomes `.`.
    std::string cwd{};
};

/// What the scrub did, by kind.
struct ScrubCounts {
    /// Known secrets, found by the finder.
    int secret = 0;
    /// Known shapes: provider key prefixes, private-key blocks, bearer
    /// headers, `KEY=`/`TOKEN=` lines.
    int pattern = 0;
    /// Paths, user and host names rewritten.
    int path = 0;
    /// Whole results withheld: a read of a file named like a credential.
    int withheld = 0;
    /// Absolute paths the table could not rewrite: kept, and listed for the
    /// review -- never silently dropped. Each once, in the order first seen.
    std::vector<std::string> unrewritten{};

    void add(const ScrubCounts& other);
};

struct Scrubbed {
    std::string text;
    ScrubCounts counts;
};

/// The replacements, as they read in what is staged.
inline constexpr std::string_view kSecretMark = "[secret]";
inline constexpr std::string_view kUserMark = "<user>";
inline constexpr std::string_view kHostMark = "<host>";

/// `text` scrubbed: the known secrets, then the known shapes, then the paths
/// table, each replacement taking whole characters -- valid UTF-8 in is valid
/// UTF-8 out. A null `finder` finds nothing known; the patterns and the
/// paths still run.
[[nodiscard]] Scrubbed scrub(std::string_view text, const FindSecrets& finder,
                             const ScrubPaths& paths);

/// Whether a file `path` names looks like a credential (61a): `.env` and
/// `.env.*`, `*.pem`, `*.key`, `id_*`, `credentials*`, or anything under a
/// `secrets` folder. A read of one has its whole result withheld.
[[nodiscard]] bool credential_file(std::string_view path);

/// `[withheld: <name>]`: what a withheld result reads as, `name` the file's
/// own name.
[[nodiscard]] std::string withheld_mark(std::string_view path);

}  // namespace apogee::training
