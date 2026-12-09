import BusinessJobs
import BusinessMedia
import BusinessReads
import DataPreferences
import Foundation
import Testing

@testable import PresentationVoice

/// Voice on a server (GUI 7c): no speeches listed from this Mac's folders,
/// the note naming the server's version, and say still run there.
@Suite("Voice on a server", .timeLimit(.minutes(1)))
@MainActor
struct VoiceOnServerTests {
    static let server = URL(string: "apogee-server://studio")!

    @Test("say runs on the server under a bare name; nothing of this Mac's folders is listed")
    func saysThere() async throws {
        let home = FileManager.default.temporaryDirectory.appendingPathComponent("voice-server-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: home) }
        let job = ScriptedJob()
        let jobs = ScriptedJobs([job])
        let model = VoiceViewModel(runner: ScriptedRunner(), starter: jobs, preferences: Preferences(store: MemoryStore()), home: home)
        let toasts = Toasts()
        model.say = toasts.say
        let moment = Date(timeIntervalSince1970: 1_800_000_000)
        model.now = { moment }
        model.serverVersion = { "0.2.4" }
        await model.connect(binary: Self.server)
        #expect(model.speeches.isEmpty)
        #expect(model.serverNote?.text.contains("apogee 0.2.4") == true)
        model.text = "Hello there"
        let name = MediaLibrary.serverName(base: "hello-there", ext: "wav", at: moment)
        #expect(model.plannedArguments == ["voice", "say", "-o", name, "--", "Hello there"])
        model.speak()
        #expect(jobs.arguments(0) == ["voice", "say", "-o", name, "--", "Hello there"])
        #expect(!FileManager.default.fileExists(atPath: home.path), "nothing made on this Mac's disk")
        job.end()
        #expect(await eventually { toasts.contain("Spoke \(name) on the server") })
    }
}
