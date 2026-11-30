#include "backends/gemini_cli.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "backends/gemini_cli_events.h"
#include "contracts/cancellation.h"
#include "contracts/errors.h"
#include "contracts/provider.h"
#include "support/fake_child.h"
#include "transport/jsonl_framer.h"

/// The Gemini backend, against recorded output from a real Google-login session.
///
/// Three assertions here carry more weight than the rest, and all three come
/// from the characterization rather than the family template:
///
///  * `--approval-mode plan` AND `--skip-trust` are always both present — this
///    CLI was observed silently overriding the read-only pin in an untrusted
///    folder, so pinning without the second flag pins nothing;
///  * deltas are concatenated with no boundary assumption, because a recorded
///    delta boundary fell inside a two-digit number;
///  * the user turn the CLI echoes back is dropped, or every answer would be
///    prefixed with its own question.
namespace {

using apogee::backends::GeminiCliProvider;
using apogee::harness::ChatMessage;
using apogee::harness::ChatRequest;
using apogee::testing::FakeSpawner;

constexpr std::string_view kPinnedId = "00000000-0000-4000-8000-000000000002";

[[nodiscard]] std::string read_fixture(std::string_view name) {
    const std::filesystem::path path =
        std::filesystem::path{APOGEE_TEST_FIXTURES} / "gemini_cli" / name;
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

struct Fixture {
    std::shared_ptr<FakeSpawner> spawner = std::make_shared<FakeSpawner>();
    std::unique_ptr<GeminiCliProvider> provider;

    explicit Fixture(std::vector<std::string> scripts = {}, GeminiCliProvider::IdFactory ids = {},
                     std::chrono::milliseconds turn_timeout = std::chrono::milliseconds{600000}) {
        spawner->stdout_scripts = std::move(scripts);

        GeminiCliProvider::Options options;
        options.backend_name = "gem-sub";
        options.model = "gemini-3.5-flash";
        options.turn_timeout = turn_timeout;

        auto copy = spawner;
        provider = std::make_unique<GeminiCliProvider>(
            std::move(options),
            [copy](const apogee::platform::ChildCommand& command, std::string& error) {
                return (*copy)(command, error);
            },
            ids ? std::move(ids) : [] { return std::string{kPinnedId}; });
    }
};

/// Ids that differ per mint -- `sid-1`, `sid-2`, … -- so a test can tell the
/// conversation's session from one a side request or a failed turn minted.
[[nodiscard]] GeminiCliProvider::IdFactory counting_ids() {
    auto next = std::make_shared<int>(0);
    return [next] { return "sid-" + std::to_string(++*next); };
}

/// 0.46.0's `handleError` under stream-json (57b), the shape every fatal
/// error ends in -- read from the CLI's own bundle
/// (`gemini-YXO2QQ66.js:10059-10069`), not invented: `status` is `error`
/// and the reason is the `error` object beside it.
constexpr std::string_view kQuotaMessage =
    "You have exhausted your daily quota on this model. Try again tomorrow.";

[[nodiscard]] std::string result_error_script(std::string_view error_object) {
    std::string out =
        R"({"type":"init","timestamp":"2026-10-31T20:16:45.000Z","session_id":"s","model":"auto"})"
        "\n";
    out += R"({"type":"result","timestamp":"2026-10-31T20:16:46.000Z","status":"error")";
    if (!error_object.empty()) {
        out += R"(,"error":)";
        out += error_object;
    }
    out += R"(,"stats":{"total_tokens":0,"input_tokens":0,"output_tokens":0}})";
    out += "\n";
    return out;
}

[[nodiscard]] std::string quota_script() {
    return result_error_script(std::string{R"({"type":"QuotaError","message":")"} +
                               std::string{kQuotaMessage} + R"("})");
}

/// A warning `error` event, then an answer, then a successful result -- what
/// 0.46.0 sends when it stops a loop (`gemini-YXO2QQ66.js:10915-10923`).
[[nodiscard]] std::string warning_script(std::string_view severity) {
    std::string out =
        R"({"type":"init","timestamp":"2026-10-31T20:16:45.000Z","session_id":"s","model":"auto"})"
        "\n";
    out += R"({"type":"error","timestamp":"2026-10-31T20:16:46.000Z","severity":")";
    out += severity;
    out += R"(","message":"Loop detected, stopping execution"})";
    out += "\n";
    out +=
        R"({"type":"message","timestamp":"2026-10-31T20:16:46.100Z","role":"assistant","content":"Here is the answer.","delta":true})"
        "\n";
    out +=
        R"({"type":"result","timestamp":"2026-10-31T20:16:46.200Z","status":"success","stats":{"input_tokens":3,"output_tokens":4}})"
        "\n";
    return out;
}

/// An answer that never finishes: a child that hangs mid-turn.
[[nodiscard]] std::string stalled_script() {
    return R"({"type":"init","timestamp":"2026-10-31T20:16:45.000Z","session_id":"s","model":"auto"})"
           "\n"
           R"({"type":"message","timestamp":"2026-10-31T20:16:46.100Z","role":"assistant","content":"Half","delta":true})"
           "\n";
}

/// The message a call threw, or empty when it returned.
template <typename Call>
[[nodiscard]] std::string thrown_by(Call&& call) {
    try {
        (void)std::forward<Call>(call)();
    } catch (const apogee::harness::ProviderError& error) {
        return error.what();
    }
    return {};
}

[[nodiscard]] ChatRequest turn(std::vector<ChatMessage> messages) {
    ChatRequest request;
    request.messages = std::move(messages);
    return request;
}

[[nodiscard]] bool has(const std::vector<std::string>& args, std::string_view value) {
    return std::find(args.begin(), args.end(), value) != args.end();
}

