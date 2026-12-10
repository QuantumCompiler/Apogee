#include "httpserver/serve.h"

#include <catch2/catch_test_macros.hpp>

#include <csignal>
#include <string>
#include <vector>

#include "httpserver/mux.h"
#include "httpserver/shutdown.h"

/// The bind policy and the route table -- the parts of `serve.cpp`'s
/// neighbourhood that need no socket to assert.
namespace {

using apogee::httpserver::bind_refusal;
using apogee::httpserver::BindOptions;
using apogee::httpserver::is_loopback_host;
using apogee::httpserver::match_route;
using apogee::httpserver::Mux;
using apogee::httpserver::RouteSpec;

}  // namespace

TEST_CASE("loopback is recognised in every spelling, and nothing else is", "[httpserver][bind]") {
    CHECK(is_loopback_host("127.0.0.1"));
    CHECK(is_loopback_host("127.9.9.9"));
    CHECK(is_loopback_host("localhost"));
    CHECK(is_loopback_host("LOCALHOST"));
    CHECK(is_loopback_host("::1"));
    CHECK(is_loopback_host("[::1]"));

    CHECK_FALSE(is_loopback_host("0.0.0.0"));
    CHECK_FALSE(is_loopback_host("::"));
    CHECK_FALSE(is_loopback_host("192.168.1.20"));
    CHECK_FALSE(is_loopback_host("example.test"));
    CHECK_FALSE(is_loopback_host("1270.0.0.1"));
    CHECK_FALSE(is_loopback_host(""));
}

TEST_CASE("a non-loopback bind fails closed unless remote was allowed", "[httpserver][bind]") {
    BindOptions bind;
    CHECK(bind_refusal(bind).empty());  // the default: 127.0.0.1

    bind.host = "0.0.0.0";
    const std::string refusal = bind_refusal(bind);
    CHECK_FALSE(refusal.empty());
    CHECK(refusal.find("--allow-remote") != std::string::npos);
    CHECK(refusal.find("0.0.0.0") != std::string::npos);

    bind.allow_remote = true;
    CHECK(bind_refusal(bind).empty());

    // An unrecognisable host is not loopback: the policy errs closed.
    BindOptions odd;
    odd.host = "my-server";
    CHECK_FALSE(bind_refusal(odd).empty());

    BindOptions empty;
    empty.host.clear();
    CHECK_FALSE(bind_refusal(empty).empty());

    BindOptions port;
    port.port = 70000;
    CHECK(bind_refusal(port).find("--port") != std::string::npos);
}

TEST_CASE("route patterns match whole paths and capture one id segment", "[httpserver][mux]") {
    CHECK(match_route("/health", "/health") == std::string{});
    CHECK_FALSE(match_route("/health", "/health/").has_value());
    CHECK_FALSE(match_route("/health", "/healthy").has_value());
    CHECK(match_route("/v1/sessions/{id}", "/v1/sessions/abc-123") == std::string{"abc-123"});
    CHECK_FALSE(match_route("/v1/sessions/{id}", "/v1/sessions/").has_value());
    CHECK_FALSE(match_route("/v1/sessions/{id}", "/v1/sessions").has_value());
    CHECK_FALSE(match_route("/v1/sessions/{id}", "/v1/sessions/a/b").has_value());
}

