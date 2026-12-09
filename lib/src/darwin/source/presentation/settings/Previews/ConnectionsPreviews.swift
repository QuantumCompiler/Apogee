#if DEBUG
import BusinessConnections
import DataConnections
import DataPreferences
import Foundation
import InfrastructureConnection
import InfrastructureKeychain

/// A server for the Connections previews (ADR 0004): no socket, it presents
/// its name and pin, answers the pair exchange and `version` on its channel,
/// and holds no session. Nothing leaves the Mac.
struct PreviewServer: ConnectionTransport {
    static let pin = "sha256//9ndc7uEkofq0oETc9vPC5bEqGudngHxu6uBEHnfb8oM="
    static let token = "apd_" + String(repeating: "0", count: 64)

    var name = "studio.local"
    var channel = "dev"
    var pairStatus = 200
    var reachable = true

    func request(_ exchange: HTTPExchange, to endpoint: ServerEndpoint) async throws -> HTTPAnswer {
        guard reachable else { throw ConnectionError.unreachable("connection refused") }
        switch exchange.path {
        case "/v1/pair":
            let body =
                pairStatus == 200
                ? #"{"object":"device.pairing","name":"laptop","kind":"mac","token":"\#(Self.token)","pin":"\#(Self.pin)"}"#
                : #"{"error":{"message":"no","type":"authentication_error"}}"#
            return HTTPAnswer(status: pairStatus, body: Data(body.utf8))
        case "/v1/harness/run":
            let body = #"{"object":"harness.run","exit":0,"stdout":"apogee 0.2.4 (b59bd9c8, 2026-12-06, macos-arm64)\nchannel: \#(channel)\n","stderr_tail":""}"#
            return HTTPAnswer(status: 200, body: Data(body.utf8))
        default:
            return HTTPAnswer(status: 404, body: Data())
        }
    }

    func events(_ exchange: HTTPExchange, to endpoint: ServerEndpoint) async throws -> AsyncThrowingStream<String, any Error> {
        throw ConnectionError.unreachable("no events in a preview")
    }

    func open(_ path: String, to endpoint: ServerEndpoint) async throws -> any MessageChannel {
        throw ConnectionError.unreachable("no sessions in a preview")
    }

    func identify(host: String, port: Int) async throws -> ServerIdentity {
        guard reachable else { throw ConnectionError.unreachable("Could not reach \(host):\(port): connection refused.") }
        return ServerIdentity(name: name, pin: Self.pin)
    }
}

/// The Connections pane's view-model for its previews: preferences and the
/// credentials in memory -- never the person's defaults or Keychain.
@MainActor
enum ConnectionsPreview {
    nonisolated static let paired = Date(timeIntervalSince1970: 1_796_601_600)

    /// Connections over `server`, with `servers` already paired, `inUse` the
    /// one in use.
    static func connections(
        _ server: PreviewServer = PreviewServer(), servers: [PairedServer] = [], inUse: String? = nil
    ) -> Connections {
        let preferences = Preferences(store: MemoryStore())
        let store = ConnectionsStore(preferences: preferences)
        let credentials = MemoryCredentialStore()
        store.save(servers)
        for paired in servers {
            try? credentials.save(ServerCredential(token: PreviewServer.token, pin: PreviewServer.pin), for: paired.id)
        }
        store.active = inUse.map { .server(id: $0) } ?? .thisMac
        return Connections(
            channel: .dev, store: store, credentials: credentials, transport: { server },
            ownAddresses: { ["192.168.1.5", "127.0.0.1", "::1"] }, ownNames: { ["laptop.local", "localhost"] },
            policy: ReconnectPolicy(attempts: 1, delay: .milliseconds(1)), now: { paired })
    }

    static let studio = PairedServer(
        id: "studio", name: "studio.local", host: "studio.local", addresses: ["192.168.1.20"], port: 8080, channel: "dev",
        device: "laptop", pairedAt: paired)

    static func settings(
        _ server: PreviewServer = PreviewServer(), servers: [PairedServer] = [], inUse: String? = nil
    ) -> ConnectionsSettings {
        let model = ConnectionsSettings(connections: connections(server, servers: servers, inUse: inUse), deviceName: "laptop")
        model.readQR = { _ in [#"{"apogee_pair":1,"addresses":["192.168.1.20","studio.local"],"port":8080,"pin":"\#(PreviewServer.pin)","secret":"K7M2Q-8XR4T"}"#] }
        return model
    }

    /// The pair sheet with a code typed for `host`.
    static func typed(_ model: ConnectionsSettings, host: String = "studio.local") -> ConnectionsSettings {
        model.beginPairing()
        model.code = "K7M2Q-8XR4T"
        model.address = host
        return model
    }
}
#endif
