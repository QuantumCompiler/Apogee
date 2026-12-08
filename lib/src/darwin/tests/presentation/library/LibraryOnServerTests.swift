import BusinessReads
import Foundation
import InfrastructureProcess
import Testing

@testable import PresentationLibrary

/// The Library against a server (GUI 7c): its lists read there, and the
/// person's own definition files -- which live on the server -- never edited
/// from this Mac, said so.
@Suite("Library on a server", .timeLimit(.minutes(1)))
@MainActor
struct LibraryOnServerTests {
    static let server = URL(string: "apogee-server://lab")!

    @Test("an agent's file is not edited on a server; the list is still read there")
    func agentEditNotOffered() async throws {
        let runner = ScriptedRunner()
        runner.reading(["agents", "list"], fixture("agents-list"))
        runner.answering(["config", "path"], .done(stdout: "/home/someone/.apogee/config/config.json\n"))
        let model = AgentsViewModel(runner: runner)
        await model.connect(binary: Self.server)
        #expect(!model.agents.isEmpty, "the server's agents listed")
        #expect(model.editNote?.text.contains("server") == true)
        model.edit(model.agents.first { $0.name == "triage" }!, file: "prompts/triage.txt")
        #expect(model.editor == nil, "no editor opens over a file on the server")
    }

    @Test("this Mac's agents still edit: no note")
    func agentEditHere() async {
        let model = AgentsViewModel(runner: ScriptedRunner())
        await model.connect(binary: URL(fileURLWithPath: "/usr/local/bin/apogee"))
        #expect(model.editNote == nil)
        #expect(model.reach == .thisMac)
    }

    @Test("a symphony's file is not edited on a server")
    func symphonyEditNotOffered() async {
        let model = SymphoniesViewModel(runner: ScriptedRunner(), starter: ScriptedJobs([]))
        await model.connect(binary: Self.server)
        #expect(model.editNote != nil)
    }
}