[[nodiscard]] std::string value_after(const std::vector<std::string>& args, std::string_view flag) {
    const auto it = std::find(args.begin(), args.end(), flag);
    if (it == args.end() || std::next(it) == args.end()) {
        return {};
    }
    return *std::next(it);
}

}  // namespace

TEST_CASE("the read-only pin and its trust escape are inseparable", "[backends][gemini][safety]") {
    // THE safety rule on this backend, and the reason it needs its own test:
    // `--approval-mode plan` alone is NOT sufficient. Invoking in an untrusted
    // folder was observed printing 'Approval mode overridden to "default"
    // because the current folder is not trusted' -- so the pin without
    // --skip-trust is a setting the CLI has already shown it will replace.
    // Apogee spawns wherever the user's shell is, which is usually untrusted.
    GeminiCliProvider::Options options;
    options.model = "gemini-3.5-flash";

    for (const auto invocation :
         {GeminiCliProvider::Invocation::Fresh, GeminiCliProvider::Invocation::Resume}) {
        const std::vector<std::string> args =
            GeminiCliProvider::build_arguments(options, invocation, "sid-1");

        REQUIRE(has(args, "--approval-mode"));
        CHECK(value_after(args, "--approval-mode") == "plan");
        // Without this the pin above is advisory, and a headless run in an
        // untrusted directory refuses to start at all.
        CHECK(has(args, "--skip-trust"));

        // The escapes must never appear.
        CHECK_FALSE(has(args, "--yolo"));
        CHECK_FALSE(has(args, "-y"));
        CHECK_FALSE(has(args, "yolo"));
        CHECK_FALSE(has(args, "auto_edit"));
        CHECK_FALSE(has(args, "default"));
    }
}

TEST_CASE("output sanitisation is never disabled", "[backends][gemini][safety]") {
    // --raw-output disables sanitisation of model output and the CLI itself
    // warns it is a security risk. There is no config key that reaches it.
    GeminiCliProvider::Options options;
    const std::vector<std::string> args =
        GeminiCliProvider::build_arguments(options, GeminiCliProvider::Invocation::Fresh, "sid-1");
    CHECK_FALSE(has(args, "--raw-output"));
}

TEST_CASE("a fresh turn names the session and a resumed turn resumes it",
          "[backends][gemini][flags]") {
    // Verified on 0.46.0: --resume takes the session UUID. An earlier note
    // written before a login existed claimed it took only `latest` or an index
    // number; the recording disproved it, and this pins the corrected fact.
    GeminiCliProvider::Options options;
    options.model = "gemini-3.5-flash";

    const std::vector<std::string> fresh =
        GeminiCliProvider::build_arguments(options, GeminiCliProvider::Invocation::Fresh, "sid-1");
    const std::vector<std::string> resumed =
        GeminiCliProvider::build_arguments(options, GeminiCliProvider::Invocation::Resume, "sid-1");

    CHECK(value_after(fresh, "--session-id") == "sid-1");
    CHECK_FALSE(has(fresh, "--resume"));

    CHECK(value_after(resumed, "--resume") == "sid-1");
    CHECK_FALSE(has(resumed, "--session-id"));

    // Both forms need the event stream and the model.
    for (const auto& args : {fresh, resumed}) {
        CHECK(value_after(args, "--output-format") == "stream-json");
        CHECK(value_after(args, "--model") == "gemini-3.5-flash");
    }
}

TEST_CASE("gemini: recorded output yields the answer and real usage",
          "[backends][gemini][replay]") {
    Fixture fixture{{read_fixture("simple_text.jsonl")}};

    std::string streamed;
    apogee::harness::StreamOptions options;
    options.on_token = [&streamed](std::string_view chunk) { streamed += chunk; };

    const auto response =
        fixture.provider->stream_chat(turn({ChatMessage::user("Reply with exactly: OK")}), options);

    CHECK(response.message.content.plain_text() == "OK");
    CHECK(streamed == "OK");
    CHECK(response.usage.prompt_tokens == 9284);
    CHECK(response.usage.completion_tokens == 27);
}

TEST_CASE("the echoed user turn never reaches the answer", "[backends][gemini][replay]") {
    // The CLI replays the prompt back as a `message` with role "user". Keeping
    // it would put the question at the top of its own answer.
    Fixture fixture{{read_fixture("simple_text.jsonl")}};

    const auto response =
        fixture.provider->chat(turn({ChatMessage::user("Reply with exactly: OK")}), {});
    const std::string text = response.message.content.plain_text();

    CHECK(text == "OK");
    CHECK(text.find("Reply with exactly") == std::string::npos);
}

TEST_CASE("a long answer arrives as several deltas, concatenated verbatim",
          "[backends][gemini][replay]") {
    // The capability that separates this backend from codex (message-level) and
    // ollama (no stream at all). The reassembled answer must be exact: one
    // recorded boundary falls INSIDE the number 13, so any per-chunk trimming
    // or line assumption corrupts it.
    Fixture fixture{{read_fixture("streamed_deltas.jsonl")}};

    std::vector<std::string> chunks;
    apogee::harness::StreamOptions options;
    options.on_token = [&chunks](std::string_view chunk) { chunks.emplace_back(chunk); };

    const auto response = fixture.provider->stream_chat(
        turn({ChatMessage::user("Count from 1 to 20, one number per line, nothing else.")}),
        options);

    CHECK(chunks.size() == 3);

    std::string expected;
    for (int n = 1; n <= 20; ++n) {
        expected += std::to_string(n);
        if (n != 20) {
            expected += "\n";
        }
    }
    CHECK(response.message.content.plain_text() == expected);

    // The split really is mid-number -- the property this test exists to pin.
    CHECK(chunks[1].back() == '1');
    CHECK(chunks[2].front() == '3');
}

