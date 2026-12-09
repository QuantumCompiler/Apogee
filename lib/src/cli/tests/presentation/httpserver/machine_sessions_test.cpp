#include "httpserver/machine_sessions.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "httpserver/machine_link.h"
#include "httpserver/scope_file.h"
#include "platform/child_process.h"
#include "secrets/devices.h"
#include "support/env_guard.h"

/// The relay of the machine mode over the network (59b), with no port and no
/// process: an in-memory link per device and a fake child that speaks when
/// the test says. Drop, replay, the gap, the hold, dedup, arbitration,
/// unattended waiting, revocation and the launch allow-list.
namespace {

using apogee::httpserver::LinkRead;
using apogee::httpserver::MachineLink;
using apogee::httpserver::MachineSessions;
using apogee::httpserver::MachineSessionsOptions;
using nlohmann::json;
using namespace std::chrono_literals;

constexpr auto kWait = 5s;

/// A child that answers when the test says, its stdin read line by line.
struct ChildState {
    std::mutex mutex;
    std::condition_variable changed;
    std::string out;
    std::string err;
    std::vector<std::string> lines;
    std::string partial;
    bool stdin_closed = false;
    bool dead = false;
    bool exit_on_close = true;
    int code = 0;

    void say(const json& event) {
        {
            const std::lock_guard lock{mutex};
            out += event.dump() + "\n";
        }
        changed.notify_all();
    }

    void die(std::string stderr_line, int status) {
        {
            const std::lock_guard lock{mutex};
            err += stderr_line + "\n";
            dead = true;
            code = status;
        }
        changed.notify_all();
    }

    /// The `n`-th line written to the child's stdin, once it is there.
    std::optional<json> line(std::size_t n) {
        std::unique_lock lock{mutex};
        if (!changed.wait_for(lock, kWait, [&] { return lines.size() > n; })) {
            return std::nullopt;
        }
        return json::parse(lines[n]);
    }

    /// The same line as the relay wrote it, byte for byte.
    std::optional<std::string> raw_line(std::size_t n) {
        std::unique_lock lock{mutex};
        if (!changed.wait_for(lock, kWait, [&] { return lines.size() > n; })) {
            return std::nullopt;
        }
        return lines[n];
    }

    std::size_t written() {
        const std::lock_guard lock{mutex};
        return lines.size();
    }

    bool wait_closed() {
        std::unique_lock lock{mutex};
        return changed.wait_for(lock, kWait, [&] { return stdin_closed; });
    }
};

class LiveChild final : public apogee::platform::ChildProcess {
public:
    explicit LiveChild(std::shared_ptr<ChildState> state) : state_{std::move(state)} {}

    bool write_stdin(std::string_view bytes) override {
        const std::lock_guard lock{state_->mutex};
        if (state_->stdin_closed || state_->dead) {
            return false;
        }
        state_->partial += bytes;
        for (std::size_t end = state_->partial.find('\n'); end != std::string::npos;
             end = state_->partial.find('\n')) {
            state_->lines.push_back(state_->partial.substr(0, end));
            state_->partial.erase(0, end + 1);
        }
        state_->changed.notify_all();
        return true;
    }

    void close_stdin() override {
        {
            const std::lock_guard lock{state_->mutex};
            state_->stdin_closed = true;
            if (state_->exit_on_close) {
                state_->dead = true;
            }
        }
        state_->changed.notify_all();
    }

    apogee::platform::ReadStatus read_stdout(std::string& out,
                                             std::chrono::milliseconds timeout) override {
        std::unique_lock lock{state_->mutex};
        out.clear();
        state_->changed.wait_for(lock, timeout,
                                 [&] { return !state_->out.empty() || state_->dead; });
        if (!state_->out.empty()) {
            out = std::exchange(state_->out, {});
            return apogee::platform::ReadStatus::Data;
        }
        return state_->dead ? apogee::platform::ReadStatus::Eof
                            : apogee::platform::ReadStatus::Timeout;
    }

    apogee::platform::ReadStatus read_stderr(std::string& out,
                                             std::chrono::milliseconds timeout) override {
        std::unique_lock lock{state_->mutex};
        out.clear();
        state_->changed.wait_for(lock, timeout,
                                 [&] { return !state_->err.empty() || state_->dead; });
        if (!state_->err.empty()) {
            out = std::exchange(state_->err, {});
            return apogee::platform::ReadStatus::Data;
        }
        return state_->dead ? apogee::platform::ReadStatus::Eof
                            : apogee::platform::ReadStatus::Timeout;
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
            state_->dead = true;
        }
        state_->changed.notify_all();
    }

private:
    std::shared_ptr<ChildState> state_;
};

/// Hands out live children and records how each was started.
struct Spawner {
    std::mutex mutex;
    std::vector<apogee::platform::ChildCommand> commands;
    std::vector<std::shared_ptr<ChildState>> children;
    std::condition_variable spawned;

    std::unique_ptr<apogee::platform::ChildProcess> start(
        const apogee::platform::ChildCommand& command, std::string&) {
        auto state = std::make_shared<ChildState>();
        {
            const std::lock_guard lock{mutex};
            commands.push_back(command);
            children.push_back(state);
        }
        spawned.notify_all();
        return std::make_unique<LiveChild>(state);
    }

    std::shared_ptr<ChildState> child(std::size_t n) {
        std::unique_lock lock{mutex};
        REQUIRE(spawned.wait_for(lock, kWait, [&] { return children.size() > n; }));
        return children[n];
    }

    std::size_t count() {
        const std::lock_guard lock{mutex};
        return children.size();
    }
};

/// One device's connection, in memory.
class MemoryLink final : public MachineLink {
public:
    explicit MemoryLink(std::string name) : name_{std::move(name)} {}

    bool send(std::string_view line) override {
        {
            const std::lock_guard lock{mutex_};
            if (closed_) {
                return false;
            }
            sent_.push_back(json::parse(line));
        }
        changed_.notify_all();
        return true;
    }

    LinkRead receive(std::string& line, std::chrono::milliseconds timeout) override {
        std::unique_lock lock{mutex_};
        changed_.wait_for(lock, timeout, [&] { return !inbox_.empty() || closed_; });
        if (!inbox_.empty()) {
            line = std::move(inbox_.front());
            inbox_.pop_front();
            return LinkRead::Line;
        }
        return closed_ ? LinkRead::Closed : LinkRead::Timeout;
    }

    void close(std::string_view reason) override {
        {
            const std::lock_guard lock{mutex_};
            if (!closed_) {
                close_reason_ = std::string{reason};
            }
            closed_ = true;
        }
        changed_.notify_all();
    }

    std::string device() const override {
        return name_;
    }

    bool admitted() override {
        return admitted_.load();
    }

    std::optional<apogee::secrets::DeviceView> credential() override {
        const std::lock_guard lock{mutex_};
        return view_;
    }

    /// Who this link is, as the gate would say it at its next line (59f).
    void set_view(apogee::secrets::DeviceView view) {
        const std::lock_guard lock{mutex_};
        view_ = std::move(view);
    }

    // --- the test's side ---------------------------------------------------

    void push(const json& line) {
        {
            const std::lock_guard lock{mutex_};
            inbox_.push_back(line.dump());
        }
        changed_.notify_all();
    }

    void push_raw(std::string line) {
        {
            const std::lock_guard lock{mutex_};
            inbox_.push_back(std::move(line));
        }
        changed_.notify_all();
    }

    /// The first event at or after `from` that `match` takes, waiting for it.
    std::optional<json> wait_for(const std::function<bool(const json&)>& match,
                                 std::size_t from = 0) {
        std::unique_lock lock{mutex_};
        std::optional<json> found;
        changed_.wait_for(lock, kWait, [&] {
            for (std::size_t i = from; i < sent_.size(); ++i) {
                if (match(sent_[i])) {
                    found = sent_[i];
                    return true;
                }
            }
            return false;
        });
        return found;
    }

