import BusinessJobs
import BusinessReads
import Foundation
import InfrastructureProcess
import Testing

@testable import PresentationTraining

/// Training against a server (GUI 7c): Prepare's file is a path on the
/// server, passed as typed, and a dead pass's lock is never shown in this
/// Mac's Finder.
@Suite("Training on a server", .timeLimit(.minutes(1)))
@MainActor
struct TrainingOnServerTests {
    @Test("a server's path is prepared as typed; the place knows it is on a server")
    func prepareServerPath() async {
        let job = ScriptedJob()
        let jobs = ScriptedJobs([job])
        let model = TrainingViewModel(runner: ScriptedRunner(), starter: jobs)
        await model.connect(binary: URL(string: "apogee-server://lab")!)
        #expect(model.reach.onServer)
        model.prepare("~/data/support.jsonl")
        #expect(jobs.starts.first == ["datasets", "prepare", "--", "~/data/support.jsonl"])
        job.end()
    }

    @Test("this Mac's place is not on a server")
    func here() async {
        let model = TrainingViewModel(runner: ScriptedRunner(), starter: ScriptedJobs([]))
        await model.connect(binary: URL(fileURLWithPath: "/usr/local/bin/apogee"))
        #expect(!model.reach.onServer)
    }
}
