#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "cli/remote_parity.h"
#include "events/bus.h"
#include "httpserver/command_door.h"
#include "httpserver/jobs.h"
#include "httpserver/scope_file.h"
#include "platform/child_process.h"

/// The command door's jobs (59d), over a scripted child: the events in order
/// with `seq`, a replay after a cursor, `net_replay_gap` past the bound, a
/// cancel as an interrupt ending on the stream's own `error`, `130` and
/// `net_exit`, cancel winning over a later failure, the relay of a text
/// verb, and the cap on jobs at once. No process, no port.
namespace {

using apogee::httpserver::CommandDoor;
using apogee::httpserver::CommandDoorOptions;
using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;
using apogee::platform::ReadStatus;

constexpr std::chrono::seconds kWait{5};

/// One scripted child, driven from the test thread.
struct ChildState {
    std::mutex mutex;
    std::condition_variable changed;
    std::string out;
    std::string err;
    bool dead = false;
    int code = 0;
    bool interrupted = false;
    bool terminated = false;
    /// What the child says and exits with when interrupted, as a verb that
    /// handles Ctrl-C does; unset, it ignores the interrupt.
    std::optional<std::pair<std::string, int>> on_interrupt;
    apogee::platform::ChildCommand command;

    void say(const std::string& bytes, bool on_stderr = false) {
        {
            const std::lock_guard lock{mutex};
            (on_stderr ? err : out) += bytes;
        }
        changed.notify_all();
    }

    void exit(int status) {
        {
            const std::lock_guard lock{mutex};
            code = status;
            dead = true;
        }
        changed.notify_all();
    }
};

class ScriptedChild final : public apogee::platform::ChildProcess {
public:
    explicit ScriptedChild(std::shared_ptr<ChildState> state) : state_{std::move(state)} {}

    bool write_stdin(std::string_view) override {
        return false;
    }

    void close_stdin() override {}

    ReadStatus read_stdout(std::string& bytes, std::chrono::milliseconds timeout) override {
        return read(state_->out, bytes, timeout);
    }

    ReadStatus read_stderr(std::string& bytes, std::chrono::milliseconds timeout) override {
        return read(state_->err, bytes, timeout);
    }

    bool exited() override {
        const std::lock_guard lock{state_->mutex};
        return state_->dead;
    }

    std::optional<int> wait_for_exit(std::chrono::milliseconds timeout) override {
        std::unique_lock lock{state_->mutex};
        if (!state_->changed.wait_for(lock, timeout, [&] { return state_->dead; })) {
            return std::nullopt;
        }
        return state_->code;
    }

    void terminate() override {
        {
            const std::lock_guard lock{state_->mutex};
            state_->terminated = true;
            state_->dead = true;
            state_->code = 143;
        }
        state_->changed.notify_all();
    }

    void interrupt() override {
        {
            const std::lock_guard lock{state_->mutex};
            state_->interrupted = true;
            if (state_->on_interrupt.has_value()) {
                state_->out += state_->on_interrupt->first;
                state_->code = state_->on_interrupt->second;
                state_->dead = true;
            }
        }
        state_->changed.notify_all();
    }

private:
    ReadStatus read(std::string& stream, std::string& bytes, std::chrono::milliseconds timeout) {
        std::unique_lock lock{state_->mutex};
        bytes.clear();
        state_->changed.wait_for(lock, timeout, [&] { return !stream.empty() || state_->dead; });
        if (!stream.empty()) {
            bytes = std::exchange(stream, {});
            return ReadStatus::Data;
        }
        return state_->dead ? ReadStatus::Eof : ReadStatus::Timeout;
    }

    std::shared_ptr<ChildState> state_;
};

struct Spawner {
    std::mutex mutex;
    std::condition_variable spawned;
    std::vector<std::shared_ptr<ChildState>> children;
    std::optional<std::pair<std::string, int>> on_interrupt;

    std::unique_ptr<apogee::platform::ChildProcess> start(
        const apogee::platform::ChildCommand& command, std::string&) {
        auto state = std::make_shared<ChildState>();
        state->command = command;
        state->on_interrupt = on_interrupt;
        {
            const std::lock_guard lock{mutex};
            children.push_back(state);
        }
        spawned.notify_all();
        return std::make_unique<ScriptedChild>(state);
    }

