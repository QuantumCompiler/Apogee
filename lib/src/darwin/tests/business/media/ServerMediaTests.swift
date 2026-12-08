import BusinessMedia
import Foundation
import Testing

/// The media places on a server (GUI 7c): an output is a bare name the
/// server reads in its own folder, made with nothing of this Mac's disk asked.
@Suite("Media on a server")
struct ServerMediaTests {
    @Test("a server's output is the stem and the moment, a bare name with no folder")
    func serverName() throws {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = .current
        let date = try #require(calendar.date(from: DateComponents(year: 2026, month: 12, day: 8, hour: 14, minute: 30, second: 5)))
        #expect(MediaLibrary.serverName(base: "a-heron", ext: "mp4", at: date) == "a-heron-20261208-143005.mp4")
        #expect(MediaLibrary.serverName(base: "", ext: "wav", at: date) == "untitled-20261208-143005.wav")
        #expect(!MediaLibrary.serverName(base: "a/b", ext: "mp4", at: date).contains("/"))
    }
}
