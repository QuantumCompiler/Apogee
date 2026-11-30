#include "releases/host.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "contracts/errors.h"
#include "platform/platform.h"

namespace apogee::releases {
namespace {

constexpr std::string_view kApi = "https://api.github.com/repos/";

/// Whether `tag` could be a tag at all: no separator, no `..`, nothing that
/// would leave a folder or a URL's path.
[[nodiscard]] bool plain_tag(std::string_view tag) {
    if (tag.empty() || tag.find("..") != std::string_view::npos) {
        return false;
    }
    return std::ranges::all_of(tag, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '.' || c == '-' || c == '_' || c == '+';
    });
}

[[nodiscard]] std::string missing_words(std::string_view tag) {
    return tag.empty() ? std::string{"no release is published yet"}
                       : "no release " + std::string{tag} + " is published";
}

[[nodiscard]] Lookup parsed_lookup(std::string_view document) {
    Lookup out;
    ParsedRelease parsed = parse_release(document);
    if (!parsed.release.has_value()) {
        out.outcome = LookupOutcome::Failed;
        out.error = parsed.error;
        return out;
    }
    out.outcome = LookupOutcome::Found;
    out.release = std::move(parsed.release);
    return out;
}

class GitHubHost final : public ReleaseHost {
public:
    GitHubHost(std::unique_ptr<backends::HttpTransport> transport, HostTimeouts timeouts)
        : client_(std::move(transport),
                  backends::RetryPolicy{.max_attempts = timeouts.attempts,
                                        .base_delay = std::chrono::milliseconds{500},
                                        .max_delay = std::chrono::milliseconds{4000},
                                        .honour_retry_after = false}),
          timeouts_(timeouts) {}

    Lookup lookup(std::string_view tag, const harness::CancellationToken& cancellation) override {
        if (!tag.empty() && !plain_tag(tag)) {
            return {.outcome = LookupOutcome::NoSuchRelease,
                    .release = std::nullopt,
                    .error = missing_words(tag),
                    .retry_at = std::nullopt};
        }
        backends::HttpRequest request;
        request.method = "GET";
        request.url = lookup_url(tag);
        request.headers = {{.name = "Accept", .value = "application/vnd.github+json"},
                           {.name = "X-GitHub-Api-Version", .value = "2022-11-28"},
                           {.name = "User-Agent", .value = "apogee-update"}};
        request.timeout = timeouts_.lookup;
        request.connect_timeout = timeouts_.connect;
        request.max_body_bytes = std::size_t{4} << 20U;
        backends::HttpResponse response;
        try {
            response = client_.send(request, {}, cancellation);
        } catch (const backends::HttpError& e) {
            return {.outcome = LookupOutcome::Unreachable,
                    .release = std::nullopt,
                    .error = std::string{"could not reach GitHub: "} + e.what(),
                    .retry_at = std::nullopt};
        } catch (const harness::CancelledError&) {
            return {.outcome = LookupOutcome::Failed,
                    .release = std::nullopt,
                    .error = "cancelled",
                    .retry_at = std::nullopt};
        }
        return read_lookup(response, tag, std::chrono::system_clock::now());
    }

    models::ByteSource download(const Release& /*release*/, const ReleaseAsset& asset,
                                const harness::CancellationToken& cancellation) override {
        const std::string url = asset.url;
        return [this, url, cancellation](const std::function<bool(std::string_view)>& write,
                                         std::string& error) {
            // HTTPS, github.com, this repository's releases -- or nothing sent.
            if (!url.starts_with(kDownloadPrefix) || url.find("..") != std::string::npos) {
                error = "refused: the release names its archive at " + url +
                        ", which is not one of " + std::string{kRepository} +
                        "'s release downloads";
                return false;
            }
            backends::HttpRequest request;
            request.method = "GET";
            request.url = url;
            request.headers = {{.name = "Accept", .value = "application/octet-stream"},
                               {.name = "User-Agent", .value = "apogee-update"}};
            request.timeout = std::chrono::seconds{0};
            request.connect_timeout = timeouts_.connect;
            request.follow_redirects = true;  // to GitHub's own storage
            backends::HttpResponse response;
            try {
                response = client_.send(
                    request, [&write](std::string_view chunk) { return write(chunk); },
                    cancellation);
            } catch (const backends::HttpError& e) {
                error = std::string{"the download failed: "} + e.what();
                return false;
            } catch (const harness::CancelledError&) {
                error = "cancelled";
                return false;
            }
            if (cancellation.stop_requested()) {
                error = "cancelled";
                return false;
            }
            if (!response.ok()) {
                error = "the download failed: GitHub answered " + std::to_string(response.status);
                return false;
            }
            return true;
        };
    }

private:
    backends::HttpClient client_;
    HostTimeouts timeouts_;
};

class FolderHost final : public ReleaseHost {
public:
    explicit FolderHost(std::filesystem::path folder) : folder_(std::move(folder)) {}

