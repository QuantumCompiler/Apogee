#include "cli/event_log_tee.h"

#include <utility>

namespace apogee::commands {

LogTeeBuf::LogTeeBuf(tasks::EventLogWriter* log, std::ostream* forward)
    : log_{log}, forward_{forward}, holding_{log == nullptr} {}

void LogTeeBuf::log_to(tasks::EventLogWriter* log) {
    log_ = log;
    holding_ = false;
    if (log_ != nullptr) {
        for (const std::string& line : held_) {
            (void)log_->append(line);
        }
    }
    held_.clear();
}

LogTeeBuf::int_type LogTeeBuf::overflow(int_type c) {
    if (traits_type::eq_int_type(c, traits_type::eof())) {
        return traits_type::not_eof(c);
    }
    const char byte = traits_type::to_char_type(c);
    (void)xsputn(&byte, 1);
    return c;
}

std::streamsize LogTeeBuf::xsputn(const char* data, std::streamsize count) {
    if (forward_ != nullptr) {
        forward_->write(data, count);
    }
    for (std::streamsize i = 0; i < count; ++i) {
        const char byte = data[i];
        if (byte != '\n') {
            pending_ += byte;
            continue;
        }
        if (log_ != nullptr) {
            (void)log_->append(pending_);
        } else if (holding_) {
            held_.push_back(std::move(pending_));
        }
        pending_.clear();
    }
    return count;
}

int LogTeeBuf::sync() {
    if (forward_ != nullptr) {
        forward_->flush();
    }
    return 0;
}

}  // namespace apogee::commands