TEST_CASE("the answering model is reported rather than the CLI placeholder",
          "[backends][gemini][replay]") {
    // `init` says "auto" and one turn runs across several models. Reporting the
    // one with the most output tokens gives a caller something actionable;
    // "auto" would name nothing a user could pin or price.
    Fixture fixture{{read_fixture("simple_text.jsonl")}};

    const auto response = fixture.provider->chat(turn({ChatMessage::user("hi")}), {});

    CHECK(response.model == "gemini-3.1-flash-lite");
    CHECK(response.model != "auto");
}

TEST_CASE("tool activity is surfaced as status, not as answer text",
          "[backends][gemini][replay][tools]") {
    // This CLI runs its own tools while answering. They belong in the status
    // channel; folding their output into the answer would show the user the
    // machinery instead of the reply.
    Fixture fixture{{read_fixture("tool_use_plan_mode.jsonl")}};

    std::vector<std::string> tools;
    apogee::harness::StreamOptions options;
    options.on_status = [&tools](const apogee::harness::StatusEvent& event) {
        if (event.type == apogee::harness::StatusEvent::Type::ToolCall &&
            event.phase == apogee::harness::StatusEvent::Phase::Start) {
            tools.push_back(event.name);
        }
    };

    const auto response = fixture.provider->stream_chat(
        turn({ChatMessage::user("Create a file named canary.txt")}), options);

    REQUIRE(tools.size() == 1);
    CHECK(tools.front() == "update_topic");

    const std::string text = response.message.content.plain_text();
    CHECK(text.find("Plan Mode") != std::string::npos);
    // The tool's own output must not have leaked into the answer.
    CHECK(text.find("[!STRATEGY]") == std::string::npos);
}

TEST_CASE("the session id is Apogee's and the next turn resumes it",
          "[backends][gemini][session]") {
    // The cleanest continuity story in the family: Apogee GENERATES the id, so
    // there is nothing to capture from the stream and no session file to read.
    Fixture fixture{{read_fixture("simple_text.jsonl"), read_fixture("resumed_session.jsonl")}};

    (void)fixture.provider->chat(turn({ChatMessage::user("Count to 20")}), {});
    CHECK(fixture.provider->session_id() == kPinnedId);

    // Turn one named the session; it did not learn it.
    const std::vector<std::string>& first = fixture.spawner->commands.front();
    CHECK(value_after(first, "--session-id") == std::string{kPinnedId});

    (void)fixture.provider->chat(
        turn({ChatMessage::user("Count to 20"), ChatMessage::assistant("...20"),
              ChatMessage::user("What number did you stop at?")}),
        {});

    // Per-turn spawn is expected here -- but the second one resumed.
    CHECK(fixture.provider->spawn_count() == 2);
    const std::vector<std::string>& second = fixture.spawner->commands.back();
    CHECK(value_after(second, "--resume") == std::string{kPinnedId});
}

TEST_CASE("gemini: a resumed turn sends only the new message", "[backends][gemini][session]") {
    // The CLI holds the conversation on a resumed session, so re-sending the
    // history would duplicate it.
    Fixture fixture{{read_fixture("simple_text.jsonl"), read_fixture("resumed_session.jsonl")}};

    (void)fixture.provider->chat(turn({ChatMessage::user("first question")}), {});
    (void)fixture.provider->chat(
        turn({ChatMessage::user("first question"), ChatMessage::assistant("ok"),
              ChatMessage::user("second question")}),
        {});

    const std::string& prompt = fixture.spawner->commands.back().back();
    CHECK(prompt == "second question");
    CHECK(prompt.find("first question") == std::string::npos);
}

TEST_CASE("the prompt is passed as a flag, never as a bare positional",
          "[backends][gemini][flags]") {
    // The positional `query` defaults to INTERACTIVE on this CLI, so a backend
    // that passed the prompt positionally would hang waiting for a terminal
    // that is not there.
    Fixture fixture{{read_fixture("simple_text.jsonl")}};
    (void)fixture.provider->chat(turn({ChatMessage::user("hello there")}), {});

    const std::vector<std::string>& args = fixture.spawner->commands.front();
    REQUIRE(args.size() >= 2);
    CHECK(args[args.size() - 2] == "--prompt");
    // A fresh session sends the rendered history, so the text carries its role
    // prefix -- what matters here is that it is the VALUE of --prompt.
    CHECK(args.back() == "User: hello there");
}

TEST_CASE("gemini: a side request never joins the conversation's session",
          "[backends][gemini][session]") {
    // The family's SideRequest rule: a background title must not become a turn
    // of the conversation the user is having.
    Fixture fixture{{read_fixture("simple_text.jsonl"), read_fixture("simple_text.jsonl"),
                     read_fixture("resumed_session.jsonl")}};

    (void)fixture.provider->chat(turn({ChatMessage::user("real question")}), {});
    const std::string conversation = fixture.provider->session_id();
    REQUIRE_FALSE(conversation.empty());

    ChatRequest background = turn({ChatMessage::user("summarise this")});
    background.transient.side_request = true;
    (void)fixture.provider->chat(background, {});

    // It ran on a FRESH session...
    CHECK_FALSE(has(fixture.spawner->commands.back(), "--resume"));
    // ...and the conversation's own session survived untouched.
    CHECK(fixture.provider->session_id() == conversation);
}

TEST_CASE("an unknown event type is ignored rather than fatal",
          "[backends][gemini][compatibility]") {
    // The family survival rule: a CLI upgrade that adds an event type must not
    // be an outage. Apogee demands this tolerance of its own consumers in
    // machine mode; it owes the same to the CLIs it consumes.
    const std::string bytes =
        R"({"type":"init","session_id":"s","model":"auto"})"
        "\n"
        R"({"type":"telemetry_from_a_later_build","payload":{"anything":1}})"
        "\n"
        R"({"type":"message","role":"assistant","content":"fine","delta":true})"
        "\n"
        R"({"type":"result","status":"success","stats":{"input_tokens":1,"output_tokens":2}})"
        "\n";

    Fixture fixture{{bytes}};
    const auto response = fixture.provider->chat(turn({ChatMessage::user("hi")}), {});
    CHECK(response.message.content.plain_text() == "fine");
}

