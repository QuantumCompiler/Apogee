#include <CLI/CLI.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "cli/models_pull.h"
#include "contracts/layout.h"
#include "contracts/sha256.h"
#include "modelstore/store.h"
#include "support/cli_home.h"
#include "transport/http_client.h"

/// APG-26: `google/embeddinggemma-2` (`EmbeddingGemma2Model`) is a set no
/// bundled converter supports. A chained pull is refused before a byte of
/// weights moves, a plain `--safetensors` pull warns and still stores it,
/// `models info` and `models list --all` say it cannot be converted yet, and
/// `models convert` refuses it in one line -- every one of them asking the
/// one table the bundled converter's own map is. Hugging Face is a fixture;
/// nothing touches the network and no Python runs.
namespace {

using apogee::backends::HttpRequest;
using apogee::backends::HttpResponse;
using apogee::models::StoreRoots;
using apogee::testing::CliHome;

constexpr const char* kRepo = "google/embeddinggemma-2";
constexpr const char* kModel = "google--embeddinggemma-2";

/// google/embeddinggemma-2's config as Hugging Face serves it.
constexpr const char* kUnsupportedConfig =
    R"({"architectures": ["EmbeddingGemma2Model"], "model_type": "embedding_gemma2",
        "text_config": {"model_type": "embedding_gemma2_text"}})";

/// A sentence-transformers embedding model: Transformer, Pooling, Normalize.
constexpr const char* kModules = R"([
    {"idx": 0, "name": "0", "path": "", "type": "sentence_transformers.models.Transformer"},
    {"idx": 1, "name": "1", "path": "1_Pooling", "type": "sentence_transformers.models.Pooling"},
    {"idx": 2, "name": "2", "path": "2_Normalize",
     "type": "sentence_transformers.models.Normalize"}])";

/// The repository's files, in the tree's order, with their bytes.
[[nodiscard]] std::vector<std::pair<std::string, std::string>> repository(
    const std::string& config) {
    return {{"config.json", config},
            {"model.safetensors", "fake shard bytes\n"},
            {"modules.json", kModules},
            {"tokenizer.json", R"({"model": {"type": "BPE"}})"},
            {"tokenizer_config.json", "{}"}};
}

/// Hugging Face as one repository: its recursive tree, each shard with its
/// sha256, and each file's bytes -- every request counted by URL.
class FixtureHub final : public apogee::backends::HttpTransport {
public:
    FixtureHub(std::vector<std::pair<std::string, std::string>> files,
               std::shared_ptr<std::map<std::string, int>> asked)
        : files_{std::move(files)}, asked_{std::move(asked)} {}

    HttpResponse send(const HttpRequest& request, const apogee::backends::BodySink& sink,
                      const apogee::harness::CancellationToken& cancellation) override {
        cancellation.throw_if_cancelled();
        HttpResponse response;
        response.status = 404;
        const auto reply = [&](const std::string& body) {
            response.status = 200;
            if (sink) {
                (void)sink(body);
            } else {
                response.body = body;
            }
        };
        const std::string base = std::string{"https://huggingface.co/"} + kRepo;
        if (request.url == "https://huggingface.co/api/models/" + std::string{kRepo} +
                               "/tree/main?recursive=true") {
            ++(*asked_)["tree"];
            nlohmann::json tree = nlohmann::json::array();
            for (const auto& [path, bytes] : files_) {
                nlohmann::json item{{"type", "file"}, {"path", path}, {"size", bytes.size()}};
                if (path.ends_with(".safetensors")) {
                    item["lfs"] = {{"oid", apogee::models::sha256_hex(bytes)},
                                   {"size", bytes.size()}};
                }
                tree.push_back(item);
            }
            reply(tree.dump());
        } else if (request.url.starts_with(base + "/resolve/main/")) {
            const std::string path = request.url.substr(base.size() + 14);
            ++(*asked_)[path];
            for (const auto& [name, bytes] : files_) {
                if (name == path) {
                    reply(bytes);
                }
            }
        } else {
            ++(*asked_)["other: " + request.url];
        }
        return response;
    }

private:
    std::vector<std::pair<std::string, std::string>> files_;
    std::shared_ptr<std::map<std::string, int>> asked_;
};

struct Hub {
    CliHome home{"backends:\n  m:\n    type: mock\n"};
    StoreRoots roots = StoreRoots::at(home.models());
    std::shared_ptr<std::map<std::string, int>> asked =
        std::make_shared<std::map<std::string, int>>();

