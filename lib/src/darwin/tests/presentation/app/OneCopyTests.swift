import BusinessJobs
import BusinessSession
import DataPreferences
import Foundation
import InfrastructureProcess
import Testing

@testable import PresentationApp

/// One copy at run time (GUI 7d, W6.7): ApogeeKit's modules are linked into
/// the app once, so the registry a job lists itself in from `BusinessJobs` is
/// the very instance the app's monitor reads -- never a second copy of
/// `ChildRegistry.app` that a duplicated module would make.
@MainActor
@Suite("ApogeeKit linked once")
struct OneCopyTests {
    @Test("a job started by BusinessJobs' Mac starter is seen by the monitor of an app composed with its defaults")
    func monitorSeesTheKitsRegistry() async throws {
        let app = AppViewModel(
            info: nil, preferences: Preferences(store: MemoryStore([:])),
            starter: ApogeeClient(identity: ClientIdentity(name: "Apogee", version: "test")))
        #expect(app.children === ChildRegistry.app, "the app's default is the kit's own instance")
        let job = JobStarter().startJob(binary: URL(fileURLWithPath: "/bin/sleep"), arguments: ["30"], streaming: false)
        let pid = try #require(job.processIdentifier)
        #expect(await eventually { app.monitor.liveChildren().contains { $0.1 == pid } }, "the monitor lists the kit's job")
        await job.stop(grace: .milliseconds(200))
        #expect(await eventually { !app.monitor.liveChildren().contains { $0.1 == pid } })
    }
}
