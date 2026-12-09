#include "httpserver/admin_datasets.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "backends/mock.h"
#include "cli/registry.h"
#include "cli/root.h"
#include "contracts/assets.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/types.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "logger/session.h"
#include "operations/dataset_core.h"
#include "secrets/people.h"
#include "support/env_guard.h"
#include "training/datasets.h"

/// The datasets slice of the control plane: the parity proof (a dataset
/// created over HTTP and one created by the CLI are the same bytes), every
/// refusal with the status a client acts on, get/delete by name, the kits
/// listing, synth as a job on the plane's harness with the CLI's teacher
/// rules, and the literal paths never read as dataset names.
namespace {

using apogee::backends::MockProvider;
using apogee::backends::MockTurn;
using apogee::httpserver::AdminConfigContext;
using apogee::httpserver::Handler;
using apogee::httpserver::HandlerOptions;
using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;
using apogee::httpserver::JobRegistry;
using apogee::httpserver::JobStatus;
using apogee::httpserver::JobWorkers;
using apogee::training::chat_line;

constexpr std::string_view kBatch =
    R"([{"prompt": "What is 15% of 240?", "completion": "36"},
        {"prompt": "If 3x = 21, what is x?", "completion": "7"}])";

std::string bytes(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

nlohmann::json parsed(const HttpResponse& response) {
    const nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    REQUIRE_FALSE(body.is_discarded());
    return body;
}

struct Fixture {
    apogee::testing::TempDir home{"admin-datasets-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.yaml";
    apogee::harness::Config config;
    std::unique_ptr<apogee::harness::Harness> harness;
    std::unique_ptr<Handler> handler;
    apogee::events::Bus bus;
    JobRegistry jobs{bus};
    JobWorkers workers;

    explicit Fixture(bool serve = true) {
        std::filesystem::create_directories(config_path.parent_path());
        // The CLI half builds its provider from the config, so the same
        // batch is scripted there; the HTTP half registers it directly.
        std::ofstream{home.path() / "teacher.json", std::ios::binary} << nlohmann::json{
            {"turns",
             nlohmann::json::array({{{"text", std::string{kBatch}}}})}}.dump();
        std::ofstream{config_path, std::ios::binary}
            << "models:\n  default: mock\nbackends:\n  mock:\n    type: mock\n    model_path: "
            << (home.path() / "teacher.json").string()
            << "\n  vendor:\n    type: claude-cli\n  prose:\n    type: mock\n";
        config = apogee::harness::load_config(config_path);
        harness = std::make_unique<apogee::harness::Harness>(config);
        MockProvider::Options options;
        options.backend_name = "mock";
        options.turns = {MockTurn{std::string{kBatch}}};
        harness->register_provider("mock", std::make_shared<MockProvider>(std::move(options)));
        MockProvider::Options prose;
        prose.backend_name = "prose";
        prose.turns = {MockTurn{"only prose"}};
        harness->register_provider("prose", std::make_shared<MockProvider>(std::move(prose)));
        harness->use_default_router();
        HandlerOptions served;
        if (serve) {
            served.served = {"mock", "prose"};
            served.default_backend = "mock";
        }
        handler = std::make_unique<Handler>(*harness, served, nullptr);
        REQUIRE(apogee::harness::seed_data_directory(home.path()).ok());
    }

    [[nodiscard]] AdminConfigContext context() const {
        return AdminConfigContext{.config_path = config_path, .startup = &config};
    }

    [[nodiscard]] static HttpRequest request(std::string method, const nlohmann::json& body = {}) {
        HttpRequest out;
        out.method = std::move(method);
        if (!body.is_null()) {
            out.body = body.dump();
        }
        out.remote_address = "127.0.0.1";
        return out;
    }

    [[nodiscard]] HttpResponse create(const nlohmann::json& body) const {
        return apogee::httpserver::admin_create_dataset(context(), request("POST", body));
    }

    [[nodiscard]] HttpResponse synth(const nlohmann::json& body) {
        return apogee::httpserver::admin_synth_dataset(context(), *handler, jobs, workers,
                                                       request("POST", body));
    }

    [[nodiscard]] std::filesystem::path dataset(std::string_view name) const {
        return home.path() / "training" / "datasets" / (std::string{name} + ".jsonl");
    }

    int cli(const std::vector<std::string>& args, std::string* out = nullptr,
            std::string* err = nullptr) const {
        std::ostringstream captured_out;
        std::ostringstream captured_err;
        std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());
        apogee::commands::RootCommand root{apogee::commands::default_registry()};
        std::vector<std::string> full{"--config", config_path.string()};
        full.insert(full.end(), args.begin(), args.end());
        std::vector<const char*> argv{"apogee"};
        for (const std::string& arg : full) {
            argv.push_back(arg.c_str());
        }
        const int code = root.run(static_cast<int>(argv.size()), argv.data());
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        if (out != nullptr) {
            *out = captured_out.str();
        }
        if (err != nullptr) {
            *err = captured_err.str();
        }
        return code;
    }

    [[nodiscard]] apogee::httpserver::JobRecord wait(const std::string& id) const {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{20};
        while (std::chrono::steady_clock::now() < deadline) {
            const std::optional<apogee::httpserver::JobRecord> record = jobs.get(id);
            REQUIRE(record.has_value());
            if (record->status != JobStatus::Running) {
                return *record;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
        }
        FAIL("the job never finished");
        return {};
    }
};

}  // namespace

TEST_CASE("a dataset created over HTTP is byte-identical to one created by the CLI",
          "[httpserver][admin][datasets][parity]") {
    Fixture fixture;
    REQUIRE(fixture.cli({"datasets", "create", "by-cli"}) == 0);
    HttpResponse response = fixture.create({{"name", "by-http"}});
    REQUIRE(response.status == 201);
    CHECK(parsed(response)["examples"] == 2);
    CHECK(bytes(fixture.dataset("by-http")) == bytes(fixture.dataset("by-cli")));

    // The listing shows both; get names one; a duplicate is a conflict.
    const nlohmann::json listed =
        parsed(apogee::httpserver::admin_list_datasets(fixture.context()));
    CHECK(listed["object"] == "list");
    CHECK(listed["data"].size() == 2);
    const nlohmann::json one =
        parsed(apogee::httpserver::admin_get_dataset(fixture.context(), "by-http"));
    CHECK(one["lines"] == 2);
    CHECK(one["shape"] == "chat");
    CHECK(fixture.create({{"name", "by-http"}}).status == 409);
    CHECK(fixture.create({{"name", "by-http"}, {"force", true}, {"from", "empty"}}).status == 201);
    CHECK(bytes(fixture.dataset("by-http")).empty());
}

TEST_CASE("create's refusals and its explicit lines", "[httpserver][admin][datasets][create]") {
    Fixture fixture;
    CHECK(fixture.create({}).status == 400);
    CHECK(fixture.create({{"name", "../x"}}).status == 400);
    CHECK(fixture.create({{"name", "x"}, {"from", "chat-logs"}}).status == 400);
    CHECK(fixture.create({{"name", "x"}, {"lines", "notalist"}}).status == 400);
    CHECK(fixture.create({{"name", "x"}, {"from", "sessions"}, {"since", "nope"}}).status == 400);
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("x")));

    const nlohmann::json line = nlohmann::json::parse(chat_line("q", "a"));
    HttpResponse response = fixture.create({{"name", "explicit"}, {"lines", {line}}});
    REQUIRE(response.status == 201);
    CHECK(parsed(response)["examples"] == 1);
    CHECK(bytes(fixture.dataset("explicit")) == line.dump() + "\n");

    HttpRequest bad = Fixture::request("POST");
    bad.body = "not json";
    CHECK(apogee::httpserver::admin_create_dataset(fixture.context(), bad).status == 400);
}