TEST_CASE("a failing result says the CLI's own words, never 'reported an error: error'",
          "[backends][gemini][errors]") {
    // 0.46.0's shape for every fatal error -- a quota, a failed login, a turn
    // limit. The detail used to be `status` alone, so every surface said
    // `the Gemini CLI reported an error: error` and nothing said why. It
    // replaces an invented `status: quota_exceeded` the CLI never emits.
    Fixture fixture{{quota_script()}};
    fixture.spawner->exit_status = 1;

    const std::string message = thrown_by(
        [&fixture] { return fixture.provider->chat(turn({ChatMessage::user("hi")}), {}); });
    CHECK(message.find(std::string{"the Gemini CLI reported an error: "} +
                       std::string{kQuotaMessage}) != std::string::npos);
    CHECK(message.find("reported an error: error") == std::string::npos);
}

TEST_CASE("a failing result with no message names its type, and with neither the exit says why",
          "[backends][gemini][errors]") {
    {
        Fixture fixture{{result_error_script(R"({"type":"FatalAuthenticationError"})")}};
        fixture.spawner->exit_status = 41;
        CHECK(thrown_by([&fixture] {
                  return fixture.provider->chat(turn({ChatMessage::user("hi")}), {});
              }).find("reported an error: FatalAuthenticationError") != std::string::npos);
    }
    {
        // Neither: the exit status and stderr say it, as they do when the
        // CLI exits before any event at all.
        Fixture fixture{{result_error_script({})}};
        fixture.spawner->exit_status = 41;
        fixture.spawner->stderr_script = "Error authenticating: please sign in\n";
        const std::string message = thrown_by(
            [&fixture] { return fixture.provider->chat(turn({ChatMessage::user("hi")}), {}); });
        CHECK(message.find("exited with status 41: Error authenticating: please sign in") !=
              std::string::npos);
        CHECK(message.find(": error") == std::string::npos);
    }
    {
        // A failure spelling no release has used (hypothetical, not a vendor
        // shape) is still named, so it fails loudly rather than quietly.
        const std::string bytes =
            R"({"type":"init","session_id":"s","model":"auto"})"
            "\n"
            R"({"type":"result","status":"a_later_failure_spelling","stats":{}})"
            "\n";
        Fixture fixture{{bytes}};
        CHECK(thrown_by([&fixture] {
                  return fixture.provider->chat(turn({ChatMessage::user("hi")}), {});
              }).find("reported an error: a_later_failure_spelling") != std::string::npos);
    }
}

TEST_CASE("a result error's type rides in the event's description beside its message",
          "[backends][gemini][errors]") {
    const auto events = apogee::backends::gemini_cli::parse_stream(quota_script());
    REQUIRE(events.size() == 2);
    CHECK(apogee::backends::gemini_cli::describe(events.back()) ==
          "turn:QuotaError:" + std::string{kQuotaMessage});

    const auto warned = apogee::backends::gemini_cli::parse_stream(warning_script("warning"));
    REQUIRE(warned.size() == 4);
    CHECK(apogee::backends::gemini_cli::describe(warned[1]) == "notice:warning");
}

TEST_CASE("a warning keeps the turn and is said as a notice", "[backends][gemini][errors]") {
    // 0.46.0 sends `severity: "warning"` before a result that succeeded --
    // a loop stopped, an agent's execution blocked. The answer had already
    // streamed; it used to be thrown away after the fact.
    Fixture fixture{{warning_script("warning")}, counting_ids()};

    std::vector<std::string> notices;
    std::string streamed;
    apogee::harness::StreamOptions options;
    options.on_token = [&streamed](std::string_view chunk) { streamed += chunk; };
    options.on_status = [&notices](const apogee::harness::StatusEvent& event) {
        if (event.type == apogee::harness::StatusEvent::Type::Notice) {
            notices.push_back(event.detail);
        }
    };

    const auto response = fixture.provider->stream_chat(turn({ChatMessage::user("hi")}), options);
    CHECK(response.message.content.plain_text() == "Here is the answer.");
    CHECK(streamed == "Here is the answer.");
    REQUIRE(notices.size() == 1);
    CHECK(notices.front() == "the Gemini CLI warned: Loop detected, stopping execution");
    CHECK(fixture.provider->session_id() == "sid-1");
}

TEST_CASE("an error-severity event still fails the turn, whatever the result says",
          "[backends][gemini][errors]") {
    Fixture fixture{{warning_script("error")}};
    CHECK(thrown_by([&fixture] {
              return fixture.provider->chat(turn({ChatMessage::user("hi")}), {});
          }).find("reported an error: Loop detected, stopping execution") != std::string::npos);
}

TEST_CASE("stdout noise on stderr cannot corrupt the event stream", "[backends][gemini][replay]") {
    // Every real run of this CLI writes a 256-color warning and [STARTUP] lines
    // to stderr. They must stay there: merged into stdout they would sit in
    // front of the framer as non-JSON.
    Fixture fixture{{read_fixture("simple_text.jsonl")}};
    fixture.spawner->stderr_script =
        "Warning: 256-color support not detected.\n"
        "[STARTUP] Phase 'cleanup_ops' was started but never ended. Skipping metrics.\n";

    const auto response = fixture.provider->chat(turn({ChatMessage::user("hi")}), {});
    CHECK(response.message.content.plain_text() == "OK");
}

