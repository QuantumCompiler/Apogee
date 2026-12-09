#pragma once

#include <atomic>
#include <cstdint>

/// What the listener counts while it serves (62a): plain atomics, in a header
/// with no socket in it, so the status route reads them without the listener
/// and a test sets them by hand.
namespace apogee::httpserver {

struct ServeCounters {
    /// Connections accepted and not yet closed -- one still waiting for a
    /// pool thread included.
    std::atomic<std::int64_t> open_connections{0};
    /// Requests whose handler (or streamed body) is running now.
    std::atomic<std::int64_t> in_flight{0};
};

}  // namespace apogee::httpserver
