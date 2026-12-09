import DataConnections
import DataPreferences
import Foundation
import Testing

/// The app keeps ApogeeKit's connection records in its own preferences (GUI
/// 7a, carried across the package boundary by 7d): `Preferences` is the
/// `ConnectionsStore`'s storage, under the keys it always used.
@Suite("Connections kept in the app's preferences (GUI 7d)")
struct ConnectionsStorageTests {
    let server = PairedServer(
        id: "one", name: "studio.local", host: "192.168.1.20", addresses: ["192.168.1.20"], port: 8080, channel: "dev",
        device: "laptop", pairedAt: Date(timeIntervalSince1970: 1_796_700_000))

    @Test("the paired servers and the active connection round-trip through the preferences, under their keys")
    func roundTrip() {
        let defaults = MemoryStore()
        let preferences = Preferences(store: defaults)
        let store = ConnectionsStore(preferences: preferences)
        #expect(store.servers.isEmpty)
        #expect(store.active == .thisMac)
        store.save([server])
        store.active = .server(id: "one")
        let again = ConnectionsStore(preferences: Preferences(store: defaults))
        #expect(again.servers == [server])
        #expect(again.active == .server(id: "one"))
        #expect(defaults.string(forKey: "activeConnection") == "server:one")
        #expect(defaults.string(forKey: "pairedServers")?.contains("studio.local") == true)
        again.active = .thisMac
        #expect(preferences.activeConnection == nil)
        again.save([])
        #expect(preferences.pairedServers == nil)
    }
}