TEST_CASE("gemini: the event stream parses identically at every chunk size",
          "[backends][gemini][replay]") {
    // The family framing guardrail. This CLI emits real deltas, so a split line
    // here loses part of an ANSWER rather than one whole message -- which makes
    // the adversarial replay matter more on this backend than on codex.
    for (const std::string name : {"simple_text.jsonl", "streamed_deltas.jsonl",
                                   "resumed_session.jsonl", "tool_use_plan_mode.jsonl"}) {
        INFO("fixture: " << name);
        const std::string bytes = read_fixture(name);

        std::vector<std::string> whole;
        for (const auto& event : apogee::backends::gemini_cli::parse_stream(bytes)) {
            whole.push_back(apogee::backends::gemini_cli::describe(event));
        }
        REQUIRE_FALSE(whole.empty());

        for (const std::size_t chunk : {std::size_t{1}, std::size_t{2}, std::size_t{3},
                                        std::size_t{7}, std::size_t{64}, std::size_t{4096}}) {
            INFO("chunk " << chunk);
            std::vector<std::string> seen;
            apogee::backends::JsonlFramer framer;
            const auto handle = [&seen](std::string_view line) {
                if (auto event = apogee::backends::gemini_cli::parse_line(line)) {
                    seen.push_back(apogee::backends::gemini_cli::describe(*event));
                }
            };
            for (std::size_t offset = 0; offset < bytes.size(); offset += chunk) {
                framer.feed(bytes.substr(offset, chunk), handle);
            }
            framer.flush(handle);
            CHECK(seen == whole);
        }
    }
}

// --- 57b: a failed first turn forgets the id it minted ----------------------

TEST_CASE("gemini: a failed first turn leaves no session, and the next starts fresh",
          "[backends][gemini][session][errors]") {
    // The id is minted before the spawn. If the CLI never recorded that
    // session -- signed out, out of quota, never started -- every later
    // `--resume` is refused, and the chat stays broken after the cause is
    // fixed. So a first turn keeps its id only once the CLI answered on it.
    const std::string answered = read_fixture("simple_text.jsonl");
    const std::vector<ChatMessage> again = {ChatMessage::user("my name is Zed"),
                                            ChatMessage::user("again")};

    SECTION("a result error") {
        Fixture fixture{{quota_script(), answered}, counting_ids()};
        fixture.spawner->exit_statuses = {1};
        CHECK_FALSE(thrown_by([&fixture] {
                        return fixture.provider->chat(turn({ChatMessage::user("my name is Zed")}),
                                                      {});
                    }).empty());
        CHECK(fixture.provider->session_id().empty());

        (void)fixture.provider->chat(turn(again), {});
        const std::vector<std::string>& second = fixture.spawner->commands.back();
        CHECK(value_after(second, "--session-id") == "sid-2");
        CHECK_FALSE(has(second, "--resume"));
        // Fresh, so the whole history goes: the CLI holds none of it.
        CHECK(second.back().find("my name is Zed") != std::string::npos);
        CHECK(fixture.provider->session_id() == "sid-2");
    }
    SECTION("a spawn failure") {
        Fixture fixture{{answered}, counting_ids()};
        fixture.spawner->failing_spawns = {0};
        CHECK_FALSE(thrown_by([&fixture] {
                        return fixture.provider->chat(turn({ChatMessage::user("my name is Zed")}),
                                                      {});
                    }).empty());
        CHECK(fixture.provider->session_id().empty());

        (void)fixture.provider->chat(turn(again), {});
        CHECK_FALSE(has(fixture.spawner->commands.back(), "--resume"));
        CHECK(value_after(fixture.spawner->commands.back(), "--session-id") == "sid-2");
    }
    SECTION("the deadline") {
        Fixture fixture{
            {stalled_script(), answered}, counting_ids(), std::chrono::milliseconds{200}};
        fixture.spawner->stalling_spawns = {0};
        CHECK(thrown_by([&fixture] {
                  return fixture.provider->chat(turn({ChatMessage::user("my name is Zed")}), {});
              }).find("did not finish in time") != std::string::npos);
        CHECK(fixture.provider->session_id().empty());

        (void)fixture.provider->chat(turn(again), {});
        CHECK_FALSE(has(fixture.spawner->commands.back(), "--resume"));
    }
    SECTION("a cancel") {
        Fixture fixture{{answered}, counting_ids()};
        const auto cancellation = apogee::harness::CancellationToken::create();
        cancellation.cancel();
        CHECK_THROWS_AS(
            fixture.provider->chat(turn({ChatMessage::user("my name is Zed")}), cancellation),
            apogee::harness::CancelledError);
        CHECK(fixture.provider->session_id().empty());
    }
}

TEST_CASE("gemini: a failed resumed turn keeps its session",
          "[backends][gemini][session][errors]") {
    // The CLI recorded that session when it answered on it, so resuming with
    // only the new message stays right.
    Fixture fixture{
        {read_fixture("simple_text.jsonl"), quota_script(), read_fixture("resumed_session.jsonl")},
        counting_ids()};
    fixture.spawner->exit_statuses = {0, 1};

    (void)fixture.provider->chat(turn({ChatMessage::user("one")}), {});
    REQUIRE(fixture.provider->session_id() == "sid-1");
    CHECK_FALSE(thrown_by([&fixture] {
                    return fixture.provider->chat(
                        turn({ChatMessage::user("one"), ChatMessage::assistant("OK"),
                              ChatMessage::user("two")}),
                        {});
                }).empty());
    CHECK(fixture.provider->session_id() == "sid-1");

    (void)fixture.provider->chat(
        turn({ChatMessage::user("one"), ChatMessage::assistant("OK"), ChatMessage::user("three")}),
        {});
    CHECK(value_after(fixture.spawner->commands.back(), "--resume") == "sid-1");
}

// --- 57b: a throwing side request leaves the conversation's session ---------

