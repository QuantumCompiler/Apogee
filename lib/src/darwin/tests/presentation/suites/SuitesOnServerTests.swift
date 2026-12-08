import BusinessReads
import Foundation
import Testing

@testable import PresentationSuites

/// Suites against a server (GUI 7c): the CLI's verdict from the server's
/// own read stands, and the app's estimate never prices a server's adapters
/// off this Mac's disk -- a member with adapters is unknown, said so.
@Suite("Suites on a server", .timeLimit(.minutes(1)))
@MainActor
struct SuitesOnServerTests {
    static let server = URL(string: "apogee-server://lab")!

    @Test("the server's verdict is read as this Mac's is")
    func verdictFromServer() async throws {
        let suites = SuitesViewModel(runner: SharedBaseFitTests.runner())
        await suites.connect(binary: Self.server)
        let shared = try #require(suites.suites.first { $0.name == "shared" })
        #expect(SuitesViewModel.summary(suites.fit(shared)) == "fits")
    }

    @Test("an estimate on a server leaves a member with adapters unknown, never read off this Mac's disk")
    func adaptersNotReadHere() async throws {
        // A path that exists on this Mac: on a server it must not be priced.
        let here = FileManager.default.temporaryDirectory.appendingPathComponent("suites-\(UUID().uuidString).gguf")
        try Data(count: 1 << 20).write(to: here)
        defer { try? FileManager.default.removeItem(at: here) }
        let runner = SharedBaseFitTests.runner()
        for name in SharedBaseFitTests.names { runner.reading(["models", "status", "--suite", name], #"{"fields":[]}"#) }
        runner.saying(["config", "get", "backends.helper.adapters"], here.path + "\n")
        let suites = SuitesViewModel(runner: runner)
        await suites.connect(binary: Self.server)
        let shared = try #require(suites.suites.first { $0.name == "shared" })
        #expect(suites.fit(shared) == .unknown(members: ["helper"]))
    }
}