TEST_CASE("get and delete answer honest 404s, and delete removes the file",
          "[httpserver][admin][datasets]") {
    Fixture fixture;
    CHECK(apogee::httpserver::admin_get_dataset(fixture.context(), "none").status == 404);
    CHECK(apogee::httpserver::admin_delete_dataset(fixture.context(), "none").status == 404);
    CHECK(apogee::httpserver::admin_get_dataset(fixture.context(), "../x").status == 400);
    REQUIRE(fixture.create({{"name", "gone"}}).status == 201);
    const HttpResponse deleted =
        apogee::httpserver::admin_delete_dataset(fixture.context(), "gone");
    CHECK(deleted.status == 200);
    CHECK(parsed(deleted)["deleted"] == "gone");
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("gone")));
}

TEST_CASE("get and delete take every listed name, and refuse a path with the CLI's words",
          "[httpserver][admin][datasets][M55]") {
    // CLI-M55: the read rule, not the create rule, so a listed `my set`
    // reads byte for byte as `datasets info --output-format json` prints it.
    Fixture fixture;
    const std::filesystem::path folder = fixture.home.path() / "training" / "datasets";
    std::filesystem::create_directories(folder);
    std::ofstream{folder / "my set.jsonl", std::ios::binary} << chat_line("q", "a") << "\n";
    std::ofstream{folder / "café.jsonl", std::ios::binary} << chat_line("q", "a") << "\n";

    const HttpResponse got = apogee::httpserver::admin_get_dataset(fixture.context(), "my set");
    REQUIRE(got.status == 200);
    std::string printed;
    REQUIRE(fixture.cli({"datasets", "info", "my set", "--output-format", "json"}, &printed) == 0);
    CHECK(printed == got.body + "\n");

    const HttpResponse deleted =
        apogee::httpserver::admin_delete_dataset(fixture.context(), "café");
    CHECK(deleted.status == 200);
    CHECK(parsed(deleted)["deleted"] == "café");
    CHECK_FALSE(std::filesystem::exists(folder / "café.jsonl"));

    // A name that could leave the folder: 400, the CLI's line without its
    // `apogee datasets:` prefix, and nothing read or removed.
    const std::filesystem::path outside = fixture.home.path() / "outside.jsonl";
    std::ofstream{outside, std::ios::binary} << "{}\n";
    for (const std::string name : {"../../outside", "../x", "a\\b", ".."}) {
        INFO(name);
        for (const HttpResponse& refused :
             {apogee::httpserver::admin_get_dataset(fixture.context(), name),
              apogee::httpserver::admin_delete_dataset(fixture.context(), name)}) {
            CHECK(refused.status == 400);
            CHECK(parsed(refused)["error"]["message"] ==
                  "'" + name + "' is not a dataset name -- a name, never a path");
        }
    }
    CHECK(std::filesystem::exists(outside));

    // Guard: a new name is still the create rule's.
    CHECK(fixture.create({{"name", "my set"}, {"force", true}}).status == 400);
}