    std::optional<json> wait_type(std::string_view type, std::size_t from = 0) {
        return wait_for([&](const json& e) { return e.value("type", "") == type; }, from);
    }

    std::vector<json> sent() {
        const std::lock_guard lock{mutex_};
        return sent_;
    }

    bool wait_closed() {
        std::unique_lock lock{mutex_};
        return changed_.wait_for(lock, kWait, [&] { return closed_; });
    }

    std::string close_reason() {
        const std::lock_guard lock{mutex_};
        return close_reason_;
    }

    /// The device drops: its connection ends, with nothing said.
    void drop() {
        close("dropped");
    }

    std::atomic<bool> admitted_{true};

private:
    std::string name_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::string> inbox_;
    std::vector<json> sent_;
    bool closed_ = false;
    std::string close_reason_;
    std::optional<apogee::secrets::DeviceView> view_;
};

/// A link served on a thread of its own, as httplib serves each connection.
struct Served {
    std::shared_ptr<MemoryLink> link;
    std::thread thread;

    Served(MachineSessions& sessions, std::string name)
        : link{std::make_shared<MemoryLink>(std::move(name))} {
        thread = std::thread{[&sessions, l = link] { sessions.serve(*l); }};
    }

    ~Served() {
        link->close("test over");
        if (thread.joinable()) {
            thread.join();
        }
    }

    Served(const Served&) = delete;
    Served& operator=(const Served&) = delete;
    Served(Served&&) = delete;
    Served& operator=(Served&&) = delete;

    MemoryLink* operator->() const {
        return link.get();
    }
};

struct Fixture {
    apogee::testing::TempDir work{"machine-sessions-" + std::to_string(std::random_device{}())};
    Spawner spawner;
    std::unique_ptr<MachineSessions> sessions;

    explicit Fixture(
        std::size_t replay_bytes = std::size_t{8} * 1024 * 1024, std::size_t max_sessions = 16,
        std::function<std::shared_ptr<void>(apogee::platform::ChildProcess&, const std::string&)>
            channel = {},
        const std::function<void(MachineSessionsOptions&)>& adjust = {}) {
        std::filesystem::create_directories(work.path() / "project" / "sub");
        std::filesystem::create_directories(work.path() / "elsewhere");
        MachineSessionsOptions options;
        options.child.program = "/bin/apogee";
        options.child.arguments = {"--config", "/cfg/config.json"};
        options.workspaces = {work.path() / "project"};
        options.replay_bytes = replay_bytes;
        options.open_timeout = 5s;
        options.max_sessions = max_sessions;
        if (channel) {
            // The gate a member's session is metered by (63c) is not this
            // fixture's concern.
            options.channel = [channel = std::move(channel)](
                                  apogee::platform::ChildProcess& child, const std::string& caller,
                                  const std::shared_ptr<apogee::harness::CallGate>&) {
                return channel(child, caller);
            };
        }
        options.start_child = [this](const apogee::platform::ChildCommand& command,
                                     std::string& error) { return spawner.start(command, error); };
        if (adjust) {
            adjust(options);
        }
        sessions = std::make_unique<MachineSessions>(std::move(options));
    }

    ~Fixture() {
        sessions->end_all(1s);
    }

    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    Fixture(Fixture&&) = delete;
    Fixture& operator=(Fixture&&) = delete;

    /// A new chat opened from `link`: the child started, its `session` said.
    std::shared_ptr<ChildState> open(Served& served, json connect = json::object(),
                                     std::string chat_id = "c1") {
        const std::size_t n = spawner.count();
        connect["type"] = "net_connect";
        if (!connect.contains("session")) {
            connect["session"] = "new";
        }
        served->push(connect);
        std::shared_ptr<ChildState> child = spawner.child(n);
        json session{
            {"type", "session"}, {"protocol_version", 1}, {"model", "mock"}, {"next_turn", 1}};
        if (!chat_id.empty()) {
            session["chat_id"] = chat_id;
        }
        child->say(session);
        REQUIRE(served->wait_type("net_connected"));
        return child;
    }
};

json event(std::string type, int turn, json extra = json::object()) {
    extra["type"] = std::move(type);
    extra["turn"] = turn;
    return extra;
}

std::vector<std::int64_t> seqs(const std::vector<json>& events) {
    std::vector<std::int64_t> out;
    for (const json& e : events) {
        if (e.contains("seq")) {
            out.push_back(e["seq"].get<std::int64_t>());
        }
    }
    return out;
}

}  // namespace

TEST_CASE("a new chat relays the stdio stream, session first, each event with a seq",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);

    // Started as the binary's own chat in machine mode, in the workspace.
    {
        const std::lock_guard lock{fixture.spawner.mutex};
        const apogee::platform::ChildCommand& command = fixture.spawner.commands.at(0);
        CHECK(command.program == "/bin/apogee");
        CHECK(command.arguments == std::vector<std::string>{"--config", "/cfg/config.json", "chat",
                                                            "--input-format", "stream-json",
                                                            "--output-format", "stream-json",
                                                            "--tools", "--device-tools"});
        CHECK(std::filesystem::equivalent(command.working_directory,
                                          fixture.work.path() / "project"));
    }
    const std::vector<json> opened = phone->sent();
    REQUIRE(opened.size() == 2);
    CHECK(opened[0]["type"] == "session");
    CHECK(opened[0]["seq"] == 1);
    CHECK(opened[0]["chat_id"] == "c1");
    CHECK(opened[1]["type"] == "net_connected");
    CHECK(opened[1]["session"] == "c1");
    CHECK(opened[1]["command"] == "chat");
    CHECK(opened[1]["state"] == "idle");
    CHECK(opened[1]["last_seq"] == 1);
    CHECK(opened[1]["device"] == "phone");
    CHECK_FALSE(opened[1].contains("seq"));

    // A user line reaches the child with its line_id stripped.
    phone->push(json{{"type", "user"}, {"text", "hi"}, {"line_id", "a1"}});
    const std::optional<json> written = child->line(0);
    REQUIRE(written);
    CHECK(*written == json{{"type", "user"}, {"text", "hi"}});

    child->say(event("thinking", 1));
    child->say(event("answer_start", 1));
    child->say(event("answer_delta", 1, {{"text", "mock response"}}));
    child->say(event("answer_end", 1));
    child->say(event("result", 1,
                     {{"text", "mock response"}, {"model", "mock"}, {"finish_reason", "stop"}}));
    REQUIRE(phone->wait_type("result"));
    const std::vector<json> all = phone->sent();
    CHECK(seqs(all) == std::vector<std::int64_t>{1, 2, 3, 4, 5, 6});
    for (const json& e : all) {
        if (e["type"] != "session" && !e["type"].get<std::string>().starts_with("net_")) {
            CHECK(e["turn"] == 1);
        }
    }
}

TEST_CASE("a drop mid-turn leaves the child running, and a cursor replays what was missed once",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    std::shared_ptr<ChildState> child;
    {
        Served phone{*fixture.sessions, "phone"};
        child = fixture.open(phone);
        phone->push(json{{"type", "user"}, {"text", "slow"}});
        REQUIRE(child->line(0));
        child->say(event("thinking", 1));
        child->say(event("answer_start", 1));
        REQUIRE(phone->wait_type("answer_start"));
        phone->drop();
    }
    // The drop never closed the child's stdin: the turn runs on.
    CHECK_FALSE(child->stdin_closed);
    child->say(event("answer_delta", 1, {{"text", "late"}}));
    child->say(event("answer_end", 1));
    child->say(
        event("result", 1, {{"text", "late"}, {"model", "mock"}, {"finish_reason", "stop"}}));

    // Seq 1 session, 2 thinking, 3 answer_start were held; the rest replays.
    Served again{*fixture.sessions, "phone"};
    std::this_thread::sleep_for(50ms);
    again->push(json{{"type", "net_connect"}, {"session", "c1"}, {"after", 3}});
    REQUIRE(again->wait_type("net_connected"));
    const std::vector<json> replay = again->sent();
    CHECK(seqs(replay) == std::vector<std::int64_t>{4, 5, 6});
    CHECK(replay.back()["type"] == "net_connected");
    CHECK(replay.back()["last_seq"] == 6);
    CHECK(replay.back()["state"] == "idle");
    // Once each.
    std::size_t results = 0;
    for (const json& e : replay) {
        if (e["type"] == "result") {
            ++results;
        }
    }
    CHECK(results == 1);
    CHECK(fixture.spawner.count() == 1);
}