TEST_CASE("the route table is the documented one", "[httpserver][mux]") {
    const std::vector<RouteSpec> routes = Mux::routes();
    const auto has = [&routes](std::string_view method, std::string_view pattern) {
        for (const RouteSpec& route : routes) {
            if (route.method == method && route.pattern == pattern) {
                return true;
            }
        }
        return false;
    };
    // The public and harness rows, and every admin row flagged as gated.
    std::size_t public_rows = 0;
    std::size_t admin_rows = 0;
    for (const RouteSpec& route : routes) {
        if (route.admin) {
            CHECK(route.pattern.rfind("/v1/admin/", 0) == 0);
            ++admin_rows;
        } else {
            CHECK(route.pattern.rfind("/v1/admin", 0) != 0);
            ++public_rows;
        }
    }
    // Since 59a, two more of each: the exchange and the harness plane's
    // first route, and the device slice of the control plane; since 59b the
    // machine mode's WebSocket and its listing; since 59d the command door's
    // seven; since 59f the app slice's three; since 59g the capability
    // document's one; since 65c a pipeline's event log; since 62a the
    // running server's status; since 62b its reload and its served set;
    // since 62e its activity; since 62f its audit; since 62h the pairings'
    // three and the two renames; since 63a the people's four; since 63c the
    // usage document, on each plane.
    CHECK(public_rows == 21);
    CHECK(admin_rows == 110);
    CHECK(has("GET", "/v1/admin/usage"));
    CHECK(has("GET", "/v1/harness/usage"));
    CHECK(has("GET", "/v1/admin/pairings"));
    CHECK(has("DELETE", "/v1/admin/pairings/{id}"));
    CHECK(has("GET", "/v1/admin/audit"));
    CHECK(has("GET", "/v1/admin/activity"));
    CHECK(has("GET", "/v1/admin/status"));
    CHECK(has("POST", "/v1/admin/reload"));
    CHECK(has("GET", "/v1/admin/served"));
    CHECK(has("GET", "/v1/admin/training/pipelines/{id}/events"));
    CHECK(has("GET", "/v1/admin/apps"));
    CHECK(has("POST", "/v1/admin/apps/scope"));
    CHECK(has("POST", "/v1/admin/apps/revoke"));
    CHECK(has("POST", "/v1/pair"));
    CHECK(has("GET", "/v1/harness/device"));
    CHECK(has("GET", "/v1/harness/machine"));
    CHECK(has("GET", "/v1/harness/machine/sessions"));
    CHECK(has("POST", "/v1/harness/run"));
    CHECK(has("POST", "/v1/harness/jobs"));
    CHECK(has("GET", "/v1/harness/jobs"));
    CHECK(has("GET", "/v1/harness/jobs/{id}"));
    CHECK(has("GET", "/v1/harness/jobs/{id}/events"));
    CHECK(has("DELETE", "/v1/harness/jobs/{id}"));
    CHECK(has("GET", "/v1/harness/commands"));
    CHECK(has("GET", "/v1/harness/capabilities"));
    CHECK(has("GET", "/v1/admin/devices"));
    CHECK(has("POST", "/v1/admin/devices/revoke"));
    CHECK(has("PUT", "/v1/admin/config/{id}"));  // `config set`'s twin (52e)
    CHECK(has("POST", "/v1/admin/backends/default-vision"));
    // The rename twin (46a).
    CHECK(has("POST", "/v1/admin/backends/{id}/rename"));
    CHECK(has("PATCH", "/v1/admin/backends/{id}"));  // the field-edit twin (46b)
    // The symphonies slice (27q): three twins and two reads, no play.
    CHECK(has("GET", "/v1/admin/symphonies"));
    CHECK(has("POST", "/v1/admin/symphonies"));
    CHECK(has("GET", "/v1/admin/symphonies/{id}"));
    CHECK(has("PUT", "/v1/admin/symphonies/{id}"));
    CHECK(has("DELETE", "/v1/admin/symphonies/{id}"));
    // The tasks slice (27j): two reads, no control.
    CHECK(has("GET", "/v1/admin/tasks"));
    CHECK(has("GET", "/v1/admin/tasks/{id}"));
    // The suites slice (27d).
    CHECK(has("GET", "/v1/admin/suites"));
    CHECK(has("POST", "/v1/admin/suites"));
    CHECK(has("POST", "/v1/admin/suites/default"));
    CHECK(has("GET", "/v1/admin/suites/{id}"));
    CHECK(has("PUT", "/v1/admin/suites/{id}"));
    CHECK(has("DELETE", "/v1/admin/suites/{id}"));
    CHECK(has("PUT", "/v1/admin/suites/{id}/members"));
    // Whom a suite's chat model may consult, and the caps (27f).
    CHECK(has("PUT", "/v1/admin/suites/{id}/consult"));
    // Which seams a member checks, and which member (27g).
    CHECK(has("PUT", "/v1/admin/suites/{id}/validate"));
    // Whether an execute session's root plays the symphonies (27t).
    CHECK(has("PUT", "/v1/admin/suites/{id}/orchestrate"));
    CHECK(has("POST", "/v1/admin/backends/default-transcription"));
    CHECK(has("POST", "/v1/admin/backends/default-utility"));
    CHECK(has("GET", "/v1/admin/allowed-hosts"));
    CHECK(has("PUT", "/v1/admin/allowed-hosts/{id}"));
    CHECK(has("DELETE", "/v1/admin/allowed-hosts/{id}"));
    CHECK(has("GET", "/v1/admin/training/status"));
    CHECK(has("GET", "/v1/admin/training/runs"));
    CHECK(has("GET", "/v1/admin/training/runs/{id}"));
    CHECK(has("GET", "/v1/admin/training/versions"));
    CHECK_FALSE(has("POST", "/v1/admin/training/runs"));
    // The protocol eval and the held-out split add no route (61b): the
    // manifest's protocol block rides the run read above.
    CHECK_FALSE(has("POST", "/v1/admin/datasets/holdout"));
    CHECK_FALSE(has("POST", "/v1/admin/training/eval"));
    CHECK(has("GET", "/v1/admin/datasets"));
    CHECK(has("POST", "/v1/admin/datasets"));
    CHECK(has("POST", "/v1/admin/datasets/synth"));
    CHECK(has("GET", "/v1/admin/datasets/kits"));
    CHECK(has("GET", "/v1/admin/datasets/{id}"));
    CHECK(has("DELETE", "/v1/admin/datasets/{id}"));
    CHECK(has("POST", "/v1/admin/graph/{id}/build"));
    CHECK(has("GET", "/v1/admin/graph/{id}/stats"));
    CHECK(has("GET", "/v1/admin/graph/{id}/entity"));
    CHECK(has("DELETE", "/v1/admin/graph/{id}"));
    CHECK(has("PUT", "/v1/admin/embeddings/{id}/graph"));
    CHECK(has("POST", "/v1/admin/graph/{id}/communities"));
    CHECK(has("GET", "/v1/admin/graph/{id}/communities"));
    CHECK(has("POST", "/v1/admin/graph/{id}/dedupe"));
    CHECK(has("GET", "/v1/admin/graphs"));
    CHECK(has("POST", "/v1/admin/graphs"));
    CHECK(has("GET", "/v1/admin/graphs/{id}"));
    CHECK(has("PUT", "/v1/admin/graphs/{id}"));
    CHECK(has("DELETE", "/v1/admin/graphs/{id}"));
    CHECK(has("POST", "/v1/admin/knowledge/capture"));
    CHECK(has("POST", "/v1/admin/knowledge"));
    CHECK(has("POST", "/v1/admin/knowledge/refine"));
    CHECK(has("POST", "/v1/admin/knowledge/reindex"));
    CHECK(has("GET", "/v1/admin/knowledge"));
    CHECK(has("GET", "/v1/admin/knowledge/{id}"));
    CHECK(has("PATCH", "/v1/admin/knowledge/{id}"));
    CHECK(has("DELETE", "/v1/admin/knowledge/{id}"));
    CHECK(has("POST", "/v1/chat/completions"));
    CHECK(has("POST", "/v1/completions"));
    CHECK(has("GET", "/v1/models"));
    CHECK(has("GET", "/v1/model/status"));
    CHECK(has("GET", "/health"));
    CHECK(has("GET", "/v1/sessions"));
    CHECK(has("GET", "/v1/sessions/{id}"));
    CHECK(has("DELETE", "/v1/sessions/{id}"));
    CHECK(has("POST", "/v1/admin/backends"));
    CHECK(has("GET", "/v1/admin/events"));
    CHECK(has("DELETE", "/v1/admin/jobs/{id}"));
}