TEST_CASE("POST create and synth refuse a new name some verb would misread, in the CLI's words",
          "[httpserver][admin][datasets][M56]") {
    // CLI-M56: `{"name":"-h","from":"empty"}` answered 201 and wrote
    // `-h.jsonl`. Now 400, `invalid_request_error`, the message exactly the
    // CLI's line after `apogee datasets: `, nothing written and no job.
    Fixture fixture;
    const std::filesystem::path folder = fixture.home.path() / "training" / "datasets";
    std::filesystem::create_directories(folder);
    const auto listing = [&folder]() {
        std::vector<std::string> names;
        for (const auto& entry : std::filesystem::directory_iterator(folder)) {
            names.push_back(entry.path().filename().string());
        }
        std::sort(names.begin(), names.end());
        return names;
    };
    const std::vector<std::string> before = listing();
    for (const std::string name : {"-h", "CON", "x.eval", "x.EVAL", "x.jsonl.jsonl", "my set"}) {
        INFO(name);
        const std::string words = apogee::training::dataset_create_error(name);
        REQUIRE_FALSE(words.empty());
        for (const HttpResponse& refused :
             {fixture.create({{"name", name}, {"from", "empty"}}),
              fixture.create({{"name", name}, {"from", "empty"}, {"force", true}}),
              fixture.synth({{"name", name}, {"teacher", "mock"}, {"kit", "reasoning"}}),
              fixture.synth(
                  {{"name", name}, {"teacher", "mock"}, {"kit", "reasoning"}, {"force", true}})}) {
            CHECK(refused.status == 400);
            CHECK(parsed(refused)["error"]["message"] == words);
            CHECK(parsed(refused)["error"]["type"] == "invalid_request_error");
        }
        CHECK(listing() == before);
    }
    CHECK(fixture.jobs.list().empty());

    // The CLI says the same words after its prefix.
    std::string cli_out;
    std::string cli_err;
    CHECK(fixture.cli({"datasets", "create", "--from", "empty", "--", "-h"}, &cli_out, &cli_err) ==
          1);
    CHECK(cli_err == "apogee datasets: " + apogee::training::dataset_create_error("-h") + "\n");

    // Guards: a name created before still creates, and an existing odd name
    // still reads and deletes over HTTP (CLI-M55's read rule).
    CHECK(fixture.create({{"name", "a..b"}, {"from", "empty"}}).status == 201);
    CHECK(fixture.create({{"name", "x.jsonl"}, {"from", "empty"}}).status == 201);
    CHECK(std::filesystem::exists(fixture.dataset("x")));
    std::vector<std::string> existing{"-h", "x.eval"};
#ifndef _WIN32
    existing.emplace_back("CON");
#endif
    for (const std::string& name : existing) {
        INFO(name);
        std::ofstream{fixture.dataset(name), std::ios::binary} << chat_line("q", "a") << "\n";
        CHECK(apogee::httpserver::admin_get_dataset(fixture.context(), name).status == 200);
        CHECK(apogee::httpserver::admin_delete_dataset(fixture.context(), name).status == 200);
        CHECK_FALSE(std::filesystem::exists(fixture.dataset(name)));
    }
}