TEST_CASE("a cursor older than the log gets session, the gap and the kept events",
          "[httpserver][machine_network][59b]") {
    Fixture fixture{/*replay_bytes=*/400};
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    for (int turn = 1; turn <= 4; ++turn) {
        phone->push(json{{"type", "user"}, {"text", "t"}});
        REQUIRE(child->line(static_cast<std::size_t>(turn - 1)));
        child->say(event("answer_delta", turn, {{"text", std::string(60, 'x')}}));
        child->say(
            event("result", turn,
                  {{"text", std::string(60, 'x')}, {"model", "m"}, {"finish_reason", "stop"}}));
        REQUIRE(phone->wait_for([&](const json& e) {
            return e.value("type", "") == "result" && e.value("turn", 0) == turn;
        }));
    }
    Served laptop{*fixture.sessions, "laptop"};
    laptop->push(json{{"type", "net_connect"}, {"session", "c1"}, {"after", 1}});
    REQUIRE(laptop->wait_type("net_connected"));
    const std::vector<json> replay = laptop->sent();
    REQUIRE(replay.size() >= 3);
    CHECK(replay[0]["type"] == "session");
    CHECK(replay[1]["type"] == "net_replay_gap");
    CHECK(replay[1]["from"] == 2);
    const std::int64_t to = replay[1]["to"].get<std::int64_t>();
    CHECK(to >= 2);
    CHECK(replay[1]["read"].get<std::string>().find("chats show c1") != std::string::npos);
    CHECK(replay[2]["seq"] == to + 1);
    CHECK(replay.back()["last_seq"] == 9);
}

TEST_CASE("lines are held while a turn runs, and written in order as it ends",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    phone->push(json{{"type", "user"}, {"text", "one"}});
    REQUIRE(child->line(0));
    phone->push(json{{"type", "set"}, {"think", "off"}});
    phone->push(json{{"type", "user"}, {"text", "two"}});
    phone->push(json{{"type", "cancel"}});
    // A cancel goes at once; the rest waits for the turn.
    const std::optional<json> cancel = child->line(1);
    REQUIRE(cancel);
    CHECK((*cancel)["type"] == "cancel");
    std::this_thread::sleep_for(100ms);
    CHECK(child->written() == 2);
    child->say(event("result", 1, {{"text", ""}, {"model", "m"}, {"finish_reason", "cancelled"}}));
    const std::optional<json> set = child->line(2);
    const std::optional<json> two = child->line(3);
    REQUIRE(set);
    REQUIRE(two);
    CHECK((*set)["type"] == "set");
    CHECK((*two)["text"] == "two");
}

TEST_CASE("a resend of a seen line_id is dropped", "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    phone->push(json{{"type", "attach"}, {"path", "a.txt"}, {"line_id", "x"}});
    phone->push(json{{"type", "attach"}, {"path", "a.txt"}, {"line_id", "x"}});
    phone->push(json{{"type", "attach"}, {"path", "b.txt"}, {"line_id", "y"}});
    const std::optional<json> b = child->line(1);
    REQUIRE(b);
    CHECK((*b)["path"] == "b.txt");
    std::this_thread::sleep_for(50ms);
    CHECK(child->written() == 2);
}

TEST_CASE("net_end closes the child's stdin; net_leave only detaches",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    child->exit_on_close = false;
    phone->push(json{{"type", "net_leave"}});
    std::this_thread::sleep_for(100ms);
    CHECK_FALSE(child->stdin_closed);
    CHECK(fixture.sessions->listing()["sessions"].size() == 1);
    CHECK(fixture.sessions->listing()["sessions"][0]["devices"].empty());
    phone->push(json{{"type", "net_connect"}, {"session", "c1"}});
    REQUIRE(
        phone->wait_for([](const json& e) { return e.value("type", "") == "net_connected"; }, 3));
    phone->push(json{{"type", "net_end"}});
    CHECK(child->wait_closed());
}

TEST_CASE("the first answer is taken and every other device is told net_answered",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    Served laptop{*fixture.sessions, "laptop"};
    laptop->push(json{{"type", "net_connect"}, {"session", "c1"}});
    REQUIRE(laptop->wait_type("net_connected"));

    phone->push(json{{"type", "user"}, {"text", "write it"}});
    REQUIRE(child->line(0));
    const json question =
        event("question", 1,
              {{"kind", "permission"},
               {"tool", "write_file"},
               {"target", "notes.txt"},
               {"questions", json::array({{{"header", "Permission"}, {"question", "Allow?"}}})}});
    child->say(question);
    REQUIRE(phone->wait_type("question"));
    REQUIRE(laptop->wait_type("question"));
    const std::int64_t question_seq = phone->wait_type("question")->at("seq");

    laptop->push(json{{"type", "answer"}, {"text", "yes"}});
    const std::optional<json> answer = child->line(1);
    REQUIRE(answer);
    CHECK(*answer == json{{"type", "answer"}, {"text", "yes"}});
    const std::optional<json> told = phone->wait_type("net_answered");
    REQUIRE(told);
    CHECK((*told)["question_seq"] == question_seq);
    CHECK((*told)["device"] == "laptop");
    CHECK(told->contains("seq"));

    // A later answer from the other device is not written; it is told again.
    const std::size_t before = phone->sent().size();
    phone->push(json{{"type", "answer"}, {"text", "no"}});
    REQUIRE(phone->wait_type("net_answered", before));
    std::this_thread::sleep_for(50ms);
    CHECK(child->written() == 2);
}

TEST_CASE("an unattended question waits, listed, never evicted, and a later device answers it",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    std::shared_ptr<ChildState> child;
    {
        Served phone{*fixture.sessions, "phone"};
        child = fixture.open(phone);
        phone->push(json{{"type", "user"}, {"text", "write it"}});
        REQUIRE(child->line(0));
        phone->push(json{{"type", "net_leave"}});
        std::this_thread::sleep_for(50ms);
    }
    child->say(event("question", 1,
                     {{"kind", "permission"},
                      {"tool", "write_file"},
                      {"target", "notes.txt"},
                      {"questions", json::array({{{"header", "Permission"}}})}}));
    json listing;
    for (int i = 0; i < 100; ++i) {
        listing = fixture.sessions->listing();
        if (listing["sessions"][0]["state"] == "waiting") {
            break;
        }
        std::this_thread::sleep_for(10ms);
    }
    const json& listed = listing["sessions"][0];
    CHECK(listed["id"] == "c1");
    CHECK(listed["command"] == "chat");
    CHECK(listed["state"] == "waiting");
    CHECK(listed["devices"].empty());
    CHECK(listed["question"]["kind"] == "permission");
    CHECK(listed["question"]["tool"] == "write_file");
    CHECK(listed["question"]["target"] == "notes.txt");
    CHECK(listed["question"]["header"] == "Permission");
    CHECK(listed["question"]["seq"] == 2);
    // Far past any TTL: a waiting question is never evicted.
    CHECK(fixture.sessions->evict_idle(1min, std::chrono::steady_clock::now() + 24h) == 0);
    CHECK_FALSE(child->stdin_closed);

    Served laptop{*fixture.sessions, "laptop"};
    laptop->push(json{{"type", "net_connect"}, {"session", "c1"}});
    REQUIRE(laptop->wait_type("net_connected"));
    REQUIRE(laptop->wait_type("question"));
    laptop->push(json{{"type", "answer"}, {"text", "yes"}});
    REQUIRE(child->line(1));
    child->say(event("result", 1, {{"text", "done"}, {"model", "m"}, {"finish_reason", "stop"}}));
    REQUIRE(laptop->wait_type("result"));
    CHECK(fixture.sessions->listing()["sessions"][0]["state"] == "idle");
    // Idle with nobody attached is evicted once its TTL passes.
    laptop->push(json{{"type", "net_leave"}});
    std::this_thread::sleep_for(50ms);
    CHECK(fixture.sessions->evict_idle(1min, std::chrono::steady_clock::now() + 2min) == 1);
    CHECK(child->wait_closed());
}

