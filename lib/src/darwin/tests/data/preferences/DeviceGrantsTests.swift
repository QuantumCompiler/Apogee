import DataPreferences
import Foundation
import Testing

@Suite("Device grants (GUI 7b)")
struct DeviceGrantsTests {
    let when = Date(timeIntervalSince1970: 1_796_600_000)

    @Test("a grant is kept one a line -- server, date, folder -- read back, and keyed by server and folder")
    func kept() {
        let store = MemoryStore()
        let preferences = Preferences(store: store)
        #expect(preferences.deviceGrants.isEmpty)
        let grant = DeviceGrant(server: "A1B2", folder: "/Users/me/My Project", granted: when)
        preferences.deviceGrants = [grant, DeviceGrant(server: "C3", folder: "/Users/me/web", granted: when)]
        #expect(store.string(forKey: "deviceGrants")?.split(separator: "\n").count == 2)
        #expect(store.string(forKey: "deviceGrants")?.hasPrefix("A1B2\t") == true)
        let read = Preferences(store: store).deviceGrants
        #expect(read == preferences.deviceGrants)
        #expect(read.first == grant)
        #expect(read.first?.id == DeviceGrant.key(server: "A1B2", folder: "/Users/me/My Project"))
        #expect(read.map(\.id).count == Set(read.map(\.id)).count)
    }

    @Test("revoked, a grant is gone; the last revoked leaves nothing stored")
    func revoked() {
        let store = MemoryStore()
        let preferences = Preferences(store: store)
        let grant = DeviceGrant(server: "A1B2", folder: "/Users/me/p", granted: when)
        preferences.deviceGrants = [grant]
        preferences.deviceGrants.removeAll { $0.id == grant.id }
        #expect(preferences.deviceGrants.isEmpty)
        #expect(store.string(forKey: "deviceGrants") == nil)
    }

    @Test("a line it cannot read is left out, never a crash; a tab in a folder's name is kept")
    func tolerant() {
        let store = MemoryStore(["deviceGrants": "garbage\nA\tnot-a-date\t/x\nB\t2026-12-07T10:00:00Z\t/Users/me/odd\tname"])
        let grants = Preferences(store: store).deviceGrants
        #expect(grants.count == 1)
        #expect(grants.first?.server == "B")
        #expect(grants.first?.folder == "/Users/me/odd\tname")
    }
}