TEST_CASE("a second Ctrl-C to serve is a second stop and the process lives",
          "[httpserver][signals][windows][57j]") {
    // Windows' C runtime puts SIGINT back to its default before calling the
    // handler: until it stood itself again, the second Ctrl-C killed `serve`
    // before an in-flight turn finished. Every platform, so CI's Windows rows
    // run it -- the second raise ended the test binary there before 57j.
    using apogee::httpserver::clear_shutdown;
    using apogee::httpserver::shutdown_requested;
    using apogee::httpserver::StopOnSignals;
    void (*const before)(int) = std::signal(SIGINT, SIG_DFL);
    (void)std::signal(SIGINT, before);
    clear_shutdown();
    {
        const StopOnSignals signals;
        (void)std::raise(SIGINT);
        CHECK(shutdown_requested());
        clear_shutdown();
        (void)std::raise(SIGINT);
        CHECK(shutdown_requested());
        void (*const standing)(int) = std::signal(SIGINT, SIG_DFL);
        (void)std::signal(SIGINT, standing);
        CHECK(standing != SIG_DFL);
        CHECK(standing != before);
    }
    void (*const after)(int) = std::signal(SIGINT, SIG_DFL);
    (void)std::signal(SIGINT, after);
    CHECK(after == before);
    clear_shutdown();
}

