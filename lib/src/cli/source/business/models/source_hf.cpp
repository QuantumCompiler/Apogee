#include "models/source_hf.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <functional>

#include "contracts/behavior.h"
#include "contracts/errors.h"
#include "contracts/suggested_command.h"
#include "modelstore/pipeline_info.h"

namespace apogee::models {
namespace {

constexpr std::string_view kApiBase = "https://huggingface.co";

[[nodiscard]] std::vector<backends::HttpHeader> headers_for(std::string_view token) {
    std::vector<backends::HttpHeader> headers;
    if (!token.empty()) {
        // Read at the point of use, sent, and never written anywhere. There is
        // no token store in Apogee and this item does not add one.
        headers.push_back({.name = "Authorization", .value = "Bearer " + std::string{token}});
    }
    return headers;
}

}  // namespace

std::string hf_token(std::string_view configured) {
    if (!configured.empty()) {
        return std::string{configured};
    }
    for (const char* name : {"HF_TOKEN", "HUGGING_FACE_HUB_TOKEN"}) {
        if (const char* value = std::getenv(name); value != nullptr && *value != '\0') {
            return std::string{value};
        }
    }
    return {};
}

std::string hf_download_url(const HfRef& ref) {
    return hf_download_url(ref, HfRepoKind::Model);
}

std::string hf_download_url(const HfRef& ref, HfRepoKind kind) {
    const std::string revision = ref.revision.empty() ? "main" : ref.revision;
    const std::string prefix = kind == HfRepoKind::Dataset ? "/datasets/" : "/";
    return std::string{kApiBase} + prefix + ref.repo_id() + "/resolve/" + revision + "/" + ref.file;
}

HfTree list_repo_tree(backends::HttpClient& client, const HfRef& ref, HfRepoKind kind,
                      std::string_view token, const harness::CancellationToken& cancellation) {
    HfTree tree;
    const std::string revision = ref.revision.empty() ? "main" : ref.revision;
    backends::HttpRequest request;
    request.method = "GET";
    request.url = std::string{kApiBase} +
                  (kind == HfRepoKind::Dataset ? "/api/datasets/" : "/api/models/") +
                  ref.repo_id() + "/tree/" + revision + "?recursive=true";
    request.headers = headers_for(token);
    request.timeout = std::chrono::seconds{60};

    backends::HttpResponse response;
    try {
        response = client.send(request, {}, cancellation);
    } catch (const backends::HttpError& e) {
        tree.error = std::string{"could not reach Hugging Face: "} + e.what();
        return tree;
    }
    if (response.status == 401 || response.status == 403) {
        tree.error = "cannot read '" + ref.repo_id() +
                     "'. Check the spelling; if it is correct, the repository is gated or "
                     "private -- accept its licence on huggingface.co and set HF_TOKEN";
        return tree;
    }
    if (response.status == 404) {
        tree.error =
            "no such repository or revision: '" + ref.repo_id() + "' at '" + revision + "'";
        return tree;
    }
    if (!response.ok()) {
        tree.error = "Hugging Face returned status " + std::to_string(response.status);
        return tree;
    }
    const nlohmann::json root = nlohmann::json::parse(response.body, nullptr, false);
    if (root.is_discarded() || !root.is_array()) {
        tree.error = "Hugging Face returned something that is not a file listing";
        return tree;
    }
    for (const nlohmann::json& item : root) {
        if (!item.is_object() || item.value("type", std::string{}) != "file") {
            continue;
        }
        HfFile file;
        file.path = item.value("path", std::string{});
        if (file.path.empty()) {
            continue;
        }
        if (const auto size = item.find("size"); size != item.end() && size->is_number_integer()) {
            file.size = size->get<std::int64_t>();
        }
        if (const auto lfs = item.find("lfs"); lfs != item.end() && lfs->is_object()) {
            // The LFS oid IS the sha256 of the bytes; the plain oid is a git
            // blob hash, which is not, so it is deliberately not read.
            file.sha256 = lfs->value("oid", std::string{});
            if (const auto size = lfs->find("size");
                size != lfs->end() && size->is_number_integer()) {
                file.size = size->get<std::int64_t>();
            }
        }
        tree.files.push_back(std::move(file));
    }
    tree.ok = true;
    return tree;
}

bool snapshot_wanted(std::string_view path) noexcept {
    const std::size_t slash = path.rfind('/');
    const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    if (name.empty() || name.front() == '.') {
        return false;
    }
    for (const std::string_view suffix :
         {".safetensors", ".json", ".model", ".txt", ".py", ".tiktoken", ".jinja"}) {
        if (name.ends_with(suffix)) {
            return name != "README.md";
        }
    }
    return false;
}

bool root_checkpoint(std::string_view path) noexcept {
    return path.ends_with(".pth") && path.find('/') == std::string_view::npos;
}

HfWanLayout read_wan_layout(backends::HttpClient& client, const HfRef& ref,
                            const std::vector<HfFile>& tree, std::string_view token,
                            const harness::CancellationToken& cancellation) {
    HfWanLayout out;
    const bool config =
        std::ranges::any_of(tree, [](const HfFile& file) { return file.path == "config.json"; });
    const bool checkpoints =
        std::ranges::any_of(tree, [](const HfFile& file) { return root_checkpoint(file.path); });
    if (!config || !checkpoints) {
        out.ok = true;
        return out;
    }
    const HfText text =
        fetch_repo_text(client, ref, HfRepoKind::Model, "config.json", token, cancellation);
    if (!text.ok) {
        out.error = text.error;
        return out;
    }
    out.class_name = wan_transformer_class(text.text);
    out.ok = true;
    return out;
}

std::vector<HfFile> snapshot_files(const std::vector<HfFile>& tree, bool wan_layout) {
    std::vector<HfFile> out;
    for (const HfFile& file : tree) {
        if (snapshot_wanted(file.path) || (wan_layout && root_checkpoint(file.path))) {
            out.push_back(file);
        }
    }
    return out;
}

std::vector<HfFile> snapshot_gaps(const Snapshot& record, const std::vector<HfFile>& wanted) {
    std::vector<HfFile> out;
    for (const HfFile& file : wanted) {
        if (std::ranges::find(record.files, file.path, &SnapshotFile::path) == record.files.end()) {
            out.push_back(file);
        }
    }
    return out;
}

std::vector<HfFile> pipeline_wanted(const std::vector<HfFile>& tree,
                                    const std::vector<std::string>& components) {
    const auto parent = [](std::string_view path) {
        const std::size_t slash = path.rfind('/');
        return slash == std::string_view::npos ? std::string{} : std::string{path.substr(0, slash)};
    };
    const auto name_of = [](std::string_view path) {
        const std::size_t slash = path.rfind('/');
        return slash == std::string_view::npos ? path : path.substr(slash + 1);
    };
    // The directories holding plain weights: a variant beside them is a copy.
    std::vector<std::string> plain;
    for (const HfFile& file : tree) {
        if (file.path.ends_with(".safetensors") && weights_variant(name_of(file.path)).empty()) {
            plain.push_back(parent(file.path));
        }
    }
    std::vector<HfFile> out;
    for (const HfFile& file : tree) {
        if (file.path == kModelIndex) {
            out.push_back(file);
            continue;
        }
        const std::size_t slash = file.path.find('/');
        if (slash == std::string::npos || !snapshot_wanted(file.path) ||
            std::ranges::find(components, file.path.substr(0, slash)) == components.end()) {
            continue;
        }
        if (!weights_variant(name_of(file.path)).empty() &&
            std::ranges::find(plain, parent(file.path)) != plain.end()) {
            continue;
        }
        out.push_back(file);
    }
    return out;
}

std::vector<HfFile> voice_wanted(const std::vector<HfFile>& tree) {
    std::vector<HfFile> out;
    for (const HfFile& file : tree) {
        const bool root = file.path.find('/') == std::string::npos;
        const bool pack = file.path.starts_with("voices/") && file.path.ends_with(".pt") &&
                          file.path.find('/', 7) == std::string::npos;
        if ((root && (file.path == "config.json" || file.path.ends_with(".pth"))) || pack) {
            out.push_back(file);
        }
    }
    return out;
}

HfText fetch_repo_text(backends::HttpClient& client, const HfRef& ref, HfRepoKind kind,
                       std::string_view path, std::string_view token,
                       const harness::CancellationToken& cancellation, std::size_t limit) {
    HfText out;
    HfRef file = ref;
    file.file = std::string{path};
    backends::HttpRequest request;
    request.method = "GET";
    request.url = hf_download_url(file, kind);
    request.headers = headers_for(token);
    request.timeout = std::chrono::seconds{60};
    backends::HttpResponse response;
    try {
        response = client.send(request, {}, cancellation);
    } catch (const backends::HttpError& e) {
        out.error = std::string{"could not reach Hugging Face: "} + e.what();
        return out;
    }
    if (!response.ok()) {
        out.error = "could not read " + std::string{path} + " from '" + ref.repo_id() +
                    "' (Hugging Face returned status " + std::to_string(response.status) + ")";
        return out;
    }
    if (response.body.size() > limit) {
        out.error = std::string{path} + " in '" + ref.repo_id() + "' is larger than " +
                    std::to_string(limit) + " bytes -- not the small file it should be";
        return out;
    }
    out.text = std::move(response.body);
    out.ok = true;
    return out;
}

std::string find_instruct_release(backends::HttpClient& client, const HfRef& ref,
                                  std::string_view token,
                                  const harness::CancellationToken& cancellation) {
    for (const std::string& candidate : harness::instruct_release_candidates(ref.repo)) {
        const HfRef sibling{.owner = ref.owner, .repo = candidate};
        if (fetch_repo_text(client, sibling, HfRepoKind::Model, "config.json", token, cancellation)
                .ok) {
            return sibling.repo_id();
        }
    }
    return {};
}

bool dataset_file_wanted(std::string_view path) noexcept {
    const std::size_t slash = path.rfind('/');
    const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    if (name.empty() || name.front() == '.') {
        return false;
    }
    for (const std::string_view suffix :
         {".parquet", ".jsonl", ".json", ".csv", ".arrow", ".txt"}) {
        if (name.ends_with(suffix)) {
            return name != "README.md";
        }
    }
    return false;
}

HfListing list_gguf_files(backends::HttpClient& client, const HfRef& ref, std::string_view token,
                          const harness::CancellationToken& cancellation) {
    HfListing listing;

    backends::HttpRequest request;
    request.method = "GET";
    request.url = std::string{kApiBase} + "/api/models/" + ref.repo_id();
    if (!ref.revision.empty()) {
        request.url += "/revision/" + ref.revision;
    }
    request.headers = headers_for(token);
    request.timeout = std::chrono::seconds{60};

    backends::HttpResponse response;
    try {
        response = client.send(request, {}, cancellation);
    } catch (const backends::HttpError& e) {
        listing.error = std::string{"could not reach Hugging Face: "} + e.what();
        return listing;
    }

    if (response.status == 401 || response.status == 403) {
        // Hugging Face answers 401 for a repository that does not exist as well
        // as for one that is gated -- it will not leak which. Asserting "gated"
        // here sends someone with a typo hunting for a licence to accept, so
        // the message names both possibilities in the order they occur.
        listing.error = "cannot read '" + ref.repo_id() +
                        "'. Check the spelling; if it is correct, the repository is gated or "
                        "private -- accept its licence on huggingface.co and set HF_TOKEN";
        return listing;
    }
    if (response.status == 404) {
        listing.error = "no such repository: '" + ref.repo_id() + "'";
        return listing;
    }
    if (!response.ok()) {
        listing.error = "Hugging Face returned status " + std::to_string(response.status);
        return listing;
    }

    const nlohmann::json root = nlohmann::json::parse(response.body, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        listing.error = "Hugging Face returned something that is not a repository description";
        return listing;
    }

    listing.library_name = root.value("library_name", std::string{});
    if (const auto tags = root.find("tags"); tags != root.end() && tags->is_array()) {
        for (const nlohmann::json& tag : *tags) {
            if (tag.is_string()) {
                listing.tags.push_back(tag.get<std::string>());
            }
        }
    }
    if (const auto siblings = root.find("siblings");
        siblings != root.end() && siblings->is_array()) {
        for (const nlohmann::json& sibling : *siblings) {
            if (!sibling.is_object()) {
                continue;
            }
            const std::string name = sibling.value("rfilename", std::string{});
            if (name == kModelIndex) {
                listing.has_model_index = true;
            }
            listing.has_root_config = listing.has_root_config || name == "config.json";
            listing.has_root_checkpoint = listing.has_root_checkpoint || root_checkpoint(name);
            listing.has_voice_packs =
                listing.has_voice_packs || (name.starts_with("voices/") && name.ends_with(".pt"));
            if (name.size() > 5 && name.ends_with(".gguf")) {
                listing.gguf_files.push_back(name);
            } else if (name.ends_with(".safetensors")) {
                // Noticed here so the GGUF refusal can name the next step;
                // downloaded whole by `models pull --safetensors`.
                listing.has_safetensors = true;
                listing.safetensors_files.push_back(name);
            }
        }
    }
    listing.ok = true;
    return listing;
}

bool HfListing::mlx() const {
    return has_safetensors &&
           (library_name == "mlx" || std::ranges::find(tags, "mlx") != tags.end());
}

bool resolve_file(backends::HttpClient& client, HfRef& ref, std::string_view token,
                  const harness::CancellationToken& cancellation, std::string& error) {
    if (!ref.file.empty()) {
        return true;
    }

    const HfListing listing = list_gguf_files(client, ref, token, cancellation);
    return choose_file(listing, ref, error);
}

bool choose_file(const HfListing& listing, HfRef& ref, std::string& error) {
    if (!ref.file.empty()) {
        return true;
    }
    if (!listing.ok) {
        error = listing.error;
        return false;
    }
    if (listing.gguf_files.empty()) {
        // Naming the conversion path matters: SPEC lists SafeTensors in scope,
        // so "no .gguf" alone reads as a limitation rather than as a step the
        // user can take. The pull never converts on its own -- the converter
        // needs torch and transformers, gigabytes a user installs on purpose
        // (`train setup --with convert`), never a harness on their behalf.
        error = "'" + ref.repo_id() + "' contains no .gguf file.\n\n";
        if (listing.has_safetensors) {
            error +=
                "It is a SafeTensors repository. Apogee runs GGUF, so pull the snapshot "
                "and convert it:\n"
                "  " +
                harness::render({.verbs = {"models", "pull"},
                                 .parts = {harness::operand(ref.repo_id()),
                                           harness::option("--safetensors")}}) +
                "\n  " +
                harness::render({.verbs = {"models", "convert"},
                                 .parts = {harness::operand(ref.repo_id()),
                                           harness::operand(repo_directory_name(ref) + ".gguf")}}) +
                "\n"
                "(conversion runs in Apogee's Python environment: '" +
                harness::printed_program() +
                " train setup --with convert' installs it once)\n\nOr look for a community GGUF "
                "conversion -- searching the model's name with \"GGUF\" usually finds one.";
        } else {
            error += "Apogee runs GGUF models. Look for a GGUF conversion of this model.";
        }
        return false;
    }
    if (listing.gguf_files.size() > 1) {
        // Deliberately a refusal, not a guess. A quantised upload holds a dozen
        // precisions differing by gigabytes and by quality; choosing one for
        // the user spends their bandwidth on a file they did not pick.
        error = "'" + ref.repo_id() + "' contains " + std::to_string(listing.gguf_files.size()) +
                " GGUF files. Name one, e.g. " + ref.repo_id() + ":" + listing.gguf_files.front() +
                "\n\nAvailable:";
        for (const std::string& file : listing.gguf_files) {
            error += "\n  " + file;
        }
        return false;
    }

    ref.file = listing.gguf_files.front();
    return true;
}

ByteSource http_source(backends::HttpClient& client, const HfRef& ref, HfRepoKind kind,
                       const HfFile& file, std::string_view token,
                       const harness::CancellationToken& cancellation, SourcePromise& promise) {
    HfRef named = ref;
    named.file = file.path;
    ByteSource source = http_source(client, named, token, cancellation, promise);
    promise.source_url = hf_download_url(named, kind);
    promise.size = file.size;
    promise.digest = file.sha256;
    const std::string url = promise.source_url;
    const std::string token_copy{token};
    if (kind == HfRepoKind::Model) {
        return source;
    }
    // A dataset file downloads from its own prefix; the rest of the source
    // is the same request.
    return [&client, url, token_copy, cancellation](
               const std::function<bool(std::string_view)>& write, std::string& error) {
        backends::HttpRequest request;
        request.method = "GET";
        request.url = url;
        request.headers = headers_for(token_copy);
        request.timeout = std::chrono::seconds{0};
        backends::HttpResponse response;
        try {
            response = client.send(
                request, [&write](std::string_view chunk) { return write(chunk); }, cancellation);
        } catch (const backends::HttpError& e) {
            error = std::string{"the download failed: "} + e.what();
            return false;
        } catch (const harness::CancelledError&) {
            // A failure like any other to the ladder, which then removes
            // what it staged: an exception would skip its cleanup (27b,
            // the first pull a Ctrl-C can reach).
            error = "cancelled";
            return false;
        }
        if (response.status == 401 || response.status == 403) {
            error =
                "access denied. The repository may be gated -- accept its licence on "
                "huggingface.co and set HF_TOKEN";
            return false;
        }
        if (response.status == 404) {
            error = "no such file at " + url;
            return false;
        }
        if (!response.ok()) {
            error = "Hugging Face returned status " + std::to_string(response.status);
            return false;
        }
        return true;
    };
}

ByteSource http_source(backends::HttpClient& client, const HfRef& ref, std::string_view token,
                       const harness::CancellationToken& cancellation, SourcePromise& promise) {
    const std::string url = hf_download_url(ref);
    const std::string token_copy{token};

    promise.ref = ref.repo_id() + ":" + ref.file;
    promise.source = "huggingface";
    promise.source_url = url;
    // Hugging Face publishes a size for most files but an ETag that is only
    // sometimes a sha256, so no digest is promised here. The ladder reports
    // "no digest published", which for this source is the truth.

    return [&client, url, token_copy, cancellation](
               const std::function<bool(std::string_view)>& write, std::string& error) {
        backends::HttpRequest request;
        request.method = "GET";
        request.url = url;
        request.headers = headers_for(token_copy);
        // No whole-request timeout: a multi-gigabyte transfer is not a hung
        // connection, and a timeout that cannot tell them apart aborts real
        // downloads. The connect timeout still bounds an unreachable host.
        request.timeout = std::chrono::seconds{0};

        backends::HttpResponse response;
        try {
            response = client.send(
                request, [&write](std::string_view chunk) { return write(chunk); }, cancellation);
        } catch (const backends::HttpError& e) {
            error = std::string{"the download failed: "} + e.what();
            return false;
        } catch (const harness::CancelledError&) {
            // A failure like any other to the ladder, which then removes
            // what it staged: an exception would skip its cleanup (27b,
            // the first pull a Ctrl-C can reach).
            error = "cancelled";
            return false;
        }

        if (response.status == 401 || response.status == 403) {
            error =
                "access denied. The repository may be gated -- accept its licence on "
                "huggingface.co and set HF_TOKEN";
            return false;
        }
        if (response.status == 404) {
            error = "no such file at " + url;
            return false;
        }
        if (!response.ok()) {
            error = "Hugging Face returned status " + std::to_string(response.status);
            return false;
        }
        return true;
    };
}

}  // namespace apogee::models
