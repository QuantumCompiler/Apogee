import BusinessJobs
import BusinessMedia
import BusinessReads
import Foundation
import Testing

@testable import PresentationCompose

/// Compose on a server (GUI 7c): no projects listed from this Mac's folders,
/// the note said, and a composition still run there under a bare name, its
/// progress the run's own -- never a project file read off this Mac's disk.
@Suite("Compose on a server", .timeLimit(.minutes(1)))
@MainActor
struct ComposeOnServerTests {
    @Test("a brief composes on the server; this Mac's folder stands for nothing there")
    func composesThere() async throws {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("compose-server-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: folder) }
        let job = ScriptedJob()
        let jobs = ScriptedJobs([job])
        let model = ComposeViewModel(starter: jobs, pollInterval: .milliseconds(20))
        var said: [String] = []
        model.say = { said.append($0) }
        model.folders = { [folder] }
        let moment = Date(timeIntervalSince1970: 1_800_000_000)
        model.now = { moment }
        model.connect(binary: URL(string: "apogee-server://studio")!)
        #expect(model.projects.isEmpty && model.serverNote != nil)
        model.newComposition()
        model.form.brief = "Tides, explained"
        let name = MediaLibrary.serverName(base: "tides-explained", ext: "mp4", at: moment)
        #expect(model.plannedOutput == nil, "no free name asked of this Mac's disk")
        #expect(model.plannedArguments == ["video", "compose", "-o", name, "--", "Tides, explained"])
        model.compose()
        #expect(jobs.starts[0].arguments == ["video", "compose", "-o", name, "--", "Tides, explained"])
        #expect(!FileManager.default.fileExists(atPath: folder.path), "no folder made on this Mac")
        job.end()
        #expect(await eventually { said.last == "Composed \(name) on the server" })
        #expect(model.projects.isEmpty)
    }
}