#ifdef SIGHUP
TEST_CASE("SIGHUP reloads a server that reloads on it, and stops one that does not",
          "[62b][serve][signal]") {
    using apogee::httpserver::clear_shutdown;
    using apogee::httpserver::shutdown_requested;
    using apogee::httpserver::StopOnSignals;
    using apogee::httpserver::take_hangup;
    void (*const before)(int) = std::signal(SIGHUP, SIG_DFL);
    (void)std::signal(SIGHUP, before);
    clear_shutdown();
    (void)take_hangup();
    {
        const StopOnSignals signals{true};
        (void)std::raise(SIGHUP);
        CHECK_FALSE(shutdown_requested());
        CHECK(take_hangup());
        CHECK_FALSE(take_hangup());  // taken once
    }
    {
        const StopOnSignals signals{false};
        (void)std::raise(SIGHUP);
        CHECK(shutdown_requested());
        CHECK_FALSE(take_hangup());
    }
    clear_shutdown();
    {
        // Ignored at start (nohup): still ignored, and nothing is asked.
        (void)std::signal(SIGHUP, SIG_IGN);
        {
            const StopOnSignals signals{true};
            (void)std::raise(SIGHUP);
            CHECK_FALSE(take_hangup());
            CHECK_FALSE(shutdown_requested());
        }
        void (*const kept)(int) = std::signal(SIGHUP, before);
        CHECK(kept == SIG_IGN);
    }
    void (*const after)(int) = std::signal(SIGHUP, SIG_DFL);
    (void)std::signal(SIGHUP, after);
    CHECK(after == before);
}
#endif

TEST_CASE("a non-loopback bind from the config is refused naming serve.bind and the file",
          "[httpserver][bind][62c]") {
    BindOptions bind{.host = "0.0.0.0", .bind_from_config = "/home/me/.apogee/config/config.json"};
    const std::string refusal = bind_refusal(bind);
    CHECK(refusal.find("serve.bind in /home/me/.apogee/config/config.json") != std::string::npos);
    CHECK(refusal.find("serve.allow_remote") != std::string::npos);
    CHECK(refusal.find("--allow-remote") != std::string::npos);
    bind.allow_remote = true;
    CHECK(bind_refusal(bind).empty());
    // A loopback bind from the config needs nothing.
    CHECK(bind_refusal(BindOptions{.host = "127.0.0.1", .bind_from_config = "/c.json"}).empty());
}