TEST_CASE("gemini: a cancelled or timed-out side request leaves the conversation's session",
          "[backends][gemini][session][side]") {
    // The side request runs on a session it mints; a throw used to skip the
    // put-back, and the next turn resumed the side request's session -- with
    // none of the conversation's history.
    SECTION("answered") {
        // The ordinary return, with ids that differ: the side request's own
        // is discarded even when it succeeded.
        Fixture fixture{{read_fixture("simple_text.jsonl")}, counting_ids()};
        (void)fixture.provider->chat(turn({ChatMessage::user("real question")}), {});
        ChatRequest background = turn({ChatMessage::user("title this")});
        background.transient.side_request = true;
        (void)fixture.provider->chat(background, {});
        CHECK(value_after(fixture.spawner->commands.back(), "--session-id") == "sid-2");
        CHECK(fixture.provider->session_id() == "sid-1");
    }
    SECTION("cancelled") {
        Fixture fixture{{read_fixture("simple_text.jsonl"), read_fixture("simple_text.jsonl"),
                         read_fixture("resumed_session.jsonl")},
                        counting_ids()};
        (void)fixture.provider->chat(turn({ChatMessage::user("real question")}), {});
        REQUIRE(fixture.provider->session_id() == "sid-1");

        ChatRequest background = turn({ChatMessage::user("rewrite this query")});
        background.transient.side_request = true;
        const auto cancellation = apogee::harness::CancellationToken::create();
        cancellation.cancel();
        CHECK_THROWS_AS(fixture.provider->chat(background, cancellation),
                        apogee::harness::CancelledError);
        CHECK(value_after(fixture.spawner->commands.back(), "--session-id") == "sid-2");
        CHECK(fixture.provider->session_id() == "sid-1");

        (void)fixture.provider->chat(
            turn({ChatMessage::user("real question"), ChatMessage::assistant("OK"),
                  ChatMessage::user("next")}),
            {});
        CHECK(value_after(fixture.spawner->commands.back(), "--resume") == "sid-1");
    }
    SECTION("timed out") {
        Fixture fixture{{read_fixture("simple_text.jsonl"), stalled_script(),
                         read_fixture("resumed_session.jsonl")},
                        counting_ids(),
                        std::chrono::milliseconds{200}};
        fixture.spawner->stalling_spawns = {1};
        (void)fixture.provider->chat(turn({ChatMessage::user("real question")}), {});

        ChatRequest background = turn({ChatMessage::user("title this")});
        background.transient.side_request = true;
        CHECK(thrown_by([&fixture, &background] {
                  return fixture.provider->chat(background, {});
              }).find("did not finish in time") != std::string::npos);
        CHECK(fixture.provider->session_id() == "sid-1");

        (void)fixture.provider->chat(
            turn({ChatMessage::user("real question"), ChatMessage::assistant("OK"),
                  ChatMessage::user("next")}),
            {});
        CHECK(value_after(fixture.spawner->commands.back(), "--resume") == "sid-1");
    }
}

// --- M63: the CLI's own model list, from 0.70.0 -------------------------------

namespace {

/// What `gemini models list --output-format json` prints, in the shape the
/// vendor's PR #29880 gives it (an array of entries, each with `modelId`,
/// `id`, `name`, `displayName`, `description` and `contextLimits`; since
/// #30253, v0.70.0, `contextLimits` leaves out an output limit it does not
/// know). Written from the ticket's evidence, not recorded: no Gemini CLI at
/// 0.70.0 or later was run for this item.
constexpr const char* kListing = R"([
  {"modelId": "auto", "id": "auto", "name": "auto", "displayName": "Auto",
   "description": "Let the CLI choose", "contextLimits": {}},
  {"modelId": "gemini-2.5-pro", "id": "gemini-2.5-pro", "name": "gemini-2.5-pro",
   "displayName": "Gemini 2.5 Pro", "description": "Pro", "contextLimits": {"outputTokens": 65536}},
  {"modelId": "gemini-2.5-flash", "id": "gemini-2.5-flash", "name": "gemini-2.5-flash",
   "displayName": "Gemini 2.5 Flash", "description": "Flash", "contextLimits": {}}
])";

/// A provider over a fake child for the listing: the version ask is the
/// first spawn's script, the listing the second's.
struct Listing {
    std::shared_ptr<FakeSpawner> spawner = std::make_shared<FakeSpawner>();
    std::unique_ptr<GeminiCliProvider> provider;

    explicit Listing(std::vector<std::string> scripts,
                     std::chrono::milliseconds bound = std::chrono::milliseconds{30000}) {
        spawner->stdout_scripts = std::move(scripts);
        GeminiCliProvider::Options options;
        options.backend_name = "gem-sub";
        options.model = "gemini-3.5-flash";  // the entry's own: never on the listing
        options.catalog_timeout = bound;
        options.version_timeout = bound;
        auto copy = spawner;
        provider = std::make_unique<GeminiCliProvider>(
            std::move(options),
            [copy](const apogee::platform::ChildCommand& command, std::string& error) {
                return (*copy)(command, error);
            },
            [] { return std::string{kPinnedId}; });
    }

    [[nodiscard]] std::vector<apogee::harness::ModelInfo> list(
        const apogee::harness::CancellationToken& cancellation = {}) const {
        auto* catalog = dynamic_cast<apogee::harness::CatalogListing*>(provider.get());
        REQUIRE(catalog != nullptr);
        return catalog->list_catalog(cancellation);
    }
};

[[nodiscard]] std::vector<std::string> ids_of(
    const std::vector<apogee::harness::ModelInfo>& models) {
    std::vector<std::string> ids;
    for (const auto& model : models) {
        ids.push_back(model.id);
    }
    return ids;
}

const std::vector<std::string> kVersionArgv{"--version"};
const std::vector<std::string> kListingArgv{"models", "list", "--output-format", "json"};

}  // namespace