TEST_CASE("a device revoked while attached is refused and closed, and the session runs on",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    Served laptop{*fixture.sessions, "laptop"};
    laptop->push(json{{"type", "net_connect"}, {"session", "c1"}});
    REQUIRE(laptop->wait_type("net_connected"));

    phone->admitted_ = false;
    child->say(json{{"type", "notice"}, {"text", "between turns"}});
    const std::optional<json> refused = phone->wait_type("net_refused");
    REQUIRE(refused);
    CHECK((*refused)["reason"] == "device revoked");
    CHECK(phone->wait_closed());
    REQUIRE(laptop->wait_type("notice"));
    CHECK_FALSE(child->stdin_closed);
    const json listed = fixture.sessions->listing()["sessions"][0];
    CHECK(listed["devices"] == json::array({"laptop"}));
}

TEST_CASE("a revoked device's lines are dropped before the child reads them",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    phone->admitted_ = false;
    phone->push(json{{"type", "user"}, {"text", "after revoke"}});
    REQUIRE(phone->wait_type("net_refused"));
    CHECK(phone->wait_closed());
    std::this_thread::sleep_for(50ms);
    CHECK(child->written() == 0);
}

TEST_CASE("the launch is held to its allow-list", "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};

    const auto refusal = [&](json connect) {
        const std::size_t from = phone->sent().size();
        connect["type"] = "net_connect";
        phone->push(connect);
        const std::optional<json> refused = phone->wait_type("net_refused", from);
        REQUIRE(refused);
        return (*refused)["reason"].get<std::string>();
    };
    CHECK(refusal({{"session", "new"}, {"permission_mode", "bypass"}}).find("bypass") !=
          std::string::npos);
    CHECK(refusal({{"session", "new"}, {"command", "complete"}}).find("chat or execute") !=
          std::string::npos);
    CHECK(refusal({{"session", "new"}, {"cwd", (fixture.work.path() / "elsewhere").string()}})
              .find("--workspace") != std::string::npos);
    CHECK(refusal({{"session", "new"},
                   {"cwd", (fixture.work.path() / "project" / ".." / "elsewhere").string()}})
              .find("--workspace") != std::string::npos);
    CHECK(refusal({{"session", "new"}, {"model", 7}}).find("model") != std::string::npos);
    CHECK(refusal({}).find("session") != std::string::npos);
    CHECK(fixture.spawner.count() == 0);
    phone->push(json{{"type", "user"}, {"text", "no session"}});
    CHECK(phone->wait_for([](const json& e) {
        return e.value("type", "") == "net_refused" &&
               e["reason"].get<std::string>().find("net_connect") != std::string::npos;
    }));

    // The options a launch may carry, each as its flag.
    std::shared_ptr<ChildState> child =
        fixture.open(phone, {{"command", "execute"},
                             {"model", "mock"},
                             {"suite", "duo"},
                             {"permission_mode", "accept-edits"},
                             {"cwd", (fixture.work.path() / "project" / "sub").string()},
                             {"allow_bypass", true}});
    const std::lock_guard lock{fixture.spawner.mutex};
    const apogee::platform::ChildCommand& command = fixture.spawner.commands.at(0);
    CHECK(command.arguments ==
          std::vector<std::string>{"--config", "/cfg/config.json", "execute", "--input-format",
                                   "stream-json", "--output-format", "stream-json", "--tools",
                                   "--device-tools", "--model=mock", "--suite=duo",
                                   "--permission-mode=accept-edits"});
    CHECK(std::filesystem::equivalent(command.working_directory,
                                      fixture.work.path() / "project" / "sub"));
}

TEST_CASE("past --max-sessions a new one is refused by name, and attaching still works",
          "[httpserver][machine_network][59b][59c]") {
    Fixture fixture{std::size_t{8} * 1024 * 1024, 1};
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    Served laptop{*fixture.sessions, "laptop"};
    laptop->push(json{{"type", "net_connect"}, {"session", "new"}});
    const std::optional<json> refused = laptop->wait_type("net_refused");
    REQUIRE(refused);
    CHECK((*refused)["reason"] ==
          "this server runs at most 1 network session at once (serve --max-sessions) -- attach "
          "to a live one, or end one");
    // Attaching to the live one always works.
    laptop->push(json{{"type", "net_connect"}, {"session", "c1"}});
    CHECK(laptop->wait_type("net_connected"));
    CHECK(fixture.spawner.count() == 1);
}

TEST_CASE("a saved chat with no live child is resumed as --resume",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone, {{"session", "saved-1"}}, "saved-1");
    const std::lock_guard lock{fixture.spawner.mutex};
    CHECK(fixture.spawner.commands.at(0).arguments ==
          std::vector<std::string>{"--config", "/cfg/config.json", "chat", "--input-format",
                                   "stream-json", "--output-format", "stream-json", "--tools",
                                   "--device-tools", "--resume=saved-1"});
}

TEST_CASE("a launch the child refuses is net_refused with its words",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    phone->push(json{{"type", "net_connect"}, {"session", "gone"}});
    std::shared_ptr<ChildState> child = fixture.spawner.child(0);
    child->die("apogee chat: no chat named 'gone'", 1);
    const std::optional<json> refused = phone->wait_type("net_refused");
    REQUIRE(refused);
    CHECK((*refused)["reason"].get<std::string>().find("no chat named 'gone'") !=
          std::string::npos);
    CHECK(fixture.sessions->listing()["sessions"].empty());
    // The registry is free again: a new session may start.
    std::shared_ptr<ChildState> next = fixture.open(phone);
    CHECK(next != nullptr);
}

TEST_CASE("a private chat is attached while live and never resumed",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone, {{"private", true}}, /*chat_id=*/"");
    const std::optional<json> connected = phone->wait_type("net_connected");
    REQUIRE(connected);
    const std::string id = (*connected)["session"];
    CHECK(id.starts_with("private-"));
    {
        const std::lock_guard lock{fixture.spawner.mutex};
        const std::vector<std::string>& args = fixture.spawner.commands.at(0).arguments;
        CHECK(std::ranges::find(args, "--private") != args.end());
    }
    CHECK(fixture.sessions->listing()["sessions"][0]["private"] == true);
    phone->push(json{{"type", "net_end"}});
    REQUIRE(child->wait_closed());
    for (int i = 0; i < 100 && !fixture.sessions->listing()["sessions"].empty(); ++i) {
        std::this_thread::sleep_for(10ms);
    }
    Served laptop{*fixture.sessions, "laptop"};
    laptop->push(json{{"type", "net_connect"}, {"session", id}});
    const std::optional<json> refused = laptop->wait_type("net_refused");
    REQUIRE(refused);
    CHECK((*refused)["reason"].get<std::string>().find("a private chat is not saved") !=
          std::string::npos);
    CHECK(fixture.spawner.count() == 1);
}

TEST_CASE("a session whose child ends closes its devices' connections",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    child->die("bye", 0);
    CHECK(phone->wait_closed());
    CHECK(phone->close_reason().find("ended") != std::string::npos);
}

TEST_CASE("a line that is not a JSON object is refused, never written",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    phone->push_raw("not json");
    REQUIRE(phone->wait_type("net_refused"));
    std::this_thread::sleep_for(50ms);
    CHECK(child->written() == 0);
}

