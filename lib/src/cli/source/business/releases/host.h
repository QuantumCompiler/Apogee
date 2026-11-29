#pragma once

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "contracts/cancellation.h"
#include "models/acquire.h"
#include "releases/release.h"
#include "transport/http_client.h"

/// Where releases are looked up and downloaded from (64a): GitHub's
/// unauthenticated API in a real run, and an injected stand-in in every test.
///
/// **No secret is read.** The lookup sends no token, no `gh` login and no
/// credential file: it is the anonymous API, at its anonymous rate limit,
/// and a refusal for that limit says when to try again. It sends nothing of
/// the person's -- the request is the release document's URL and a generic
/// user agent.
///
/// **HTTPS only.** The host reads `https://api.github.com`, and an asset is
/// downloaded only from `kDownloadPrefix`; a document pointing anywhere else
/// is refused before a byte moves. There is no unchecked fallback.
namespace apogee::releases {

/// How a lookup came out.
enum class LookupOutcome : std::uint8_t {
    /// A release, in `release`.
    Found,
    /// No such release: the tag asked for does not exist, or nothing is
    /// published yet.
    NoSuchRelease,
    /// GitHub's rate limit for the anonymous API: `retry_at` says when it
    /// lifts, when GitHub said.
    RateLimited,
    /// GitHub could not be reached: no network, DNS, TLS.
    Unreachable,
    /// Any other answer, said in `error`.
    Failed,
};

struct Lookup {
    LookupOutcome outcome = LookupOutcome::Failed;
    std::optional<Release> release{};
    /// Plain words for anything but `Found`.
    std::string error{};
    /// When a rate limit lifts, when GitHub said.
    std::optional<std::chrono::system_clock::time_point> retry_at{};
};

/// A release host: the document for a tag (or the latest), and an asset's
/// bytes.
class ReleaseHost {
public:
    ReleaseHost() = default;
    virtual ~ReleaseHost() = default;
    ReleaseHost(const ReleaseHost&) = delete;
    ReleaseHost& operator=(const ReleaseHost&) = delete;
    ReleaseHost(ReleaseHost&&) = delete;
    ReleaseHost& operator=(ReleaseHost&&) = delete;

    /// The release `tag` names, or the latest when `tag` is empty.
    [[nodiscard]] virtual Lookup lookup(std::string_view tag,
                                        const harness::CancellationToken& cancellation) = 0;

    /// The bytes of `asset` of `release`, for `models::acquire_file`'s
    /// ladder: streamed into staging, then checked against the digest.
    [[nodiscard]] virtual models::ByteSource download(
        const Release& release, const ReleaseAsset& asset,
        const harness::CancellationToken& cancellation) = 0;
};

/// The release API's URL for `tag`, or for the latest when it is empty.
[[nodiscard]] std::string lookup_url(std::string_view tag);

/// How a lookup's HTTP answer reads: a 200's document, a 404's missing
/// release, a 403 or 429 with `x-ratelimit-remaining: 0` (or a 429 at all)
/// a rate limit -- lifting at `x-ratelimit-reset`, else after `retry-after`
/// from `now` -- and anything else a failure naming the status.
[[nodiscard]] Lookup read_lookup(const backends::HttpResponse& response, std::string_view tag,
                                 std::chrono::system_clock::time_point now);

/// How long a host waits.
struct HostTimeouts {
    /// The lookup, whole.
    std::chrono::seconds lookup{30};
    std::chrono::seconds connect{15};
    /// Attempts at the lookup (`RetryPolicy::max_attempts`).
    int attempts = 2;
};

/// GitHub's release API over `transport` -- `CurlTransport` in a real run.
[[nodiscard]] std::unique_ptr<ReleaseHost> github_host(
    std::unique_ptr<backends::HttpTransport> transport, HostTimeouts timeouts = {});

/// A folder standing in for the host, laid out as the API's paths are:
/// `<folder>/releases/latest` and `<folder>/releases/tags/<tag>` hold the
/// documents, and `<folder>/download/<tag>/<asset>` the archives. No network
/// at all -- the install-parity gate's host (`update --release-folder`,
/// hidden), and nothing a person types.
[[nodiscard]] std::unique_ptr<ReleaseHost> folder_host(std::filesystem::path folder);

}  // namespace apogee::releases
