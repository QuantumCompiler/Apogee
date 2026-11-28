#pragma once

#include <iosfwd>
#include <string>
#include <string_view>

/// A finished run's notes, said once, on stderr, in the house voice
/// (CLI-M58). Not `business/tools/notes.h`, the notes tool.
///
/// The rule: stdout is a run's result -- its outcome, a listing, a count, a
/// read's qualifier, a dry run's prediction, next-step advice -- and every
/// other note about the run (a skip, a degraded mode, a non-fatal failure, a
/// consequence the result alone does not show) is one stderr line,
/// `apogee <verb>: <words>`, the verb the producer's (`graph` inside
/// `embed ingest --graph`). It is the shape the registration and validation
/// notes have always had (the ingest's registration note, `graph build`'s
/// plan note, `knowledge capture`'s notes), the one the full-screen shell's
/// runner states (`cli/tui_child.cpp`: a command narrates on stderr and says
/// its outcome on stdout at the end), and the one the Mac app keeps from a
/// finished job's stderr as a note (APP-M22). A JSON face carries a note as a
/// field instead.
///
/// **On an open job stream, a notice instead** (CLI-M60): while a stream is
/// open (`JobStream::current()`, a `models pull --output-format
/// stream-json`), the note is one `notice` event carrying its words alone --
/// no prefix, no new event type -- and stderr carries none of it. Instead,
/// never also: a driver reading both channels would get it twice. It is the
/// rule machine-mode sessions follow for a suite's warnings, and the pull's
/// producers' -- the chain's stages, a failure -- that frame what they have
/// rather than paint it. Every stdout line before it ended in a newline, so
/// the relay has said it and the notice lands in its place.
///
/// `std::cerr` is tied to `std::cout`, so a note said after a stdout line
/// follows it on a merged pipe. `--quiet` silences progress, never a note. A
/// note said while a busy line is live goes through `BusyLine::above`.
namespace apogee::commands {

/// `apogee <verb>: ` -- the house voice's prefix; the one place a note's
/// literal lives.
[[nodiscard]] std::string house_voice(std::string_view verb);

/// Says `text` as exactly one stderr line, `apogee <verb>: <text>\n` -- or,
/// while a job stream is open, as one `notice` of `text` alone, or while a
/// `NoteCapture` is open, as that line in its sink.
void say_note(std::string_view verb, std::string_view text);

/// **A served call's notes travel in its result** (58d): while one is alive
/// on this thread, `say_note` writes its line -- `apogee <verb>: <text>`, as
/// stderr would carry it -- into `sink` and nowhere else, so the text a
/// served refresh answers with holds the command's notes where a merged
/// pipe shows them, and the server's own stdout, the JSON-RPC channel, and
/// its stderr carry none of them. Scoped: the one before it is back when it
/// ends.
class NoteCapture {
public:
    explicit NoteCapture(std::ostream& sink) noexcept;
    ~NoteCapture();
    NoteCapture(const NoteCapture&) = delete;
    NoteCapture& operator=(const NoteCapture&) = delete;
    NoteCapture(NoteCapture&&) = delete;
    NoteCapture& operator=(NoteCapture&&) = delete;

    /// The sink a note goes to now, or nullptr.
    [[nodiscard]] static std::ostream* current() noexcept;

private:
    std::ostream* previous_ = nullptr;
};

}  // namespace apogee::commands