TEST_CASE("a cwd is held to the workspaces by its canonical path",
          "[httpserver][machine_network][59b]") {
    apogee::testing::TempDir work{"workspace-" + std::to_string(std::random_device{}())};
    std::filesystem::create_directories(work.path() / "a" / "b");
    std::filesystem::create_directories(work.path() / "ab");
    const std::vector<std::filesystem::path> spaces{work.path() / "a"};
    CHECK(apogee::httpserver::under_workspace(work.path() / "a", spaces));
    CHECK(apogee::httpserver::under_workspace(work.path() / "a" / "b", spaces));
    CHECK_FALSE(apogee::httpserver::under_workspace(work.path() / "ab", spaces));
    CHECK_FALSE(apogee::httpserver::under_workspace(work.path() / "a" / ".." / "ab", spaces));
    CHECK_FALSE(apogee::httpserver::under_workspace(work.path() / "missing", spaces));
}

TEST_CASE("a queued sender never blocks the caller, and a stalled device overflows",
          "[httpserver][machine_network][59b]") {
    std::mutex gate;
    std::unique_lock held{gate};
    std::vector<std::string> written;
    std::atomic<bool> overflowed{false};
    apogee::httpserver::QueuedSender sender{[&](const std::string& line) {
                                                const std::lock_guard wait{gate};
                                                written.push_back(line);
                                                return true;
                                            },
                                            /*max_bytes=*/10, [&] { overflowed = true; }};
    CHECK(sender.push("12345"));
    std::this_thread::sleep_for(20ms);  // the writer takes it and stalls
    CHECK(sender.push("12345"));
    CHECK(sender.push("1234"));
    CHECK_FALSE(sender.push("123"));
    CHECK(overflowed);
    CHECK(sender.stopped());
    held.unlock();
}

TEST_CASE("a question of several parts stays with the device that began answering it",
          "[httpserver][machine_network][59b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    Served laptop{*fixture.sessions, "laptop"};
    laptop->push(json{{"type", "net_connect"}, {"session", "c1"}});
    REQUIRE(laptop->wait_type("net_connected"));
    phone->push(json{{"type", "user"}, {"text", "ask me twice"}});
    REQUIRE(child->line(0));
    child->say(
        event("question", 1,
              {{"questions", json::array({{{"header", "First"}}, {{"header", "Second"}}})}}));
    REQUIRE(laptop->wait_type("question"));
    laptop->push(json{{"type", "answer"}, {"text", "one"}});
    REQUIRE(child->line(1));
    REQUIRE(phone->wait_type("net_answered"));
    // The other device's answer is not taken mid-question; it is told.
    const std::size_t before = phone->sent().size();
    phone->push(json{{"type", "answer"}, {"text", "intruder"}});
    REQUIRE(phone->wait_type("net_answered", before));
    laptop->push(json{{"type", "answer"}, {"text", "two"}});
    const std::optional<json> second = child->line(2);
    REQUIRE(second);
    CHECK((*second)["text"] == "two");
    CHECK(child->written() == 3);
}

TEST_CASE("many network sessions at once, each child on the server's model channel",
          "[httpserver][machine_network][59c]") {
    // 59c lifts 59b's one-session default: each session a child of its own,
    // its model calls the server's, served from before the child opens.
    std::mutex mutex;
    std::vector<std::string> callers;
    Fixture fixture{std::size_t{8} * 1024 * 1024, 16,
                    [&](apogee::platform::ChildProcess&, const std::string& caller) {
                        const std::lock_guard lock{mutex};
                        callers.push_back(caller);
                        return std::make_shared<int>(0);
                    }};
    Served phone{*fixture.sessions, "phone"};
    (void)fixture.open(phone, json::object(), "c1");
    Served laptop{*fixture.sessions, "laptop"};
    (void)fixture.open(laptop, json::object(), "c2");
    CHECK(fixture.spawner.count() == 2);
    const std::lock_guard lock{fixture.spawner.mutex};
    for (const apogee::platform::ChildCommand& command : fixture.spawner.commands) {
        CHECK(command.arguments.back() == "--model-channel");
        CHECK(command.channel_variable == "APOGEE_MODEL_CHANNEL");
    }
    const std::lock_guard heard{mutex};
    REQUIRE(callers.size() == 2);
    CHECK(callers[0] != callers[1]);
    CHECK(callers[0].starts_with("net:"));
}

TEST_CASE("net_attach follows a task's log over the connection and closes it at the stream's end",
          "[httpserver][machine_network][59e]") {
    std::mutex mutex;
    std::vector<std::pair<std::string, std::int64_t>> asked;
    MachineSessionsOptions options;
    options.task_attach = [&mutex, &asked](const std::string&, const std::string& id,
                                           std::int64_t after,
                                           const std::function<bool(std::string_view)>& emit,
                                           const std::function<bool()>&) -> std::string {
        {
            const std::lock_guard lock{mutex};
            asked.emplace_back(id, after);
        }
        if (id == "task-missing") {
            return "no task named task-missing";
        }
        (void)emit(R"({"type":"task_attached","task_id":"task-1","after":3})");
        (void)emit(R"({"type":"task_round","task_id":"task-1","seq":4})");
        (void)emit(R"({"type":"task_finished","task_id":"task-1","seq":5})");
        return {};
    };
    MachineSessions sessions{std::move(options)};
    const Served served{sessions, "phone"};

    // A refusal is said, and the connection stays for the next line.
    served->push(json{{"type", "net_attach"}, {"task_id", "task-missing"}, {"line_id", "a"}});
    const std::optional<json> refused = served->wait_type("net_refused");
    REQUIRE(refused.has_value());
    CHECK((*refused)["reason"] == "no task named task-missing");
    served->push(json{{"type", "net_attach"}, {"task_id", "task-1"}, {"after", -1}});
    const std::optional<json> bad = served->wait_for([](const json& e) {
        return e.value("type", "") == "net_refused" &&
               e.value("reason", "").find("'after'") != std::string::npos;
    });
    CHECK(bad.has_value());

    // The log's lines, exactly as the core wrote them, then the close.
    served->push(json{{"type", "net_attach"}, {"task_id", "task-1"}, {"after", 3}});
    const std::optional<json> finished = served->wait_type("task_finished");
    REQUIRE(finished.has_value());
    CHECK((*finished)["seq"] == 5);
    REQUIRE(served->wait_closed());
    CHECK(served->close_reason() == "the task's stream ended");
    const std::lock_guard lock{mutex};
    REQUIRE(asked.size() == 2);
    CHECK(asked[1] == std::pair<std::string, std::int64_t>{"task-1", 3});
}

TEST_CASE("a net_leave stops a task's follow and keeps the connection; no core, no follow",
          "[httpserver][machine_network][59e]") {
    std::atomic<bool> stopped{false};
    MachineSessionsOptions options;
    options.task_attach = [&stopped](const std::string&, const std::string&, std::int64_t,
                                     const std::function<bool(std::string_view)>& emit,
                                     const std::function<bool()>& stop) -> std::string {
        (void)emit(R"({"type":"task_attached","task_id":"task-1"})");
        while (!stop()) {
            std::this_thread::sleep_for(5ms);  // a live task with nothing new
        }
        stopped = true;
        return {};
    };
    MachineSessions sessions{std::move(options)};
    {
        const Served served{sessions, "phone"};
        served->push(json{{"type", "net_attach"}, {"task_id", "task-1"}});
        REQUIRE(served->wait_type("task_attached").has_value());
        served->push(json{{"type", "net_leave"}});
        const auto deadline = std::chrono::steady_clock::now() + kWait;
        while (!stopped && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(5ms);
        }
        CHECK(stopped.load());
        CHECK(served->close_reason().empty());  // left, never closed by the follow
    }

    // A server with no follow refuses the line by name.
    MachineSessions bare{MachineSessionsOptions{}};
    const Served served{bare, "phone"};
    served->push(json{{"type", "net_attach"}, {"task_id", "task-1"}});
    const std::optional<json> refused = served->wait_type("net_refused");
    REQUIRE(refused.has_value());
    CHECK((*refused)["reason"] == "this server follows no task's log");
}