    std::shared_ptr<ChildState> child(std::size_t n) {
        std::unique_lock lock{mutex};
        REQUIRE(spawned.wait_for(lock, kWait, [&] { return children.size() > n; }));
        return children.at(n);
    }

    /// The child whose command line holds `word`: jobs started together
    /// spawn on their own threads, in no set order.
    std::shared_ptr<ChildState> child_of(const std::string& word) {
        std::unique_lock lock{mutex};
        std::shared_ptr<ChildState> found;
        REQUIRE(spawned.wait_for(lock, kWait, [&] {
            for (const std::shared_ptr<ChildState>& state : children) {
                if (std::ranges::find(state->command.arguments, word) !=
                    state->command.arguments.end()) {
                    found = state;
                    return true;
                }
            }
            return false;
        }));
        return found;
    }
};

struct Fixture {
    std::shared_ptr<Spawner> spawner = std::make_shared<Spawner>();
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry registry{bus};
    std::unique_ptr<CommandDoor> door;
    apogee::secrets::DeviceView device;

    explicit Fixture(CommandDoorOptions options = {}) {
        options.child.program = "/opt/apogee";
        options.child.arguments = {"--config", "/srv/config.json"};
        options.start_child = [spawner = spawner](const apogee::platform::ChildCommand& c,
                                                  std::string& e) { return spawner->start(c, e); };
        options.classify = [](const std::vector<std::string>& argv) {
            return apogee::commands::remote_door(argv);
        };
        options.registry = &registry;
        options.limits.grace = std::chrono::milliseconds{300};
        door = std::make_unique<CommandDoor>(std::move(options));
        device.name = "phone";
    }

    std::string start(const std::vector<std::string>& argv) {
        HttpRequest request;
        request.method = "POST";
        request.body = nlohmann::json{{"argv", argv}}.dump();
        const HttpResponse response = door->start_job(request, device);
        REQUIRE(response.status == 202);
        return nlohmann::json::parse(response.body).at("job_id").get<std::string>();
    }

    /// The job's whole event stream from `after`, read to its end.
    std::string events(const std::string& id, std::optional<std::int64_t> after = {}) {
        HttpRequest request;
        if (after.has_value()) {
            request.query["after"] = std::to_string(*after);
        }
        const HttpResponse response = door->job_events(request, id);
        REQUIRE(response.status == 200);
        REQUIRE(response.content_type == "text/event-stream");
        // A run that never ends fails here rather than hanging the suite.
        std::string out;
        const auto deadline = std::chrono::steady_clock::now() + kWait;
        bool late = false;
        response.stream([&](std::string_view bytes) {
            out += bytes;
            late = std::chrono::steady_clock::now() >= deadline;
            return !late;
        });
        REQUIRE_FALSE(late);
        return out;
    }