    Lookup lookup(std::string_view tag, const harness::CancellationToken& cancellation) override {
        if (cancellation.stop_requested()) {
            return {.outcome = LookupOutcome::Failed,
                    .release = std::nullopt,
                    .error = "cancelled",
                    .retry_at = std::nullopt};
        }
        if (!tag.empty() && !plain_tag(tag)) {
            return {.outcome = LookupOutcome::NoSuchRelease,
                    .release = std::nullopt,
                    .error = missing_words(tag),
                    .retry_at = std::nullopt};
        }
        const std::filesystem::path document =
            tag.empty() ? folder_ / "releases" / "latest"
                        : folder_ / "releases" / "tags" / platform::path_from_utf8(tag);
        std::ifstream in{document, std::ios::binary};
        if (!in) {
            return {.outcome = LookupOutcome::NoSuchRelease,
                    .release = std::nullopt,
                    .error = missing_words(tag),
                    .retry_at = std::nullopt};
        }
        const std::string text{std::istreambuf_iterator<char>{in},
                               std::istreambuf_iterator<char>{}};
        return parsed_lookup(text);
    }

    models::ByteSource download(const Release& release, const ReleaseAsset& asset,
                                const harness::CancellationToken& cancellation) override {
        const std::filesystem::path file = folder_ / "download" /
                                           platform::path_from_utf8(release.tag) /
                                           platform::path_from_utf8(asset.name);
        const bool plain = plain_tag(release.tag) && plain_tag(asset.name);
        return [file, plain, cancellation](const std::function<bool(std::string_view)>& write,
                                           std::string& error) {
            std::ifstream in{file, std::ios::binary};
            if (!plain || !in) {
                error = "the download failed: no " + file.filename().string() + " in the folder";
                return false;
            }
            std::vector<char> buffer(std::size_t{1} << 16U);
            while (in) {
                if (cancellation.stop_requested()) {
                    error = "cancelled";
                    return false;
                }
                in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                const auto got = static_cast<std::size_t>(in.gcount());
                if (got > 0 && !write(std::string_view{buffer.data(), got})) {
                    return false;
                }
            }
            return true;
        };
    }

private:
    std::filesystem::path folder_;
};

}  // namespace

std::string lookup_url(std::string_view tag) {
    std::string url = std::string{kApi} + std::string{kRepository} + "/releases/";
    return tag.empty() ? url + "latest" : url + "tags/" + std::string{tag};
}

Lookup read_lookup(const backends::HttpResponse& response, std::string_view tag,
                   std::chrono::system_clock::time_point now) {
    Lookup out;
    const bool spent = response.rate_limit_remaining == "0";
    if (response.status == 429 || ((response.status == 403) && spent)) {
        out.outcome = LookupOutcome::RateLimited;
        out.error = "GitHub's rate limit for unauthenticated requests is spent";
        std::int64_t reset = 0;
        const std::string& text = response.rate_limit_reset;
        if (const auto [end, error] =
                std::from_chars(text.data(), text.data() + text.size(), reset);
            !text.empty() && error == std::errc{} && end == text.data() + text.size()) {
            out.retry_at = std::chrono::system_clock::time_point{std::chrono::seconds{reset}};
        } else if (response.retry_after.has_value()) {
            out.retry_at =
                now + std::chrono::duration_cast<std::chrono::seconds>(*response.retry_after);
        }
        return out;
    }
    if (response.status == 404) {
        out.outcome = LookupOutcome::NoSuchRelease;
        out.error = missing_words(tag);
        return out;
    }
    if (!response.ok()) {
        out.outcome = LookupOutcome::Failed;
        out.error = "GitHub answered " + std::to_string(response.status);
        return out;
    }
    return parsed_lookup(response.body);
}

std::unique_ptr<ReleaseHost> github_host(std::unique_ptr<backends::HttpTransport> transport,
                                         HostTimeouts timeouts) {
    return std::make_unique<GitHubHost>(std::move(transport), timeouts);
}

std::unique_ptr<ReleaseHost> folder_host(std::filesystem::path folder) {
    return std::make_unique<FolderHost>(std::move(folder));
}

}  // namespace apogee::releases