// ---------------------------------------------------------------------------
// An app's machine sessions (59f): its backends alone, its child handed the
// grant, and only its own sessions to list, attach to or resume.
// ---------------------------------------------------------------------------

namespace {

apogee::secrets::DeviceView app_view(std::string name, std::vector<std::string> backends) {
    apogee::secrets::DeviceView view;
    view.name = std::move(name);
    view.kind = "app";
    view.device = "this machine";
    view.scope = apogee::secrets::AppScope{.backends = std::move(backends)};
    return view;
}

}  // namespace

TEST_CASE("an app's session is held to its backends, its child handed its grant",
          "[httpserver][machine_network][59f]") {
    Fixture fixture;
    Served app{*fixture.sessions, "portfolio"};
    app->set_view(app_view("portfolio", {"mock"}));
    app->push(json{{"type", "net_connect"}, {"session", "new"}, {"model", "other"}});
    const std::optional<json> refused = app->wait_type("net_refused");
    REQUIRE(refused);
    CHECK((*refused)["reason"].get<std::string>().find("apps scope portfolio --allow "
                                                       "backend:other") != std::string::npos);
    const std::size_t from = app->sent().size();
    app->push(json{{"type", "net_connect"}, {"session", "new"}, {"suite", "duo"}});
    REQUIRE(app->wait_type("net_refused", from));
    CHECK(fixture.spawner.count() == 0);

    std::shared_ptr<ChildState> child = fixture.open(app, {{"model", "mock"}}, "c-app");
    std::filesystem::path file;
    {
        const std::lock_guard lock{fixture.spawner.mutex};
        const std::vector<std::string>& arguments = fixture.spawner.commands.at(0).arguments;
        REQUIRE(arguments.size() > 4);
        CHECK(arguments.at(2) == "--scope-file");
        file = arguments.at(3);
        CHECK(arguments.at(4) == "chat");
    }
    std::string error;
    const auto grant = apogee::httpserver::read_scope_file(file, error);
    REQUIRE(grant.has_value());
    CHECK(grant->app == "portfolio");

    // Another app neither lists nor attaches to it; the person's device does.
    const auto ids = [&](const apogee::secrets::DeviceView& who) {
        std::vector<std::string> out;
        const json listed = fixture.sessions->listing(who);
        for (const json& entry : listed["sessions"]) {
            out.push_back(entry["id"].get<std::string>());
        }
        return out;
    };
    CHECK(ids(app_view("portfolio", {"mock"})) == std::vector<std::string>{"c-app"});
    CHECK(ids(app_view("notes", {"mock"})).empty());
    CHECK(ids(apogee::secrets::DeviceView{.name = "phone", .kind = "phone"}) ==
          std::vector<std::string>{"c-app"});
    Served other{*fixture.sessions, "notes"};
    other->set_view(app_view("notes", {"mock"}));
    other->push(json{{"type", "net_connect"}, {"session", "c-app"}});
    REQUIRE(other->wait_type("net_refused"));
    // Nor resumes a saved chat it never started.
    const std::size_t later = other->sent().size();
    other->push(json{{"type", "net_connect"}, {"session", "someone-elses"}});
    REQUIRE(other->wait_type("net_refused", later));
    CHECK(fixture.spawner.count() == 1);
    Served phone{*fixture.sessions, "phone"};
    phone->push(json{{"type", "net_connect"}, {"session", "c-app"}});
    CHECK(phone->wait_type("net_connected"));
}

TEST_CASE("a narrowed scope shuts the app out of its live session at the next event",
          "[httpserver][machine_network][59f]") {
    Fixture fixture;
    Served app{*fixture.sessions, "portfolio"};
    app->set_view(app_view("portfolio", {"mock", "other"}));
    std::shared_ptr<ChildState> child = fixture.open(app, {{"model", "other"}}, "c-wide");
    app->set_view(app_view("portfolio", {"mock"}));
    child->say(event("turn_started", 1));
    const std::optional<json> refused = app->wait_type("net_refused");
    REQUIRE(refused);
    CHECK((*refused)["reason"] == "scope changed");
    CHECK(app->wait_closed());
    // Attaching again is held to the new scope.
    Served again{*fixture.sessions, "portfolio"};
    again->set_view(app_view("portfolio", {"mock"}));
    again->push(json{{"type", "net_connect"}, {"session", "c-wide"}});
    CHECK(again->wait_type("net_refused"));
}

TEST_CASE("a user line's schema rides the network to the child as its author wrote it (59h)",
          "[httpserver][machine_network][59h]") {
    // The relay reads lines in order and writes them in order: a schema's key
    // order -- which a local model's grammar answers in (26f) -- survives.
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    phone->push_raw(
        R"({"type":"user","text":"who?","schema":{"type":"object","properties":{"zeta":{"type":"string"},"alpha":{"type":"string"}}},"line_id":"s1"})");
    const std::optional<std::string> written = child->raw_line(0);
    REQUIRE(written);
    CHECK(
        written->find(
            R"("schema":{"type":"object","properties":{"zeta":{"type":"string"},"alpha":{"type":"string"}}})") !=
        std::string::npos);
    CHECK(written->find("line_id") == std::string::npos);
}

// --- device tools (60b) ------------------------------------------------------

namespace {

json tools_line(json tools) {
    return json{{"type", "tools"}, {"grant", "/work/project"}, {"tools", std::move(tools)}};
}

json one_tool() {
    return json::array({json{{"name", "read_file"},
                             {"description", "Read a file"},
                             {"input_schema", json{{"type", "object"}}},
                             {"permission", "read"},
                             {"runs", "device"}}});
}

/// The first line written to the child at or after `from` that `match` takes.
std::optional<json> child_line(ChildState& child, const std::function<bool(const json&)>& match,
                               std::size_t from = 0) {
    for (std::size_t n = from;; ++n) {
        const std::optional<json> line = child.line(n);
        if (!line) {
            return std::nullopt;
        }
        if (match(*line)) {
            return line;
        }
    }
}

}  // namespace

TEST_CASE("a device's tools line is named for its connection and written at once, mid-turn",
          "[httpserver][machine_network][60b]") {
    Fixture fixture;
    Served laptop{*fixture.sessions, "laptop"};
    std::shared_ptr<ChildState> child = fixture.open(laptop);
    laptop->push(json{{"type", "user"}, {"text", "slow"}});
    REQUIRE(child->line(0));
    // A turn runs: a held line would wait, a device's line does not.
    json claimed = tools_line(one_tool());
    claimed["device"] = "someone-else";
    claimed["disconnected"] = true;
    laptop->push(claimed);
    const std::optional<json> tools =
        child_line(*child, [](const json& l) { return l.value("type", "") == "tools"; });
    REQUIRE(tools);
    CHECK((*tools)["device"] == "laptop");
    CHECK_FALSE(tools->contains("disconnected"));
    CHECK((*tools)["tools"].size() == 1);
    laptop->push(
        json{{"type", "tool_result"}, {"call_id", "dt-1"}, {"content", "ok"}, {"device", "phone"}});
    const std::optional<json> result =
        child_line(*child, [](const json& l) { return l.value("type", "") == "tool_result"; });
    REQUIRE(result);
    CHECK((*result)["device"] == "laptop");
    CHECK((*result)["call_id"] == "dt-1");
}