TEST_CASE("the kits route lists the seeded kits", "[httpserver][admin][datasets][kits]") {
    Fixture fixture;
    const nlohmann::json kits = parsed(apogee::httpserver::admin_list_kits(fixture.context()));
    REQUIRE(kits["data"].size() == 8);
    CHECK(kits["data"][0]["name"] == "extraction-fidelity");
    CHECK(kits["data"][1]["name"] == "instruction-following");
    CHECK(kits["data"][3]["name"] == "reasoning");
    CHECK(kits["data"][3]["eval_items"] == 24);
    CHECK_FALSE(kits["data"][3].contains("error"));
    CHECK(kits["data"][6]["name"] == "tool-calling");
    CHECK(kits["data"][6]["eval_items"] == 32);
}

TEST_CASE(
    "POST /datasets/synth runs the teacher as a job on the plane's harness and writes "
    "the dataset",
    "[httpserver][admin][datasets][synth]") {
    Fixture fixture;
    HttpResponse response =
        fixture.synth({{"name", "maths"}, {"teacher", "mock"}, {"kit", "reasoning"}, {"count", 2}});
    REQUIRE(response.status == 202);
    const std::string id = parsed(response)["job_id"].get<std::string>();
    const apogee::httpserver::JobRecord done = fixture.wait(id);
    INFO(done.error);
    REQUIRE(done.status == JobStatus::Succeeded);
    CHECK(done.kind == "datasets-synth");
    CHECK(done.result["examples"] == 2);
    CHECK(done.result["name"] == "maths");
    CHECK(bytes(fixture.dataset("maths")) == chat_line("What is 15% of 240?", "36") + "\n" +
                                                 chat_line("If 3x = 21, what is x?", "7") + "\n");

    // The same dataset made by the CLI from the same teacher is the same bytes.
    REQUIRE(fixture.cli({"datasets", "synth", "maths-cli", "--teacher", "mock", "--kit",
                         "reasoning", "--count", "2"}) == 0);
    CHECK(bytes(fixture.dataset("maths-cli")) == bytes(fixture.dataset("maths")));

    // A teacher that never produces fails the job and writes nothing.
    response = fixture.synth(
        {{"name", "empty"}, {"teacher", "prose"}, {"kit", "reasoning"}, {"count", 1}});
    REQUIRE(response.status == 202);
    const apogee::httpserver::JobRecord failed =
        fixture.wait(parsed(response)["job_id"].get<std::string>());
    CHECK(failed.status == JobStatus::Failed);
    CHECK(failed.error.find("no usable examples") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("empty")));
}

TEST_CASE("synth's refusals: the CLI's rules as 400s, a conflict, and 501 with no backend",
          "[httpserver][admin][datasets][synth][policy]") {
    Fixture fixture;
    CHECK(fixture.synth({{"name", "a"}}).status == 400);
    CHECK(fixture.synth({{"name", "a"}, {"teacher", "nope"}, {"kit", "reasoning"}}).status == 400);
    CHECK(fixture.synth({{"name", "a"}, {"teacher", "vendor"}, {"kit", "reasoning"}}).status ==
          400);
    CHECK(fixture.synth({{"name", "a"}, {"teacher", "mock"}, {"kit", "nokit"}}).status == 400);
    CHECK(fixture.synth({{"name", "a"}, {"teacher", "mock"}, {"kit", "reasoning"}, {"count", -1}})
              .status == 400);
    CHECK(fixture.synth({{"name", "../a"}, {"teacher", "mock"}, {"kit", "reasoning"}}).status ==
          400);
    REQUIRE(fixture.create({{"name", "taken"}}).status == 201);
    CHECK(fixture.synth({{"name", "taken"}, {"teacher", "mock"}, {"kit", "reasoning"}}).status ==
          409);
    CHECK(fixture.jobs.list().empty());

    Fixture bare{false};
    CHECK(bare.synth({{"name", "a"}, {"teacher", "mock"}, {"kit", "reasoning"}}).status == 501);
}

