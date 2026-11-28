#include "cli/notes.h"

#include <iostream>

#include "cli/job_stream.h"

namespace apogee::commands {

std::string house_voice(std::string_view verb) {
    return "apogee " + std::string{verb} + ": ";
}

namespace {

/// The open capture on this thread (58d), or nullptr.
thread_local std::ostream* captured_notes = nullptr;

}  // namespace

NoteCapture::NoteCapture(std::ostream& sink) noexcept : previous_{captured_notes} {
    captured_notes = &sink;
}

NoteCapture::~NoteCapture() {
    captured_notes = previous_;
}

std::ostream* NoteCapture::current() noexcept {
    return captured_notes;
}

void say_note(std::string_view verb, std::string_view text) {
    if (std::ostream* const sink = NoteCapture::current(); sink != nullptr) {
        // A served call's result, the line as stderr would carry it (58d).
        *sink << house_voice(verb) + std::string{text} + "\n";
        return;
    }
    if (JobStream* const job = JobStream::current(); job != nullptr) {
        // The stream's notice, the words alone; stderr carries none (CLI-M60).
        job->events().on_notice(text);
        return;
    }
    // One write of the whole line: the tie to std::cout flushes stdout first,
    // so a note follows the result it is about on a merged pipe.
    std::cerr << house_voice(verb) + std::string{text} + "\n";
}

}  // namespace apogee::commands
