import DataConnections
import DataPreferences
import Foundation
import Testing

@Suite("PairingCode")
struct PairingCodeTests {
    @Test("a typed code with its address and port; the port is serve's 8080 unless given")
    func typed() throws {
        let code = try PairingCode.typed(code: "k7m2q-8xr4t", host: " studio.local ", port: "").get()
        #expect(code == .typed(code: "k7m2q-8xr4t", host: "studio.local", port: 8080))
        #expect(code.addresses == ["studio.local"])
        #expect(code.pin == nil)
        #expect(try PairingCode.typed(code: "K7M2Q 8XR4T", host: "[fe80::1]", port: "9000").get().port == 9000)
    }

    @Test("a code that is not ten of Crockford's characters, no address, or a bad port is said, by its field")
    func typedRefusals() {
        guard case .failure(.code) = PairingCode.typed(code: "K7M2Q", host: "a", port: "") else { Issue.record("short"); return }
        guard case .failure(.code) = PairingCode.typed(code: "K7M2Q-8XR4U", host: "a", port: "") else { Issue.record("U"); return }
        guard case .failure(.address) = PairingCode.typed(code: "K7M2Q-8XR4T", host: " ", port: "") else { Issue.record("host"); return }
        guard case .failure(.port) = PairingCode.typed(code: "K7M2Q-8XR4T", host: "a", port: "70000") else { Issue.record("port"); return }
    }

    @Test("the QR code's payload, its pin and secret carried")
    func scanned() throws {
        let text = #"{"apogee_pair":1,"addresses":["192.168.1.20","studio.local"],"port":8080,"pin":"sha256//abc=","secret":"S3CR3T"}"#
        let code = try PairingCode.scanned(text).get()
        #expect(code == .scanned(addresses: ["192.168.1.20", "studio.local"], port: 8080, pin: "sha256//abc=", secret: "S3CR3T"))
        #expect(code.code == "S3CR3T")
        #expect(code.pin == "sha256//abc=")
    }

    @Test("a QR code that is not Apogee's, or of a newer kind, or missing a field, is said")
    func scannedRefusals() {
        for text in ["https://example.com", #"{"apogee_pair":2,"addresses":["a"],"port":1,"pin":"sha256//x","secret":"s"}"#,
            #"{"apogee_pair":1,"addresses":[],"port":8080,"pin":"sha256//x","secret":"s"}"#]
        {
            guard case .failure(.qr) = PairingCode.scanned(text) else { Issue.record("\(text)"); continue }
        }
    }
}

@Suite("ConnectionsStore")
struct ConnectionsStoreTests {
    let server = PairedServer(
        id: "one", name: "studio.local", host: "192.168.1.20", addresses: ["192.168.1.20"], port: 8080, channel: "dev",
        device: "laptop", pairedAt: Date(timeIntervalSince1970: 1_796_700_000))

    @Test("the paired servers and the active connection round-trip through the preferences")
    func roundTrip() {
        let preferences = Preferences(store: MemoryStore())
        let store = ConnectionsStore(preferences: preferences)
        #expect(store.servers.isEmpty)
        #expect(store.active == .thisMac)
        store.save([server])
        store.active = .server(id: "one")
        let again = ConnectionsStore(preferences: preferences)
        #expect(again.servers == [server])
        #expect(again.server("one") == server)
        #expect(again.active == .server(id: "one"))
        #expect(preferences.activeConnection == "server:one")
        again.active = .thisMac
        #expect(preferences.activeConnection == nil)
        again.save([])
        #expect(preferences.pairedServers == nil)
    }

    @Test("an unreadable record is no crash: nothing paired")
    func unreadable() {
        let preferences = Preferences(store: MemoryStore())
        preferences.pairedServers = "not json"
        #expect(ConnectionsStore(preferences: preferences).servers.isEmpty)
        #expect(ActiveConnection(stored: "server:") == .thisMac)
        #expect(ActiveConnection(stored: "garbage") == .thisMac)
    }

    @Test("the authority brackets an IPv6 address")
    func authority() {
        var v6 = server
        v6.host = "fe80::1"
        #expect(v6.authority == "[fe80::1]:8080")
        #expect(server.authority == "192.168.1.20:8080")
    }
}
