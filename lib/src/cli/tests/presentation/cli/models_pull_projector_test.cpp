#include <CLI/CLI.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <csignal>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "backends/llamacpp.h"
#include "cli/helpers.h"
#include "cli/models_pull.h"
#include "contracts/config.h"
#include "modelstore/store.h"
#include "support/cli_home.h"
#include "support/env_guard.h"
#include "support/fake_llama.h"
#include "support/gguf_builder.h"
#include "transport/http_client.h"

/// A Hugging Face GGUF pull brings the repository's vision projector (APG-35):
/// `run_pull` over a scripted repository -- the API's listing and each file's
/// bytes, no network -- whose `mmproj-*.gguf` lands beside the weights as the
/// store's `<stem>-mmproj.gguf`, through the same staging, ladder and cancel
/// as the weights, so a backend made from the stored model reads images.
namespace {

using apogee::backends::HttpRequest;
using apogee::backends::HttpResponse;
using apogee::testing::CliHome;

/// A repository in memory: its listing, and each file's bytes -- the one
/// named `interrupted` met by a Ctrl-C halfway, the one named `missing`
/// answered 404. Every URL it was asked for is kept.
class Repo final : public apogee::backends::HttpTransport {
public:
    Repo(std::string repo, std::map<std::string, std::string> files)
        : repo_{std::move(repo)}, files_{std::move(files)} {}

    std::string interrupted{};
    std::string missing{};
    std::vector<std::string> asked{};

    HttpResponse send(const HttpRequest& request, const apogee::backends::BodySink& sink,
                      const apogee::harness::CancellationToken& cancellation) override {
        cancellation.throw_if_cancelled();
        asked.push_back(request.url);
        HttpResponse response;
        response.status = 200;
        if (request.url == "https://huggingface.co/api/models/" + repo_) {
            nlohmann::json siblings = nlohmann::json::array();
            for (const auto& [path, bytes] : files_) {
                siblings.push_back({{"rfilename", path}});
            }
            response.body =
                nlohmann::json{{"id", repo_}, {"tags", {"gguf"}}, {"siblings", siblings}}.dump();
            return response;
        }
        const std::string prefix = "https://huggingface.co/" + repo_ + "/resolve/main/";
        const auto file = request.url.starts_with(prefix)
                              ? files_.find(request.url.substr(prefix.size()))
                              : files_.end();
        if (file == files_.end() || file->first == missing) {
            response.status = 404;
            return response;
        }
        if (file->first == interrupted) {
            (void)sink(std::string_view{file->second}.substr(0, file->second.size() / 2));
            (void)std::raise(SIGINT);
            cancellation.throw_if_cancelled();
        }
        if (!sink) {
            response.body = file->second;
            return response;
        }
        (void)sink(file->second);
        return response;
    }

private:
    std::string repo_;
    std::map<std::string, std::string> files_;
};

/// One client's handle onto the one repository: a pull makes a client per use.
class Handle final : public apogee::backends::HttpTransport {
public:
    explicit Handle(std::shared_ptr<Repo> repo) : repo_{std::move(repo)} {}

    HttpResponse send(const HttpRequest& request, const apogee::backends::BodySink& sink,
                      const apogee::harness::CancellationToken& cancellation) override {
        return repo_->send(request, sink, cancellation);
    }

private:
    std::shared_ptr<Repo> repo_;
};

struct Ended {
    int code = 0;
    std::string out{};
    std::string err{};
};

/// A home with no Ollama store, and the pull of `ref` on it over `repo`.
struct Home {
    CliHome home{"backends:\n  m:\n    type: mock\n"};
    apogee::testing::TempDir ollama{"pull-projector-ollama-" +
                                    std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard store{"OLLAMA_MODELS", ollama.path().string()};
    apogee::testing::EnvUnsetGuard token{"HF_TOKEN"};

    [[nodiscard]] Ended pull(const std::string& ref, const std::shared_ptr<Repo>& repo) const {
        apogee::commands::PullRequest request;
        request.ref = ref;
        request.roots = apogee::models::StoreRoots::at(home.models());
        request.config_path = home.config_path();
        apogee::commands::ChainTools tools;
        tools.transport = [repo]() -> std::unique_ptr<apogee::backends::HttpTransport> {
            return std::make_unique<Handle>(repo);
        };
        const std::ostringstream out;
        const std::ostringstream err;
        std::streambuf* const old_out = std::cout.rdbuf(out.rdbuf());
        std::streambuf* const old_err = std::cerr.rdbuf(err.rdbuf());
        Ended ended;
        try {
            apogee::commands::run_pull(request, tools);
        } catch (const CLI::RuntimeError& e) {
            ended.code = e.get_exit_code();
        }
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        ended.out = out.str();
        ended.err = err.str();
        return ended;
    }

    /// Every path under the store, relative to it.
    [[nodiscard]] std::set<std::string> stored() const {
        std::set<std::string> out;
        std::error_code code;
        if (std::filesystem::exists(home.models(), code)) {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(home.models())) {
                out.insert(entry.path().lexically_relative(home.models()).generic_string());
            }
        }
        return out;
    }
};

/// A repository shipping one model at Q8_0 and its projector at three
/// precisions, under Hugging Face's names.
[[nodiscard]] std::shared_ptr<Repo> vision_repo() {
    return std::make_shared<Repo>(
        "org/tiny-GGUF",
        std::map<std::string, std::string>{
            {"tiny-Q8_0.gguf", apogee::testing::chat_gguf("gemma3")},
            {"mmproj-tiny-F16.gguf", apogee::testing::projector_gguf(true, false)},
            {"mmproj-tiny-BF16.gguf", apogee::testing::projector_gguf(true, false)},
            {"mmproj-tiny-Q8_0.gguf", apogee::testing::projector_gguf(true, false)}});
}

}  // namespace