TEST_CASE("a tool_request reaches its device alone, unnumbered and never replayed",
          "[httpserver][machine_network][60b]") {
    Fixture fixture;
    Served laptop{*fixture.sessions, "laptop"};
    std::shared_ptr<ChildState> child = fixture.open(laptop);
    Served phone{*fixture.sessions, "phone"};
    phone->push(json{{"type", "net_connect"}, {"session", "c1"}});
    REQUIRE(phone->wait_type("net_connected"));
    laptop->push(tools_line(one_tool()));
    REQUIRE(child_line(*child, [](const json& l) { return l.value("type", "") == "tools"; }));

    child->say(json{{"type", "tool_request"},
                    {"call_id", "dt-1"},
                    {"device", "laptop"},
                    {"name", "read_file"},
                    {"arguments", json{{"path", "a.txt"}}}});
    child->say(json{{"type", "tool_cancel"}, {"call_id", "dt-1"}, {"device", "laptop"}});
    child->say(event("answer_end", 1));
    const std::optional<json> request = laptop->wait_type("tool_request");
    REQUIRE(request);
    CHECK_FALSE(request->contains("seq"));
    CHECK((*request)["name"] == "read_file");
    REQUIRE(laptop->wait_type("tool_cancel"));
    // The phone saw the event after them, never the device's own lines.
    REQUIRE(phone->wait_type("answer_end"));
    for (const json& e : phone->sent()) {
        CHECK(e.value("type", "") != "tool_request");
        CHECK(e.value("type", "") != "tool_cancel");
    }
    // A replay from the start holds no request: it never runs a call twice.
    Served again{*fixture.sessions, "laptop"};
    again->push(json{{"type", "net_connect"}, {"session", "c1"}, {"after", 0}});
    REQUIRE(again->wait_type("net_connected"));
    for (const json& e : again->sent()) {
        CHECK(e.value("type", "") != "tool_request");
    }
}

TEST_CASE("a device that declared tools and drops has them withdrawn for it, said disconnected",
          "[httpserver][machine_network][60b]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "phone"};
    std::shared_ptr<ChildState> child = fixture.open(phone);
    std::size_t from = 0;
    {
        Served laptop{*fixture.sessions, "laptop"};
        laptop->push(json{{"type", "net_connect"}, {"session", "c1"}});
        REQUIRE(laptop->wait_type("net_connected"));
        laptop->push(tools_line(one_tool()));
        REQUIRE(child_line(*child, [](const json& l) { return l.value("type", "") == "tools"; }));
        from = child->written();
        laptop->drop();
    }
    const std::optional<json> withdrawn =
        child_line(*child, [](const json& l) { return l.value("type", "") == "tools"; }, from);
    REQUIRE(withdrawn);
    CHECK((*withdrawn)["device"] == "laptop");
    CHECK((*withdrawn)["tools"].empty());
    CHECK((*withdrawn)["disconnected"] == true);
    // The phone never declared: its leaving withdraws nothing.
    const std::size_t after = child->written();
    phone->push(json{{"type", "net_leave"}});
    std::this_thread::sleep_for(100ms);
    CHECK(child->written() == after);
}

TEST_CASE("an app's own tools line reaches the child named for it, only where its scope grants",
          "[httpserver][machine_network][60c]") {
    const json own = json::array({json{{"name", "search_postings"},
                                       {"description", "The app's job store"},
                                       {"input_schema", json{{"type", "object"}}},
                                       {"permission", "client"},
                                       {"kind", "search"},
                                       {"runs", "client"}}});
    {
        // Withheld (`--deny tools:client`): refused, never written.
        Fixture fixture;
        Served app{*fixture.sessions, "portfolio"};
        app->set_view(app_view("portfolio", {"mock"}));
        std::shared_ptr<ChildState> child = fixture.open(app, {{"model", "mock"}}, "c-app");
        app->push(tools_line(own));
        const std::optional<json> refused = app->wait_type("net_refused");
        REQUIRE(refused);
        CHECK((*refused)["reason"].get<std::string>().find("tools:client") != std::string::npos);
        std::this_thread::sleep_for(100ms);
        CHECK(child->written() == 0);
    }
    {
        // Granted: a device's own toolsets are still not an app's to offer.
        Fixture fixture;
        Served app{*fixture.sessions, "portfolio"};
        apogee::secrets::DeviceView view = app_view("portfolio", {"mock"});
        view.scope->tools = {"client"};
        app->set_view(view);
        std::shared_ptr<ChildState> child = fixture.open(app, {{"model", "mock"}}, "c-app");
        app->push(tools_line(one_tool()));
        const std::optional<json> refused = app->wait_type("net_refused");
        REQUIRE(refused);
        CHECK((*refused)["reason"].get<std::string>().find("runs: client") != std::string::npos);
        CHECK(child->written() == 0);
        // Its own, named for its connection whatever the line says.
        json line = tools_line(own);
        line["device"] = "someone-else";
        app->push(line);
        const std::optional<json> written =
            child_line(*child, [](const json& l) { return l.value("type", "") == "tools"; });
        REQUIRE(written);
        CHECK((*written)["device"] == "portfolio");
        CHECK((*written)["tools"][0]["runs"] == "client");
        // The child's request for it goes to that app alone.
        child->say(json{{"type", "tool_request"},
                        {"call_id", "dt-1"},
                        {"device", "portfolio"},
                        {"name", "search_postings"},
                        {"arguments", json::object()}});
        REQUIRE(app->wait_type("tool_request"));
    }
}

TEST_CASE("an app's own tools reach the tasks it started, with no session, and their results alone",
          "[httpserver][machine_network][60c]") {
    const json own = json::array({json{{"name", "search_postings"},
                                       {"description", "The app's job store"},
                                       {"input_schema", json{{"type", "object"}}},
                                       {"permission", "client"},
                                       {"kind", "search"},
                                       {"runs", "client"}}});

    struct Hub {
        std::mutex mutex;
        std::vector<std::pair<std::string, json>> declared;
        std::vector<const void*> connections;
        std::function<bool(std::string_view)> send;
        std::vector<json> delivered;
        std::vector<const void*> dropped;
    };

    const auto hub = std::make_shared<Hub>();
    const auto hooks = [hub](MachineSessionsOptions& options) {
        options.app_tools_declare = [hub](const std::string& app, const void* connection,
                                          std::function<bool(std::string_view)> send,
                                          const nlohmann::json& line) {
            const std::lock_guard lock{hub->mutex};
            hub->declared.emplace_back(app, line);
            hub->connections.push_back(connection);
            hub->send = std::move(send);
        };
        options.app_tools_deliver = [hub](const std::string& /*app*/, const nlohmann::json& line) {
            const std::lock_guard lock{hub->mutex};
            if (line.value("call_id", "") != "task-1") {
                return false;  // not a task's call
            }
            hub->delivered.push_back(line);
            return true;
        };
        options.app_tools_drop = [hub](const void* connection) {
            const std::lock_guard lock{hub->mutex};
            hub->dropped.push_back(connection);
        };
    };
    const auto declared_count = [hub]() {
        const std::lock_guard lock{hub->mutex};
        return hub->declared.size();
    };
    const auto settled = [](const std::function<bool()>& done) {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(10ms);
        }
        return done();
    };
    {
        // Withheld (`--deny tools:client`): refused, and no task is told.
        Fixture fixture{std::size_t{8} * 1024 * 1024, 16, {}, hooks};
        Served app{*fixture.sessions, "portfolio"};
        app->set_view(app_view("portfolio", {"mock"}));
        app->push(tools_line(own));
        const std::optional<json> refused = app->wait_type("net_refused");
        REQUIRE(refused);
        CHECK((*refused)["reason"].get<std::string>().find("tools:client") != std::string::npos);
        CHECK(declared_count() == 0);
    }
    const void* connection = nullptr;
    {
        Fixture fixture{std::size_t{8} * 1024 * 1024, 16, {}, hooks};
        Served app{*fixture.sessions, "portfolio"};
        apogee::secrets::DeviceView view = app_view("portfolio", {"mock"});
        view.scope->tools = {"client"};
        app->set_view(view);
        // No session: declared for its tasks, named for its connection.
        json line = tools_line(own);
        line["device"] = "someone-else";
        app->push(line);
        REQUIRE(settled([&] { return declared_count() == 1; }));
        {
            const std::lock_guard lock{hub->mutex};
            CHECK(hub->declared.front().first == "portfolio");
            CHECK(hub->declared.front().second["device"] == "portfolio");
            connection = hub->connections.front();
            // A task's call goes out over this connection.
            CHECK(hub->send(R"({"type":"tool_request","call_id":"task-1"})"));
        }
        REQUIRE(app->wait_type("tool_request"));
        // Its result is the task's; a result for no task's call, with no
        // session to take it, is refused.
        app->push(json{{"type", "tool_result"},
                       {"call_id", "task-1"},
                       {"content", "[3 postings]"},
                       {"is_error", false}});
        REQUIRE(settled([&] {
            const std::lock_guard lock{hub->mutex};
            return hub->delivered.size() == 1;
        }));
        {
            const std::lock_guard lock{hub->mutex};
            CHECK(hub->delivered.front()["device"] == "portfolio");
        }
        app->push(json{{"type", "tool_result"},
                       {"call_id", "nobody's"},
                       {"content", "x"},
                       {"is_error", false}});
        const std::optional<json> refused = app->wait_type("net_refused");
        REQUIRE(refused);
        CHECK((*refused)["reason"].get<std::string>().find("no session") != std::string::npos);
    }
    // The connection closed: its tasks told.
    const std::lock_guard lock{hub->mutex};
    CHECK(std::ranges::find(hub->dropped, connection) != hub->dropped.end());
}