    /// Waits for the job to end, as a device reconnecting later would find it.
    void wait_ended(const std::string& id) {
        const auto deadline = std::chrono::steady_clock::now() + kWait;
        while (record(id)["status"] == "running") {
            REQUIRE(std::chrono::steady_clock::now() < deadline);
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
    }

    nlohmann::json record(const std::string& id) {
        return nlohmann::json::parse(door->get_job(id).body);
    }
};

/// The `data:` lines of an SSE body, parsed, and their `id:`s.
struct Frames {
    std::vector<nlohmann::json> data;
    std::vector<std::int64_t> ids;
};

Frames frames(const std::string& body) {
    Frames out;
    std::size_t at = 0;
    while (at < body.size()) {
        const std::size_t end = body.find('\n', at);
        const std::string line = body.substr(at, end - at);
        at = end == std::string::npos ? body.size() : end + 1;
        if (line.starts_with("data: ")) {
            out.data.push_back(nlohmann::json::parse(line.substr(6)));
        } else if (line.starts_with("id: ")) {
            out.ids.push_back(std::stoll(line.substr(4)));
        }
    }
    return out;
}

std::vector<std::string> types(const Frames& f) {
    std::vector<std::string> out;
    for (const nlohmann::json& event : f.data) {
        out.push_back(event.at("type").get<std::string>());
    }
    return out;
}

}  // namespace

TEST_CASE("a streamed job's events arrive in order with seq, and a cursor replays after it",
          "[httpserver][door][jobs]") {
    Fixture fixture;
    const std::string id = fixture.start({"video", "generate", "a heron"});
    const std::shared_ptr<ChildState> child = fixture.spawner->child(0);
    // Asked for stream-json, under serve's root, the device's caller file
    // (62f) and its words after it.
    CHECK(child->command.program == "/opt/apogee");
    REQUIRE(child->command.arguments.size() == 9);
    CHECK(child->command.arguments.at(2) == "--scope-file");
    std::vector<std::string> rest = child->command.arguments;
    rest.erase(rest.begin() + 2, rest.begin() + 4);
    CHECK(rest == std::vector<std::string>{"--config", "/srv/config.json", "video", "generate",
                                           "a heron", "--output-format", "stream-json"});
    child->say("{\"type\":\"job\",\"verb\":\"video generate\"}\n{\"type\":\"step\",\"step\":1}\n");
    child->say("apogee video: a note on stderr\n", true);
    child->say("{\"type\":\"document\",\"document\":{\"status\":\"done\"}}\n");
    child->exit(0);

    const Frames all = frames(fixture.events(id));
    CHECK(types(all) == std::vector<std::string>{"job", "step", "document", "net_exit"});
    CHECK(all.ids == std::vector<std::int64_t>{1, 2, 3, 4});
    for (std::size_t i = 0; i < all.data.size(); ++i) {
        CHECK(all.data.at(i).at("seq") == static_cast<std::int64_t>(i + 1));
    }
    CHECK(all.data.back().at("code") == 0);
    CHECK(all.data.back().at("stderr_tail") == "apogee video: a note on stderr\n");

    const Frames after = frames(fixture.events(id, 2));
    CHECK(types(after) == std::vector<std::string>{"document", "net_exit"});
    CHECK(after.ids == std::vector<std::int64_t>{3, 4});

    const nlohmann::json record = fixture.record(id);
    CHECK(record["status"] == "succeeded");
    CHECK(record["words"] == "video generate");
    CHECK(record["exit"] == 0);
    CHECK(record["last_seq"] == 4);
    CHECK(record["document"]["status"] == "done");
    // The admin plane sees it as a `command` job.
    const std::optional<apogee::httpserver::JobRecord> admin = fixture.registry.get(id);
    REQUIRE(admin.has_value());
    CHECK(admin->kind == "command");
    CHECK(admin->status == apogee::httpserver::JobStatus::Succeeded);
}

TEST_CASE("a text job is relayed as notices after a job line marked relay, its notes too",
          "[httpserver][door][jobs]") {
    Fixture fixture;
    const std::string id = fixture.start({"graph", "build", "src"});
    const std::shared_ptr<ChildState> child = fixture.spawner->child(0);
    CHECK(child->command.arguments.back() == "src");  // no stream flag for a text verb
    child->say("apogee graph: building src's graph\n", true);
    child->say("built 3 files\n\nnot { json\n");
    child->say("a diagnostic\n", true);
    child->exit(1);
    const Frames all = frames(fixture.events(id));
    REQUIRE(types(all) ==
            std::vector<std::string>{"job", "notice", "notice", "notice", "net_exit"});
    CHECK(all.data.at(0).at("relay") == true);
    CHECK(all.data.at(0).at("verb") == "graph build");
    CHECK(all.data.at(1).at("text") == "apogee graph: building src's graph");
    CHECK(all.data.at(2).at("text") == "built 3 files");
    CHECK(all.data.at(3).at("text") == "not { json");
    CHECK(all.data.back().at("code") == 1);
    CHECK(all.data.back().at("stderr_tail") ==
          "apogee graph: building src's graph\na diagnostic\n");
    CHECK(fixture.record(id)["status"] == "failed");
}

TEST_CASE("a cursor older than what is kept gets net_replay_gap, then the kept lines",
          "[httpserver][door][jobs]") {
    CommandDoorOptions options;
    options.limits.job_lines = 3;
    Fixture fixture{std::move(options)};
    const std::string id = fixture.start({"models", "pull", "org/m"});
    const std::shared_ptr<ChildState> child = fixture.spawner->child(0);
    for (int i = 1; i <= 6; ++i) {
        child->say("{\"type\":\"bytes\",\"done\":" + std::to_string(i) + "}\n");
    }
    child->exit(0);
    fixture.wait_ended(id);
    const Frames all = frames(fixture.events(id, 1));
    REQUIRE(types(all) == std::vector<std::string>{"net_replay_gap", "bytes", "bytes", "net_exit"});
    CHECK(all.data.front().at("from") == 2);
    CHECK(all.data.front().at("to") == 4);
    CHECK(all.ids == std::vector<std::int64_t>{5, 6, 7});
    // A cursor inside the window replays without a gap.
    CHECK(types(frames(fixture.events(id, 5))) == std::vector<std::string>{"bytes", "net_exit"});
}

TEST_CASE("a cancel is the interrupt, the stream ends on its own error, 130 and net_exit",
          "[httpserver][door][jobs]") {
    Fixture fixture;
    fixture.spawner->on_interrupt = std::pair{
        std::string{"{\"type\":\"error\",\"message\":\"cancelled -- nothing was written\"}\n"},
        130};
    const std::string id = fixture.start({"video", "generate", "a heron"});
    const std::shared_ptr<ChildState> child = fixture.spawner->child(0);
    child->say("{\"type\":\"job\",\"verb\":\"video generate\"}\n");
    const HttpResponse cancelled = fixture.door->cancel_job(id);
    CHECK(cancelled.status == 200);
    const Frames all = frames(fixture.events(id));
    CHECK(types(all) == std::vector<std::string>{"job", "error", "net_exit"});
    CHECK(all.data.at(1).at("message") == "cancelled -- nothing was written");
    CHECK(all.data.back().at("code") == 130);
    CHECK_FALSE(all.data.back().contains("signal"));
    CHECK(child->interrupted);
    CHECK_FALSE(child->terminated);
    CHECK(fixture.record(id)["status"] == "cancelled");
    CHECK(fixture.registry.get(id)->status == apogee::httpserver::JobStatus::Cancelled);
}

TEST_CASE("cancel wins over a later failure, and a child deaf to the interrupt is terminated",
          "[httpserver][door][jobs]") {
    Fixture fixture;
    const std::string id = fixture.start({"embed", "ingest", "c"});
    const std::shared_ptr<ChildState> child = fixture.spawner->child(0);
    (void)fixture.door->cancel_job(id);
    // The child ignores the interrupt; the grace runs out and it is ended.
    const Frames all = frames(fixture.events(id));
    CHECK(child->interrupted);
    CHECK(child->terminated);
    CHECK(all.data.back().at("type") == "net_exit");
    CHECK(all.data.back().at("signal") == "SIGTERM");
    CHECK(all.data.back().at("code") == 143);
    CHECK(fixture.record(id)["status"] == "cancelled");

    // The admin plane's cancel reaches the child too: the job's token.
    const std::string second = fixture.start({"embed", "ingest", "d"});
    const std::shared_ptr<ChildState> other = fixture.spawner->child(1);
    {
        const std::lock_guard lock{other->mutex};
        other->on_interrupt = std::pair{std::string{}, 1};
    }
    (void)fixture.registry.cancel(second);
    (void)fixture.events(second);
    CHECK(other->interrupted);
    CHECK(fixture.record(second)["status"] == "cancelled");
}

TEST_CASE("two jobs run at once, a third is refused busy naming them", "[httpserver][door][jobs]") {
    Fixture fixture;
    const std::string first = fixture.start({"models", "pull", "org/a"});
    const std::string second = fixture.start({"graph", "build", "x"});
    HttpRequest request;
    request.body = R"({"argv":["datasets","pull","org/d"]})";
    const HttpResponse busy = fixture.door->start_job(request, fixture.device);
    CHECK(busy.status == 409);
    const nlohmann::json body = nlohmann::json::parse(busy.body);
    CHECK(body["error"]["type"] == "busy");
    const std::string said = body["error"]["message"];
    CHECK(said.find(first) != std::string::npos);
    CHECK(said.find(second) != std::string::npos);
    CHECK(said.find("models pull") != std::string::npos);
    // One ends; the next starts.
    fixture.spawner->child_of("org/a")->exit(0);
    (void)fixture.events(first);
    CHECK(fixture.door->start_job(request, fixture.device).status == 202);

    const nlohmann::json listed = nlohmann::json::parse(fixture.door->list_jobs().body);
    CHECK(listed["data"].size() == 3);

    // A refused verb is never started, and a stream job with another format
    // is refused.
    request.body = R"({"argv":["reset"]})";
    CHECK(fixture.door->start_job(request, fixture.device).status == 403);
    fixture.spawner->child_of("x")->exit(0);
    request.body = R"({"argv":["models","pull","x","--output-format","json"]})";
    CHECK(fixture.door->start_job(request, fixture.device).status == 400);
    // The third job's child starts on its own thread: waited for before
    // counting, so the count says only that no refused verb started one.
    const std::shared_ptr<ChildState> third = fixture.spawner->child_of("org/d");
    {
        const std::lock_guard lock{fixture.spawner->mutex};
        CHECK(fixture.spawner->children.size() == 3);
    }
    third->exit(0);
}

TEST_CASE("serve's stop interrupts every job, recorded cancelled", "[httpserver][door][jobs]") {
    Fixture fixture;
    fixture.spawner->on_interrupt = std::pair{std::string{}, 130};
    const std::string id = fixture.start({"train", "run", "x"});
    (void)fixture.spawner->child(0);
    fixture.door->stop_all();
    CHECK(fixture.spawner->child(0)->interrupted);
    CHECK(fixture.record(id)["status"] == "cancelled");
    CHECK(fixture.record(id)["exit"] == 130);
}

TEST_CASE("an app's job child is handed its grant, and an app sees its own jobs alone",
          "[httpserver][door][jobs][59f]") {
    Fixture fixture;
    apogee::secrets::DeviceView app;
    app.name = "portfolio";
    app.kind = "app";
    app.device = "this machine";
    app.scope = apogee::secrets::AppScope{.backends = {"mock"}, .commands = {"graph"}};
    apogee::secrets::DeviceView other = app;
    other.name = "notes";

    HttpRequest request;
    request.method = "POST";
    request.body = nlohmann::json{{"argv", {"graph", "build", "src"}}}.dump();
    const HttpResponse started = fixture.door->start_job(request, app);
    REQUIRE(started.status == 202);
    const std::string id = nlohmann::json::parse(started.body).at("job_id").get<std::string>();
    const std::shared_ptr<ChildState> child = fixture.spawner->child(0);
    // The grant on the hidden root flag, before the app's words.
    REQUIRE(child->command.arguments.size() == 7);
    CHECK(child->command.arguments.at(2) == "--scope-file");
    const std::filesystem::path file = child->command.arguments.at(3);
    CHECK(std::vector<std::string>(child->command.arguments.begin() + 4,
                                   child->command.arguments.end()) ==
          std::vector<std::string>{"graph", "build", "src"});
    std::string error;
    const auto grant = apogee::httpserver::read_scope_file(file, error);
    REQUIRE(grant.has_value());
    CHECK(grant->app == "portfolio");
    CHECK(grant->scope == *app.scope);

    // Another app learns nothing of it; the person's device sees it.
    const auto listed = [&](const apogee::secrets::DeviceView& who) {
        return nlohmann::json::parse(fixture.door->list_jobs(who).body)["data"].size();
    };
    CHECK(listed(app) == 1);
    CHECK(listed(other) == 0);
    CHECK(listed(fixture.device) == 1);
    CHECK(fixture.door->get_job(id, other).status == 404);
    CHECK(fixture.door->job_events(HttpRequest{}, id, other).status == 404);
    CHECK(fixture.door->cancel_job(id, other).status == 404);
    CHECK(fixture.door->get_job(id, app).status == 200);

    child->exit(0);
    fixture.wait_ended(id);
    // Gone once the child has.
    const auto deadline = std::chrono::steady_clock::now() + kWait;
    while (std::filesystem::exists(file) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    CHECK_FALSE(std::filesystem::exists(file));
}
