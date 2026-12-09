import BusinessReads
import DataPreferences
import Foundation
import InfrastructureProcess
import Testing

@testable import PresentationSettings

/// Settings against a server (GUI 7c): the panes over the CLI name the
/// server as their owner and read and write there; a key is added at the
/// server itself, never sent from here; a stored key is cleared there; the
/// binary and Xcode's pane are This Mac's.
@Suite("Settings on a server", .timeLimit(.minutes(1)))
@MainActor
struct SettingsOnServerTests {
    static let server = URL(string: "apogee-server://lab")!

    func settings(_ runner: RecordingRunner) async -> SettingsViewModel {
        let model = SettingsViewModel(runner: runner, starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        await model.connect(binary: Self.server, version: "0.2.4")
        return model
    }

    @Test("the CLI's panes name the server; the app's own panes don't")
    func owners() async {
        let model = await settings(RecordingRunner())
        #expect(model.owner(of: .backends)?.hasPrefix("The server's settings") == true)
        #expect(model.owner(of: .media) != nil && model.owner(of: .permissions) != nil)
        #expect(model.owner(of: .general) == nil && model.owner(of: .appearance) == nil && model.owner(of: .connections) == nil)
        let here = SettingsViewModel(runner: RecordingRunner(), starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        await here.connect(binary: SettingsViewModelTests.binary, version: nil)
        #expect(here.owner(of: .backends) == nil)
        #expect(here.keyNote == nil && here.binaryNote == nil && here.xcodeNote == nil)
    }

    @Test("a key is never sent to a server, said; a stored one is cleared there")
    func keys() async {
        let runner = RecordingRunner()
        let model = await settings(runner)
        await model.addKey("sk-secret", for: "anthropic")
        #expect(!runner.calls.contains { $0.contains("auth add") })
        #expect(runner.given.isEmpty, "no key travels")
        #expect(model.keyNote?.text == "A key is added at the server itself -- run apogee auth add at its own prompt.")
        await model.removeKey(for: "anthropic")
        #expect(runner.calls.contains("run auth clear -- anthropic"))
    }

    @Test("the binary and Xcode's pane are This Mac's, said")
    func thisMacs() async {
        let model = await settings(RecordingRunner())
        #expect(model.binaryNote != nil)
        #expect(model.xcodeNote?.text.contains("This Mac") == true)
    }
}
