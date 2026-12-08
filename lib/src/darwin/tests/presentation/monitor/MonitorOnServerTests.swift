import BusinessReads
import Foundation
import Testing

@testable import PresentationMonitor

/// The monitor against a server (GUI 7c): the system read is the server's,
/// said so, and a child running there is listed with no memory -- this Mac
/// has no process of it to read.
@Suite("Monitor on a server", .timeLimit(.minutes(1)))
@MainActor
struct MonitorOnServerTests {
    @Test("a server's children are listed without memory; this Mac's keep theirs")
    func serverChildren() async {
        let runner = ScriptedRunner()
        runner.reading(["system"], MonitorViewModelTests.system)
        let monitor = MonitorViewModel(runner: runner)
        monitor.connect(binary: URL(string: "apogee-server://lab")!)
        monitor.liveChildren = { [("Session: lab", nil), ("apogee video generate", nil), ("Session: local", 4242)] }
        var asked: [Int32] = []
        monitor.residentBytes = { pid in
            MainActor.assumeIsolated { asked.append(pid) }
            return 1_000
        }
        monitor.opened()
        await monitor.read()
        monitor.closed()
        #expect(monitor.machine == "the server's machine")
        #expect(monitor.children.map(\.label) == ["Session: lab", "apogee video generate", "Session: local"])
        #expect(monitor.children.map(\.pid) == [nil, nil, 4242])
        #expect(monitor.children.map(\.bytes) == [nil, nil, 1_000])
        #expect(Set(monitor.children.map(\.id)).count == 3, "each its own row")
        #expect(asked == [4242], "no memory asked of a pid that isn't this Mac's")
    }

    @Test("this Mac's monitor says this Mac")
    func here() {
        let monitor = MonitorViewModel(runner: ScriptedRunner())
        monitor.connect(binary: URL(fileURLWithPath: "/usr/local/bin/apogee"))
        #expect(monitor.machine == "this Mac")
    }
}