// ---------------------------------------------------------------------------
// 63d: a member's question goes to that member's devices alone, only they
// answer it, and the owner sees that it waits, never on what.
// ---------------------------------------------------------------------------

namespace {

apogee::secrets::DeviceView member_device(std::string name, std::string person,
                                          std::string person_name) {
    apogee::secrets::DeviceView view;
    view.name = std::move(name);
    view.kind = "device";
    view.person = std::move(person);
    view.person_name = std::move(person_name);
    // A member's device carries their access as its scope (63a).
    view.scope = apogee::secrets::AppScope{.backends = {"mock"}};
    return view;
}

}  // namespace

TEST_CASE("a member's question reaches only that member's links, and only they answer it",
          "[httpserver][machine_network][63d]") {
    Fixture fixture;
    Served phone{*fixture.sessions, "alice-phone"};
    phone->set_view(member_device("alice-phone", "p_alice0000000000", "Alice"));
    std::shared_ptr<ChildState> child = fixture.open(phone, {{"model", "mock"}}, "c-alice");
    Served laptop{*fixture.sessions, "alice-laptop"};
    laptop->set_view(member_device("alice-laptop", "p_alice0000000000", "Alice"));
    laptop->push(json{{"type", "net_connect"}, {"session", "c-alice"}});
    REQUIRE(laptop->wait_type("net_connected"));

    // Bob's device cannot attach to it, and the owner's devices cannot either:
    // the owner may end a member's session, never answer it.
    Served bob{*fixture.sessions, "bob-phone"};
    bob->set_view(member_device("bob-phone", "p_bob000000000000", "Bob"));
    bob->push(json{{"type", "net_connect"}, {"session", "c-alice"}});
    REQUIRE(bob->wait_type("net_refused"));
    Served owner{*fixture.sessions, "owner-mac"};
    owner->push(json{{"type", "net_connect"}, {"session", "c-alice"}});
    REQUIRE(owner->wait_type("net_refused"));

    // A link re-bound to another person while attached -- the relay asks the
    // answering link itself, never trusting the attach alone.
    Served stolen{*fixture.sessions, "alice-tablet"};
    stolen->set_view(member_device("alice-tablet", "p_alice0000000000", "Alice"));
    stolen->push(json{{"type", "net_connect"}, {"session", "c-alice"}});
    REQUIRE(stolen->wait_type("net_connected"));
    stolen->set_view(member_device("alice-tablet", "p_bob000000000000", "Bob"));

    phone->push(json{{"type", "user"}, {"text", "write it"}});
    REQUIRE(child->line(0));
    child->say(event("question", 1,
                     {{"kind", "permission"},
                      {"tool", "write_file"},
                      {"target", "secret-plans.txt"},
                      {"questions", json::array({{{"header", "Permission"}}})}}));
    REQUIRE(phone->wait_type("question"));
    REQUIRE(laptop->wait_type("question"));

    // The owner's listing: waiting, and nothing of what it waits on.
    json listed;
    for (int i = 0; i < 100; ++i) {
        const json all = fixture.sessions->listing();
        for (const json& entry : all["sessions"]) {
            if (entry["id"] == "c-alice") {
                listed = entry;
            }
        }
        if (listed.is_object() && listed.value("state", "") == "waiting") {
            break;
        }
        std::this_thread::sleep_for(10ms);
    }
    INFO(fixture.sessions->listing().dump());
    REQUIRE(listed.is_object());
    CHECK(listed["state"] == "waiting");
    CHECK(listed["person"] == "Alice");
    CHECK_FALSE(listed.contains("question"));
    CHECK_FALSE(listed.contains("devices"));
    CHECK(listed.dump().find("secret-plans") == std::string::npos);
    CHECK(listed.dump().find("write_file") == std::string::npos);
    // Alice's own listing keeps the question.
    const json own = fixture.sessions->listing(
        member_device("alice-phone", "p_alice0000000000", "Alice"))["sessions"][0];
    CHECK(own["question"]["tool"] == "write_file");

    // The re-bound link never got the question; its answer is refused and
    // never reaches the child.
    std::this_thread::sleep_for(50ms);
    for (const json& sent : stolen->sent()) {
        CHECK(sent.value("type", "") != "question");
    }
    const std::size_t before = stolen->sent().size();
    stolen->push(json{{"type", "answer"}, {"text", "always"}});
    const std::optional<json> refused = stolen->wait_type("net_refused", before);
    REQUIRE(refused);
    CHECK((*refused)["reason"] == "not your session");
    std::this_thread::sleep_for(50ms);
    CHECK(child->written() == 1);

    // The first answer among Alice's links wins; net_answered names her.
    laptop->push(json{{"type", "answer"}, {"text", "yes"}});
    const std::optional<json> answer = child->line(1);
    REQUIRE(answer);
    CHECK((*answer)["text"] == "yes");
    const std::optional<json> told = phone->wait_type("net_answered");
    REQUIRE(told);
    CHECK((*told)["device"] == "alice-laptop");
    CHECK((*told)["person"] == "Alice");
    const std::size_t later = phone->sent().size();
    phone->push(json{{"type", "answer"}, {"text", "no"}});
    REQUIRE(phone->wait_type("net_answered", later));
    std::this_thread::sleep_for(50ms);
    CHECK(child->written() == 2);

    // The owner ends it without attaching; Bob cannot.
    bob->push(json{{"type", "net_end"}, {"session", "c-alice"}});
    const std::size_t bob_before = bob->sent().size();
    REQUIRE(bob->wait_type("net_refused", bob_before > 0 ? bob_before - 1 : 0));
    CHECK_FALSE(child->stdin_closed);
    owner->push(json{{"type", "net_end"}, {"session", "c-alice"}});
    CHECK(child->wait_closed());
}

TEST_CASE("the owner's own question goes to the owner's devices as before, named Owner",
          "[httpserver][machine_network][63d]") {
    Fixture fixture;
    Served mac{*fixture.sessions, "mac"};
    std::shared_ptr<ChildState> child = fixture.open(mac);
    mac->push(json{{"type", "user"}, {"text", "go"}});
    REQUIRE(child->line(0));
    child->say(event("question", 1,
                     {{"kind", "permission"},
                      {"tool", "write_file"},
                      {"target", "x"},
                      {"questions", json::array({{{"header", "Permission"}}})}}));
    REQUIRE(mac->wait_type("question"));
    mac->push(json{{"type", "answer"}, {"text", "yes"}});
    const std::optional<json> told = mac->wait_type("net_answered");
    REQUIRE(told);
    CHECK((*told)["person"] == "Owner");
    // A member's net_end naming the owner's session is refused.
    Served bob{*fixture.sessions, "bob-phone"};
    bob->set_view(member_device("bob-phone", "p_bob000000000000", "Bob"));
    bob->push(json{{"type", "net_end"}, {"session", "c1"}});
    REQUIRE(bob->wait_type("net_refused"));
    CHECK_FALSE(child->stdin_closed);
}