TEST_CASE("a GGUF pull from a repository with an mmproj gives a backend that reads images",
          "[commands][models][pull][projector][APG-35]") {
    const Home home;
    const std::shared_ptr<Repo> repo = vision_repo();
    const Ended ended = home.pull("org/tiny-GGUF:tiny-Q8_0.gguf", repo);
    INFO(ended.out);
    INFO(ended.err);
    REQUIRE(ended.code == 0);

    // Said, by name and why: the weights' own precision of three.
    CHECK(ended.out.find("this repository ships a vision projector; downloading "
                         "mmproj-tiny-Q8_0.gguf too (named for this model, the weights' own "
                         "precision)") != std::string::npos);
    CHECK(ended.err.empty());

    // Stored where the store looks, with its record, and only that one.
    const std::vector<apogee::models::StoredGguf> ggufs =
        apogee::models::list_store_ggufs(apogee::models::StoreRoots::at(home.home.models()));
    REQUIRE(ggufs.size() == 1);
    const apogee::models::StoredGguf& stored = ggufs.front();
    CHECK(stored.file.filename() == "tiny-Q8_0.gguf");
    CHECK(stored.projector == apogee::models::projector_path_for(stored.file));
    const std::optional<apogee::models::Sidecar> record =
        apogee::models::load_sidecar(stored.projector);
    REQUIRE(record.has_value());
    CHECK(record->ref == "org/tiny-GGUF:mmproj-tiny-Q8_0.gguf");
    CHECK(
        repo->asked.end() ==
        std::ranges::find(
            repo->asked, "https://huggingface.co/org/tiny-GGUF/resolve/main/mmproj-tiny-F16.gguf"));

    // The command it prints carries the projector.
    CHECK(ended.out.find("--mmproj-path " + stored.projector.string()) != std::string::npos);

    // Registered from the store by name, the entry's projector is set ...
    std::string out;
    REQUIRE(home.home.run({"config", "add-backend", "tiny-Q8_0"}, &out) == 0);
    INFO(out);
    const apogee::harness::Config config = apogee::harness::load_config(home.home.config_path());
    const apogee::harness::BackendConfig& backend = config.backends.at("tiny-Q8_0");
    CHECK(backend.mmproj_path == stored.projector.string());

    // ... and the llama path the entry builds loads it beside the model.
    auto owned = std::make_unique<apogee::testing::FakeLlamaRuntime>();
    apogee::testing::FakeLlamaRuntime* runtime = owned.get();
    apogee::backends::LlamaCppProvider provider{
        apogee::backends::LlamaCppProvider::options_from("tiny-Q8_0", backend), std::move(owned)};
    apogee::harness::ChatRequest turn;
    turn.messages = {apogee::harness::ChatMessage::user("hello")};
    (void)provider.chat(turn, {});
    CHECK(runtime->last_mmproj_path == stored.projector.string());

    // `models info` says it.
    REQUIRE(home.home.run({"models", "info", "org--tiny-GGUF"}, &out) == 0);
    CHECK(out.find("projector:    " + stored.projector.string() + "\n") != std::string::npos);
}

TEST_CASE("a projector is never a model to pull, list or register",
          "[commands][models][pull][projector][APG-35]") {
    const Home home;
    const std::shared_ptr<Repo> repo = vision_repo();

    // Named alone, it is refused before a byte moves.
    const Ended alone = home.pull("org/tiny-GGUF:mmproj-tiny-F16.gguf", repo);
    CHECK(alone.code == 1);
    CHECK(alone.err.find("'mmproj-tiny-F16.gguf' is a vision projector, not a model") !=
          std::string::npos);
    CHECK(home.stored().empty());

    // A bare repo with one model and its projectors pulls the model.
    const Ended bare = home.pull("org/tiny-GGUF", repo);
    INFO(bare.err);
    REQUIRE(bare.code == 0);
    std::string out;
    REQUIRE(home.home.run({"models", "list"}, &out) == 0);
    CHECK(out.find("mmproj-tiny") == std::string::npos);
    CHECK(out.find("tiny-Q8_0.gguf + vision projector") != std::string::npos);
    REQUIRE(home.home.run({"config", "scan"}, &out) == 0);
    INFO(out);
    CHECK(out.find("mmproj") == std::string::npos);
}