TEST_CASE(
    "gemini: the listing asks the version first, then runs models list and nothing a turn "
    "passes",
    "[backends][gemini][catalog][M63]") {
    const Listing listing{{"0.71.1\n", kListing}};
    const auto models = listing.list();
    REQUIRE(listing.spawner->commands.size() == 2);
    CHECK(listing.spawner->commands[0] == kVersionArgv);
    CHECK(listing.spawner->commands[1] == kListingArgv);
    CHECK(GeminiCliProvider::catalog_arguments() == kListingArgv);
    for (const auto& child : listing.spawner->children) {
        CHECK(child->stdin_closed);
    }
    // Not a turn: no prompt, no session, no approval pin, no model, and
    // never the unsanitised output.
    for (const auto& args : listing.spawner->commands) {
        for (const char* turn_flag :
             {"--prompt", "-p", "--session-id", "--resume", "--approval-mode", "--model", "-m",
              "--raw-output", "-y", "--yolo"}) {
            INFO(turn_flag);
            CHECK_FALSE(has(args, turn_flag));
        }
    }
    CHECK(ids_of(models) == std::vector<std::string>{"gemini-2.5-pro", "gemini-2.5-flash"});
}

TEST_CASE(
    "gemini: only a CLI at 0.70.0 or later is asked to list, and an older one keeps its "
    "aliases",
    "[backends][gemini][catalog][M63]") {
    for (const char* lists : {"0.71.1\n", "0.70.0", "  0.70.0  \r\n", "v0.70.1\n", "1.0.0\n",
                              "0.71.0-preview.1\n", "0.80.0-nightly.20261201.abc\n"}) {
        INFO(lists);
        const Listing listing{{lists, kListing}};
        CHECK(listing.list().size() == 2);
        CHECK(listing.spawner->commands.size() == 2);
    }
    for (const char* older : {"0.69.0\n", "0.46.0\n", "0.67.0\n", "0.70.0-preview.2\n", "\n", "",
                              "gemini 0.x\n", "gemini 0.71.1\n", "0.71\n", "0.71.1 extra\n"}) {
        INFO(older);
        const Listing listing{{older, kListing}};
        const std::string said = thrown_by([&listing] { return listing.list(); });
        CHECK(said.starts_with("gem-sub: "));
        CHECK(said.find("lists no models before 0.70.0 -- its aliases stand") != std::string::npos);
        // The version alone was asked: `models` never reaches an older CLI.
        REQUIRE(listing.spawner->commands.size() == 1);
        CHECK(listing.spawner->commands.front() == kVersionArgv);
    }
    // Each is said as what it is.
    const Listing old{{"0.46.0\n"}};
    CHECK(thrown_by([&old] { return old.list(); }) ==
          "gem-sub: this Gemini CLI is 0.46.0, which lists no models before 0.70.0 -- its "
          "aliases stand");
    const Listing odd{{"gemini 0.x\n"}};
    CHECK(thrown_by([&odd] { return odd.list(); }) ==
          "gem-sub: this Gemini CLI said no version Apogee can read ('gemini 0.x'), and a Gemini "
          "CLI lists no models before 0.70.0 -- its aliases stand");
    const Listing silent{{""}};
    CHECK(thrown_by([&silent] {
              return silent.list();
          }).find("said no version Apogee can read (it printed none)") != std::string::npos);
}

TEST_CASE("gemini: the version is read whole or not at all", "[backends][gemini][catalog][M63]") {
    using Version = GeminiCliProvider::Version;
    const auto read = [](std::string_view line) { return GeminiCliProvider::parse_version(line); };
    REQUIRE(read("0.71.1\n").has_value());
    CHECK(read("0.71.1\n")->number == std::array<int, 3>{0, 71, 1});
    CHECK_FALSE(read("0.71.1\n")->prerelease);
    CHECK(read("0.71.0-preview.1")->prerelease);
    CHECK(read("1.2.3+build.7")->number == std::array<int, 3>{1, 2, 3});
    CHECK_FALSE(read("1.2.3+build.7")->prerelease);
    for (std::string_view unread : {"", "gemini 0.x", "0.71", "0.71.1.2", "-0.71.1", "0.7a.1",
                                    "0.71.1-", "0.71.1 (preview)", "99999999999.0.0"}) {
        INFO(unread);
        CHECK_FALSE(read(unread).has_value());
    }
    // The first line is the version; a second line is not read.
    CHECK(read("0.70.0\nwarning: something\n").has_value());
    CHECK(GeminiCliProvider::lists_models(Version{.number = {0, 70, 0}}));
    CHECK(GeminiCliProvider::lists_models(Version{.number = {0, 71, 0}, .prerelease = true}));
    CHECK_FALSE(GeminiCliProvider::lists_models(Version{.number = {0, 70, 0}, .prerelease = true}));
    CHECK_FALSE(GeminiCliProvider::lists_models(Version{.number = {0, 69, 9}}));
    CHECK(GeminiCliProvider::lists_models(Version{.number = {1, 0, 0}}));
}

