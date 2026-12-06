#pragma once

#include <atomic>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "backends/model_channel_protocol.h"
#include "contracts/cancellation.h"
#include "harness/harness.h"

/// The model channel's parent side (59c): `serve` answers a session child's
/// model calls through its own Harness and lanes, so the child uses the
/// server's resident models -- one copy of each -- and holds no key.
///
/// One host per child, one caller per child: the child's calls take their
/// turns on the lanes as that child's, round robin with every other
/// session. A pipe pair between `serve` and its own child, never a port, and
/// socket-free: the tests drive it over in-memory pipes.
namespace apogee::httpserver {

class ModelChannelHost {
public:
    /// Serves `backends` of `harness` over `pipe` as `caller`. Describes
    /// them at once, then answers until the child's side ends or `stop`.
    /// `gate`, when set, is the session's meter (63c): asked before every
    /// call the child makes and told what each used; a refusal goes back as
    /// an `allowance` error the child's provider throws as
    /// `AllowanceExhaustedError`.
    ModelChannelHost(const harness::Harness& harness, backends::channel::Pipe pipe,
                     std::string caller, std::vector<std::string> backends,
                     std::shared_ptr<harness::CallGate> gate = nullptr);
    /// Stops: every call in flight cancelled, every thread joined.
    ~ModelChannelHost();

    ModelChannelHost(const ModelChannelHost&) = delete;
    ModelChannelHost& operator=(const ModelChannelHost&) = delete;
    ModelChannelHost(ModelChannelHost&&) = delete;
    ModelChannelHost& operator=(ModelChannelHost&&) = delete;

    void stop();

    /// What `describe` says of `backends` of `harness`.
    [[nodiscard]] static std::vector<backends::channel::Described> describe(
        const harness::Harness& harness, const std::vector<std::string>& backends);

private:
    void read_lines();
    void answer(nlohmann::json line, harness::CancellationToken cancellation);
    bool send(const nlohmann::json& line);

    const harness::Harness& harness_;
    backends::channel::Pipe pipe_;
    std::string caller_;
    std::vector<std::string> backends_;
    std::shared_ptr<harness::CallGate> gate_;
    std::mutex write_mutex_;
    std::mutex calls_mutex_;
    std::map<std::int64_t, harness::CancellationToken> calls_;

    struct Worker {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };

    /// One thread per call in flight; a finished one is joined at the next.
    std::list<Worker> workers_;
    std::atomic<bool> stopping_{false};
    std::thread reader_;
};

}  // namespace apogee::httpserver