TEST_CASE("a pull Ctrl-C'd in its projector's download leaves neither file",
          "[commands][models][pull][projector][interrupt][APG-35]") {
    const Home home;
    const std::shared_ptr<Repo> repo = vision_repo();
    repo->interrupted = "mmproj-tiny-Q8_0.gguf";
    const Ended ended = home.pull("org/tiny-GGUF:tiny-Q8_0.gguf", repo);
    INFO(ended.out);
    CHECK(ended.code == apogee::commands::kCancelled);
    CHECK(ended.err.find("cancelled -- nothing was written") != std::string::npos);
    // No set, no partial projector, no staging and no owner marker.
    CHECK(home.stored().empty());
}

TEST_CASE("a projector that fails to download leaves a model for text, said",
          "[commands][models][pull][projector][APG-35]") {
    const Home home;
    const std::shared_ptr<Repo> repo = vision_repo();
    repo->missing = "mmproj-tiny-Q8_0.gguf";
    const Ended ended = home.pull("org/tiny-GGUF:tiny-Q8_0.gguf", repo);
    INFO(ended.out);
    REQUIRE(ended.code == 0);
    CHECK(ended.err.find("warning: the projector mmproj-tiny-Q8_0.gguf could not be downloaded") !=
          std::string::npos);
    const auto ggufs =
        apogee::models::list_store_ggufs(apogee::models::StoreRoots::at(home.home.models()));
    REQUIRE(ggufs.size() == 1);
    CHECK(ggufs.front().projector.empty());
    for (const std::string& path : home.stored()) {
        CHECK(path.find(".partial") == std::string::npos);
    }

    // `models info` says it has none, and how to get one: this repository.
    std::string out;
    REQUIRE(home.home.run({"models", "info", "org--tiny-GGUF"}, &out) == 0);
    CHECK(out.find("projector:    none -- vision needs one; '") != std::string::npos);
    CHECK(out.find("models pull org/tiny-GGUF:tiny-Q8_0.gguf' fetches its repository's mmproj") !=
          std::string::npos);

    // Pulled again, the weights are found and the projector joins them.
    repo->missing.clear();
    const Ended again = home.pull("org/tiny-GGUF:tiny-Q8_0.gguf", repo);
    REQUIRE(again.code == 0);
    CHECK(again.out.find("its projector, which the stored copy lacked, is beside it now") !=
          std::string::npos);
    std::string err;
    REQUIRE(home.home.run({"models", "info", "org--tiny-GGUF", "--output-format", "json"}, &out,
                          &err) == 0);
    const nlohmann::json document = nlohmann::json::parse(out);
    CHECK(document.at("data").at("projector") ==
          apogee::models::projector_path_for(ggufs.front().file).string());
}

TEST_CASE("a repository shipping no mmproj pulls as it did, and says nothing new",
          "[commands][models][pull][projector][APG-35]") {
    const Home home;
    const auto repo = std::make_shared<Repo>(
        "org/plain-GGUF", std::map<std::string, std::string>{
                              {"plain-Q4_K_M.gguf", apogee::testing::chat_gguf("llama")}});
    const Ended ended = home.pull("org/plain-GGUF:plain-Q4_K_M.gguf", repo);
    REQUIRE(ended.code == 0);
    CHECK(ended.out.find("projector") == std::string::npos);
    CHECK(ended.out.find("--mmproj-path") == std::string::npos);
    CHECK(ended.err.empty());
}

TEST_CASE("several models' projectors and none this model's: none is guessed, and it is said",
          "[commands][models][pull][projector][APG-35]") {
    const Home home;
    const auto repo = std::make_shared<Repo>(
        "org/mixed-GGUF",
        std::map<std::string, std::string>{
            {"gamma-Q4_K_M.gguf", apogee::testing::chat_gguf("llama")},
            {"mmproj-alpha-F16.gguf", apogee::testing::projector_gguf(true, false)},
            {"mmproj-beta-F16.gguf", apogee::testing::projector_gguf(true, false)}});
    const Ended ended = home.pull("org/mixed-GGUF:gamma-Q4_K_M.gguf", repo);
    REQUIRE(ended.code == 0);
    CHECK(ended.err.find("note: this repository ships projectors (mmproj-alpha-F16.gguf, "
                         "mmproj-beta-F16.gguf) but none is named for gamma-Q4_K_M.gguf") !=
          std::string::npos);
    const auto ggufs =
        apogee::models::list_store_ggufs(apogee::models::StoreRoots::at(home.home.models()));
    REQUIRE(ggufs.size() == 1);
    CHECK(ggufs.front().projector.empty());
}
