#pragma once

#include <ostream>
#include <streambuf>
#include <string>
#include <vector>

#include "tasks/event_log.h"

/// An event log's writer as a stream (59e; shared since 65c): what a task's
/// run and a pipeline's run write their machine-mode stream through.
namespace apogee::commands {

/// Every byte forwarded to `forward` (stdout, in machine mode; nothing, in
/// text mode) as it comes, and each whole line appended to the log -- so the
/// log equals the stream, line for line, and the stream is byte for byte
/// what it was.
///
/// **Held until the log is open** (65c): a pipeline's stream begins before
/// its run holds the pipeline's lock, and only the holder writes the log. So
/// a tee made with no log keeps each whole line until `log_to` names one,
/// then writes them first; `log_to(nullptr)` drops what is held and keeps
/// nothing more, the stream still forwarded.
class LogTeeBuf final : public std::streambuf {
public:
    /// A tee into `log` (null: holding, for a later `log_to`).
    LogTeeBuf(tasks::EventLogWriter* log, std::ostream* forward);

    /// The log from now on, the held lines written to it first; null: none,
    /// and nothing held. A line begun but not ended is kept for whichever.
    void log_to(tasks::EventLogWriter* log);

protected:
    int_type overflow(int_type c) override;
    std::streamsize xsputn(const char* data, std::streamsize count) override;
    int sync() override;

private:
    tasks::EventLogWriter* log_;
    std::ostream* forward_;
    bool holding_;
    std::string pending_;
    std::vector<std::string> held_;
};

}  // namespace apogee::commands