    Hub() {
        REQUIRE(apogee::harness::seed_data_directory(home.home()).ok());
    }

    /// `models pull <repo> --safetensors [--register-with <levels>]` over the
    /// fixture: its exit code, stdout and stderr in `out`.
    int pull(const std::string& config, bool registers, bool yes, std::string* out) const {
        const std::ostringstream captured;
        std::streambuf* old_out = std::cout.rdbuf(captured.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(captured.rdbuf());
        int code = 0;
        try {
            apogee::commands::run_pull(
                apogee::commands::PullRequest{
                    .roots = roots,
                    .config_path = home.config_path(),
                    .ref = kRepo,
                    .yes = yes,
                    .safetensors = true,
                    .registers = registers,
                    .register_with =
                        registers ? std::vector<std::string>{"F16"} : std::vector<std::string>{},
                },
                apogee::commands::ChainTools{
                    .quantize = {},
                    .transport =
                        [files = repository(config), asked = asked]() {
                            return std::make_unique<FixtureHub>(files, asked);
                        },
                });
        } catch (const CLI::RuntimeError& e) {
            code = e.get_exit_code();
        }
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        *out = captured.str();
        return code;
    }

    /// The weights fetched: every file but the config read beforehand.
    [[nodiscard]] int downloads() const {
        int count = 0;
        for (const auto& [what, times] : *asked) {
            if (what != "tree" && what != "config.json") {
                count += times;
            }
        }
        return count;
    }

    /// The stored set's handle, the one SafeTensors set of the model.
    [[nodiscard]] std::string handle() const {
        const auto sets = apogee::models::list_store_snapshots(roots, kModel);
        REQUIRE(sets.size() == 1);
        return std::string{kModel} + "/safetensors/" + sets.front().id;
    }
};

[[nodiscard]] bool has(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

}  // namespace

TEST_CASE("a registering pull of an architecture no converter supports stops before downloading",
          "[commands][models][pull][converter][APG-26]") {
    const Hub hub;
    const std::string config_before = hub.home.config_text();
    std::string out;
    CHECK(hub.pull(kUnsupportedConfig, /*registers=*/true, /*yes=*/false, &out) == 1);
    INFO(out);
    CHECK(has(out,
              "apogee models: no bundled converter supports EmbeddingGemma2Model -- "
              "llama.cpp b11151's convert_hf_to_gguf.py has no class for it"));
    CHECK(has(out,
              "nothing was downloaded; 'apogee models pull google/embeddinggemma-2 "
              "--safetensors' without registering still stores its full weights"));
    // Its config alone was read: no tree listed, no weights fetched, nothing
    // stored, nothing announced, the config untouched.
    CHECK((*hub.asked)["config.json"] == 1);
    CHECK(hub.asked->count("tree") == 0);
    CHECK(hub.downloads() == 0);
    CHECK(apogee::models::list_store_snapshots(hub.roots, kModel).empty());
    CHECK_FALSE(has(out, "pulling google/embeddinggemma-2, then"));
    CHECK(hub.home.config_text() == config_before);
}

TEST_CASE("a plain SafeTensors pull of one warns before the bytes move and stores it",
          "[commands][models][pull][converter][APG-26]") {
    const Hub hub;
    std::string out;
    REQUIRE(hub.pull(kUnsupportedConfig, /*registers=*/false, /*yes=*/false, &out) == 0);
    INFO(out);
    const std::size_t warning =
        out.find("apogee models: warning: no bundled converter supports EmbeddingGemma2Model");
    REQUIRE(warning != std::string::npos);
    CHECK(warning < out.find("downloading "));
    CHECK(has(out, "its full weights are stored anyway; pass --yes to skip this notice."));
    CHECK(hub.downloads() > 0);
    // What comes next never offers the GGUF it cannot make.
    CHECK(has(out,
              "Not convertible to a GGUF yet: no bundled converter supports "
              "EmbeddingGemma2Model"));
    CHECK_FALSE(has(out, "make a GGUF of it"));
    (void)hub.handle();
}

TEST_CASE("with --yes the plain pull says no converter notice",
          "[commands][models][pull][converter][APG-26]") {
    const Hub hub;
    std::string out;
    REQUIRE(hub.pull(kUnsupportedConfig, /*registers=*/false, /*yes=*/true, &out) == 0);
    CHECK_FALSE(has(out, "warning: no bundled converter supports"));
}

TEST_CASE("a registering pull of a supported architecture passes the check",
          "[commands][models][pull][converter][APG-26]") {
    // The check reads the config and lets it by: the chain goes on to its
    // pull (stopped here at its conversion, as no Python is set up).
    const Hub hub;
    std::string out;
    (void)hub.pull(R"({"architectures": ["Gemma3TextModel"], "model_type": "gemma3_text"})",
                   /*registers=*/true, /*yes=*/false, &out);
    INFO(out);
    CHECK_FALSE(has(out, "no bundled converter supports"));
    CHECK(has(out, "pulling google/embeddinggemma-2, then"));
    CHECK(hub.downloads() > 0);
}

TEST_CASE("info, list and convert on the stored set say it can't be converted yet",
          "[commands][models][info][convert][converter][APG-26]") {
    const Hub hub;
    std::string out;
    REQUIRE(hub.pull(kUnsupportedConfig, /*registers=*/false, /*yes=*/true, &out) == 0);
    const std::string handle = hub.handle();

    REQUIRE(hub.home.run({"models", "info", handle}, &out) == 0);
    INFO(out);
    CHECK(has(out,
              "embedding:    an embedding model (sentence-transformers: Transformer, Pooling, "
              "Normalize): no bundled converter supports EmbeddingGemma2Model"));
    CHECK(has(out,
              "made from it: nothing -- it can't be converted yet: no bundled converter "
              "supports EmbeddingGemma2Model -- llama.cpp b11151's"));
    CHECK_FALSE(has(out, "it converts to a GGUF"));
    CHECK_FALSE(has(out, "makes a GGUF of it"));

    std::string err;
    REQUIRE(hub.home.run({"models", "info", handle, "--output-format", "json"}, &out, &err) == 0);
    const nlohmann::json data = nlohmann::json::parse(out)["data"];
    CHECK(data["converts_to"] == nlohmann::json::array());
    CHECK(data["gguf_unsupported"] == nlohmann::json{{"architecture", "EmbeddingGemma2Model"},
                                                     {"converter", "llama.cpp b11151"}});

    REQUIRE(hub.home.run({"models", "list", "--all"}, &out) == 0);
    CHECK(has(out,
              "no bundled converter supports EmbeddingGemma2Model (llama.cpp b11151) -- no "
              "GGUF yet"));

    // One line, before any Python is looked for: none is set up here.
    CHECK(hub.home.run({"models", "convert", handle}, &out, &err) == 1);
    CHECK(err ==
          "apogee models: no bundled converter supports EmbeddingGemma2Model -- llama.cpp "
          "b11151's convert_hf_to_gguf.py has no class for it, so it cannot be converted to a "
          "GGUF yet\n");
    CHECK(hub.home.run({"models", "convert", handle, "--type", "f16"}, &out, &err) == 1);
    CHECK(has(err, "no bundled converter supports EmbeddingGemma2Model"));
    // The chain from the stored set refuses the same way, before it is announced.
    CHECK(hub.home.run({"models", "convert", handle, "--register"}, &out, &err) == 1);
    CHECK(has(err, "no bundled converter supports EmbeddingGemma2Model"));
    CHECK_FALSE(has(out, "converting it to F16"));
}

TEST_CASE("a supported set's info and JSON are as before",
          "[commands][models][info][converter][APG-26]") {
    const Hub hub;
    std::string out;
    REQUIRE(hub.pull(R"({"architectures": ["Gemma3TextModel"], "model_type": "gemma3_text"})",
                     /*registers=*/false, /*yes=*/false, &out) == 0);
    CHECK_FALSE(has(out, "no bundled converter supports"));
    const std::string handle = hub.handle();
    REQUIRE(hub.home.run({"models", "info", handle}, &out) == 0);
    CHECK(has(out, "it converts to a GGUF a llamacpp backend embeds with"));
    CHECK(has(out, "makes a GGUF of it"));
    std::string err;
    REQUIRE(hub.home.run({"models", "info", handle, "--output-format", "json"}, &out, &err) == 0);
    const nlohmann::json data = nlohmann::json::parse(out)["data"];
    CHECK(data["converts_to"] == nlohmann::json::array({"gguf"}));
    CHECK(data["gguf_unsupported"].is_null());
}
