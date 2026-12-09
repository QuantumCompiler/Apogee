import DataPreferences
import Foundation
import Testing

@testable import PresentationSettings

/// Settings › This Mac (GUI 7b): the grants listed, Revoke at once, and the
/// pane listed only while a server is paired or a grant is held.
@MainActor
@Suite("Settings › This Mac (GUI 7b)") struct ThisMacSettingsTests {
    final class Held {
        var grants: [DeviceGrant]
        var revoked: [String] = []
        var paired: Bool
        init(_ grants: [DeviceGrant], paired: Bool) {
            self.grants = grants
            self.paired = paired
        }
    }

    static let day = Date(timeIntervalSince1970: 1_765_152_000)

    static func model(_ held: Held) -> ThisMacSettings {
        ThisMacSettings(
            grants: { held.grants },
            revoke: { id in
                held.revoked.append(id)
                held.grants.removeAll { $0.id == id }
            },
            serverName: { $0 == "studio" ? "studio.local" : nil }, paired: { held.paired })
    }

    @Test("each grant is listed by its server's name, its folder and its day; a forgotten server said so")
    func rows() {
        let held = Held(
            [
                DeviceGrant(server: "studio", folder: "/Users/me/project", granted: Self.day),
                DeviceGrant(server: "gone", folder: "/Users/me/notes", granted: Self.day),
            ], paired: true)
        let model = Self.model(held)
        #expect(model.rows.map(\.server) == ["studio.local", "a server no longer paired"])
        #expect(model.rows.map(\.folder) == ["/Users/me/project", "/Users/me/notes"])
        #expect(model.rows.map(\.granted) == [Self.day, Self.day])
    }

    @Test("Revoke takes the grant away at once, by its id, and says so in one line")
    func revoke() {
        let held = Held([DeviceGrant(server: "studio", folder: "/Users/me/project", granted: Self.day)], paired: true)
        let model = Self.model(held)
        var said: [String] = []
        model.say = { said.append($0) }
        model.revoke(model.rows[0])
        #expect(held.revoked == [DeviceGrant.key(server: "studio", folder: "/Users/me/project")])
        #expect(model.rows.isEmpty)
        #expect(said == ["This Mac no longer offers project to studio.local."])
    }

    @Test("with no server configured and no grant, Settings lists no This Mac pane; a pairing or a grant lists it")
    func listed() {
        let settings = SettingsViewModel(runner: RecordingRunner(), starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        #expect(!settings.panes.contains(.thisMac), "no pane handed in")
        let held = Held([], paired: false)
        settings.attach(Self.model(held))
        #expect(!settings.panes.contains(.thisMac), "nothing paired, nothing granted")
        #expect(settings.panes.count == SettingsViewModel.Pane.allCases.count - 1)
        held.paired = true
        settings.thisMac?.reload()
        #expect(settings.panes.contains(.thisMac))
        held.paired = false
        held.grants = [DeviceGrant(server: "gone", folder: "/Users/me/project", granted: Self.day)]
        settings.thisMac?.reload()
        #expect(settings.panes.contains(.thisMac), "a grant held outlives its server's pairing, so it can be revoked")
    }
}