TEST_CASE("the datasets routes are gated and the literal paths are never dataset names",
          "[httpserver][admin][datasets][mux]") {
    Fixture fixture;
    apogee::httpserver::AdminOptions options;
    options.config_path = fixture.config_path;
    options.startup = fixture.config;
    apogee::httpserver::AdminHandler admin{options, fixture.jobs, fixture.bus};
    const apogee::httpserver::Mux mux{*fixture.handler, admin, "secret"};

    for (const auto& [method, path] :
         std::vector<std::pair<std::string, std::string>>{{"GET", "/v1/admin/datasets"},
                                                          {"POST", "/v1/admin/datasets"},
                                                          {"POST", "/v1/admin/datasets/synth"},
                                                          {"GET", "/v1/admin/datasets/kits"},
                                                          {"GET", "/v1/admin/datasets/x"},
                                                          {"DELETE", "/v1/admin/datasets/x"}}) {
        HttpRequest probe;
        probe.remote_address = "127.0.0.1";  // this machine (62g)
        probe.method = method;
        probe.path = path;
        INFO(method << " " << path);
        CHECK(mux.dispatch(probe).status == 401);
    }

    HttpRequest kits;
    kits.remote_address = "127.0.0.1";  // this machine (62g)
    kits.method = "GET";
    kits.path = "/v1/admin/datasets/kits";
    kits.headers["authorization"] = "Bearer secret";
    const HttpResponse listed = mux.dispatch(kits);
    CHECK(listed.status == 200);
    CHECK(parsed(listed)["data"].size() == 8);

    HttpRequest synth = kits;
    synth.method = "POST";
    synth.path = "/v1/admin/datasets/synth";
    synth.body = "{}";
    CHECK(mux.dispatch(synth).status == 400);  // reached the route, refused its body
}

TEST_CASE("the admin twin names a member as --person does, and holds their consent",
          "[httpserver][admin][datasets][63g]") {
    using apogee::harness::ChatMessage;
    const Fixture fixture;
    REQUIRE(fixture.cli({"people", "add", "bob"}) == 0);
    const std::string bob =
        apogee::secrets::PeopleRegistry{apogee::secrets::people_path(fixture.config_path)}
            .by_name("bob")
            ->id;
    {
        const apogee::harness::ProcessPersonScope as_bob{bob};
        apogee::logger::Session session;
        session.chat_id = apogee::logger::new_chat_id();
        session.backend = "mock";
        session.messages = {ChatMessage::user("bob Q"), ChatMessage::assistant("bob A")};
        REQUIRE(apogee::logger::save(session) == apogee::logger::Saved::Written);
    }
    const nlohmann::json body{{"name", "his"}, {"from", "sessions"}, {"person", "bob"}};
    HttpResponse refused = fixture.create(body);
    CHECK(refused.status == 400);
    CHECK(parsed(refused).dump().find("datasets consent on") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("his")));
    CHECK(fixture.create({{"name", "x"}, {"from", "sessions"}, {"person", "zed"}}).status == 400);
    CHECK(fixture.create({{"name", "x"}, {"person", "bob"}}).status == 400);

    {
        const apogee::harness::ProcessPersonScope as_bob{bob};
        apogee::commands::set_datasets_consent(true);
    }
    REQUIRE(fixture.create(body).status == 201);
    // Byte for byte the CLI's.
    REQUIRE(fixture.cli(
                {"datasets", "create", "cli-his", "--from", "sessions", "--person", "bob"}) == 0);
    CHECK(bytes(fixture.dataset("his")) == chat_line("bob Q", "bob A") + "\n");
    CHECK(bytes(fixture.dataset("his")) == bytes(fixture.dataset("cli-his")));
}