TEST_CASE("gemini: the listing's ids are the CLI's own, verbatim, with auto left out",
          "[backends][gemini][catalog][M63]") {
    const auto models = GeminiCliProvider::parse_catalog("gem-sub", kListing);
    REQUIRE(models.size() == 2);
    CHECK(ids_of(models) == std::vector<std::string>{"gemini-2.5-pro", "gemini-2.5-flash"});
    CHECK(models.front().name == "Gemini 2.5 Pro");
    CHECK(models.front().provider == "gemini-cli");
    CHECK(models.front().backend == "gem-sub");
    // An entry with no output limit, no description or no limits at all is
    // read: only the id and a name are taken.
    CHECK(models.back().name == "Gemini 2.5 Flash");

    // `modelId` is the id `--model` takes, kept as printed; `auto` is left out
    // by either field; the name falls back from displayName to name to the id.
    const auto pinned = GeminiCliProvider::parse_catalog("gem-sub", R"([
      {"modelId": "gemini-3.8-flash", "id": "flash-3.8", "name": "Gemini 3.8 Flash"},
      {"modelId": "Gemini-Preview_X:1", "displayName": ""},
      {"modelId": "auto-gemini-3", "id": "auto"},
      {"modelId": "auto"}
    ])");
    REQUIRE(pinned.size() == 2);
    CHECK(ids_of(pinned) == std::vector<std::string>{"gemini-3.8-flash", "Gemini-Preview_X:1"});
    CHECK(pinned.front().name == "Gemini 3.8 Flash");
    CHECK(pinned.back().name == "Gemini-Preview_X:1");
    CHECK(GeminiCliProvider::parse_catalog("gem-sub", "[]").empty());
}

TEST_CASE(
    "gemini: a listing printed in another shape is refused, naming the backend, never read "
    "in part",
    "[backends][gemini][catalog][M63]") {
    for (const char* odd : {
             "not json",                                                // not JSON
             R"({"models": [{"modelId": "gemini-2.5-pro"}]})",          // an object
             R"([{"modelId": "gemini-2.5-pro"}, "gemini-2.5-flash"])",  // an entry not an object
             R"([{"modelId": "gemini-2.5-pro"}, {"id": "gemini-2.5-flash"}])",  // no id
             R"([{"modelId": ""}])",                                            // an empty id
             R"([{"modelId": 25}])",                                            // a non-string id
             R"([{"modelId": "gemini-2.5-pro"}, {"modelId": "gemi)",            // a truncated array
         }) {
        INFO(odd);
        const std::string said =
            thrown_by([odd] { return GeminiCliProvider::parse_catalog("gem-sub", odd); });
        CHECK(said ==
              "gem-sub: 'gemini models list' printed no list Apogee can read -- the CLI's "
              "output may have changed shape");
        // And over the child, the same.
        const Listing listing{{"0.70.0\n", odd}};
        CHECK(thrown_by([&listing] { return listing.list(); }) == said);
    }
}

TEST_CASE("gemini: a failed version ask or listing says its status and the CLI's own words",
          "[backends][gemini][catalog][M63]") {
    SECTION("the listing") {
        Listing listing{{"0.71.1\n", kListing}};
        listing.spawner->exit_statuses = {0, 41};
        listing.spawner->stderr_script = "[STARTUP] warming up\nError: not signed in";
        CHECK(thrown_by([&listing] { return listing.list(); }) ==
              "gem-sub: 'gemini models list' exited with status 41: [STARTUP] warming "
              "up\nError: not signed in");
    }
    SECTION("the version") {
        Listing listing{{"0.71.1\n", kListing}};
        listing.spawner->exit_statuses = {3};
        listing.spawner->stderr_script = "boom";
        CHECK(thrown_by([&listing] { return listing.list(); }) ==
              "gem-sub: 'gemini --version' exited with status 3: boom");
        CHECK(listing.spawner->commands.size() == 1);
    }
    SECTION("a spawn that fails") {
        Listing listing{{"0.71.1\n", kListing}};
        listing.spawner->failing_spawns = {1};
        CHECK(thrown_by([&listing] { return listing.list(); }) ==
              "gem-sub: scripted spawn failure");
    }
    SECTION("the tail is bounded") {
        Listing listing{{"0.71.1\n", kListing}};
        listing.spawner->exit_statuses = {0, 1};
        listing.spawner->stderr_script = std::string(20000, 'x') + "the last words";
        const std::string said = thrown_by([&listing] { return listing.list(); });
        CHECK(said.ends_with("the last words"));
        CHECK(said.size() < 8192 + 100);
    }
}

TEST_CASE(
    "gemini: a version ask or listing that hangs is cut off at its bound and terminated, "
    "and a cancel stops it",
    "[backends][gemini][catalog][M63]") {
    SECTION("the listing") {
        Listing listing{{"0.71.1\n", ""}, std::chrono::milliseconds{50}};
        listing.spawner->stalling_spawns = {1};
        CHECK(thrown_by([&listing] { return listing.list(); }) ==
              "gem-sub: the Gemini CLI did not list its models in time");
        REQUIRE(listing.spawner->children.size() == 2);
        CHECK(listing.spawner->children[1]->terminated);
    }
    SECTION("the version") {
        Listing listing{{"", kListing}, std::chrono::milliseconds{50}};
        listing.spawner->stalling_spawns = {0};
        CHECK(thrown_by([&listing] { return listing.list(); }) ==
              "gem-sub: the Gemini CLI did not say its version in time");
        REQUIRE(listing.spawner->children.size() == 1);
        CHECK(listing.spawner->children[0]->terminated);
    }
    SECTION("cancelled before it starts: nothing runs") {
        const Listing listing{{"0.71.1\n", kListing}};
        const auto cancellation = apogee::harness::CancellationToken::create();
        cancellation.cancel();
        CHECK_THROWS_AS(listing.list(cancellation), apogee::harness::CancelledError);
        CHECK(listing.spawner->commands.empty());
    }
    SECTION("cancelled while it lists") {
        Listing listing{{"0.71.1\n", ""}};
        listing.spawner->stalling_spawns = {1};
        const auto cancellation = apogee::harness::CancellationToken::create();
        std::thread canceller{[cancellation] {
            std::this_thread::sleep_for(std::chrono::milliseconds{50});
            cancellation.cancel();
        }};
        const auto started = std::chrono::steady_clock::now();
        CHECK_THROWS_AS(listing.list(cancellation), apogee::harness::CancelledError);
        canceller.join();
        CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds{10});
        REQUIRE(listing.spawner->children.size() == 2);
        CHECK(listing.spawner->children[1]->terminated);
    }
}
