import BusinessJobs
import BusinessMedia
import BusinessReads
import DataPreferences
import Foundation
import Testing

@testable import PresentationVideo

/// Video on a server (GUI 7c): the server lists no media yet, so the place
/// says so with the server's version and lists nothing of this Mac's; a clip
/// is still generated there, under a bare name the server reads in its folder.
@Suite("Video on a server", .timeLimit(.minutes(1)))
@MainActor
struct VideoOnServerTests {
    static let server = URL(string: "apogee-server://studio")!

    func home() throws -> URL {
        let home = FileManager.default.temporaryDirectory.appendingPathComponent("video-server-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: home.appendingPathComponent("Movies/Apogee"), withIntermediateDirectories: true)
        return home
    }

    @Test("this Mac's clips are not drawn as the server's; the note names the server's version")
    func noLocalRecords() throws {
        let home = try home()
        defer { try? FileManager.default.removeItem(at: home) }
        let out = home.appendingPathComponent("Movies/Apogee/here.mp4").path
        try Data("mp4".utf8).write(to: URL(fileURLWithPath: out))
        try #"{"object":"video.generation","status":"done","output":"\#(out)","model":{"name":"wan"},"prompt":"here","mode":"t2v","settings":{},"created_at":"2026-10-20T10:00:00Z"}"#
            .write(toFile: out + ".json", atomically: true, encoding: .utf8)
        let model = VideoViewModel(starter: ScriptedJobs([]), preferences: Preferences(store: MemoryStore()), home: home)
        model.connect(binary: VideoViewModelTests.binary)
        #expect(model.clips.count == 1, "this Mac's clip, on this Mac")
        #expect(model.serverNote == nil)
        model.serverVersion = { "0.2.4" }
        model.connect(binary: Self.server)
        #expect(model.reach == .server)
        #expect(model.clips.isEmpty && model.selected == nil)
        #expect(model.serverNote?.text.contains("doesn't list its media yet") == true)
        #expect(model.serverNote?.text.contains("apogee 0.2.4") == true)
    }

    @Test("a clip is still generated on the server, its output a bare name stamped with the moment")
    func generatesThere() async throws {
        let home = try home()
        defer { try? FileManager.default.removeItem(at: home) }
        let job = ScriptedJob()
        let jobs = ScriptedJobs([job])
        let model = VideoViewModel(starter: jobs, preferences: Preferences(store: MemoryStore()), home: home)
        var said: [String] = []
        model.say = { said.append($0) }
        let moment = Date(timeIntervalSince1970: 1_800_000_000)
        model.now = { moment }
        model.connect(binary: Self.server)
        model.newClip()
        model.form.prompt = "A heron"
        let name = MediaLibrary.serverName(base: "a-heron", ext: "mp4", at: moment)
        #expect(model.plannedArguments == ["video", "generate", "-o", name, "--", "A heron"])
        model.generate()
        #expect(jobs.starts.first?.arguments == ["video", "generate", "-o", name, "--", "A heron"])
        job.end()
        #expect(await eventually { said.last == "Made \(name) on the server" })
        #expect(model.clips.isEmpty)
    }
}
