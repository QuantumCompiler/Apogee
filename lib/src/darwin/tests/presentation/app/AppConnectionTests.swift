import BusinessConnections
import BusinessSession
import DataConnections
import DataDiscovery
import DataPreferences
import Foundation
import InfrastructureConnection
import InfrastructureKeychain
import PresentationShell
import Synchronization
import Testing

@testable import PresentationApp

/// A server that never answers, counting what was asked of it.
final class SilentServer: ConnectionTransport, @unchecked Sendable {
    private let asked = Mutex(0)
    var count: Int { asked.withLock { $0 } }

    func request(_ exchange: HTTPExchange, to endpoint: ServerEndpoint) async throws -> HTTPAnswer {
        asked.withLock { $0 += 1 }
        throw ConnectionError.unreachable("connection refused")
    }

    func events(_ exchange: HTTPExchange, to endpoint: ServerEndpoint) async throws -> AsyncThrowingStream<String, any Error> {
        asked.withLock { $0 += 1 }
        throw ConnectionError.unreachable("connection refused")
    }

    func open(_ path: String, to endpoint: ServerEndpoint) async throws -> any MessageChannel {
        asked.withLock { $0 += 1 }
        throw ConnectionError.unreachable("connection refused")
    }

    func identify(host: String, port: Int) async throws -> ServerIdentity {
        throw ConnectionError.unreachable("connection refused")
    }
}

/// The app's composition over its connection (GUI 7a).
@Suite("App: the connection (GUI 7a)", .timeLimit(.minutes(1)))
@MainActor
struct AppConnectionTests {
    static let studio = PairedServer(
        id: "studio", name: "studio.local", host: "studio.local", addresses: ["192.168.1.20"], port: 8080, channel: "dev",
        device: "laptop", pairedAt: Date(timeIntervalSince1970: 1_796_601_600))

    /// Connections over `transport`, with studio.local paired when `paired`.
    static func connections(
        _ preferences: Preferences, transport: SilentServer, paired: Bool, inUse: Bool
    ) -> Connections {
        let store = ConnectionsStore(preferences: preferences)
        let credentials = MemoryCredentialStore()
        if paired {
            store.save([studio])
            try? credentials.save(ServerCredential(token: "apd_" + String(repeating: "d", count: 64), pin: "sha256//x"), for: "studio")
        }
        if inUse { store.active = .server(id: "studio") }
        return Connections(
            channel: .dev, store: store, credentials: credentials, transport: { transport },
            policy: ReconnectPolicy(attempts: 1, delay: .milliseconds(1)))
    }

    @Test("nothing paired: no indicator, the title the build's, and no transport made")
    func standalone() {
        let preferences = Preferences(store: MemoryStore())
        let transport = SilentServer()
        let connections = Self.connections(preferences, transport: transport, paired: false, inUse: false)
        let model = AppViewModel(info: ["ApogeeChannel": "dev"], preferences: preferences, connections: connections)
        #expect(model.shell.connection == nil)
        #expect(model.title == "Apogee Dev")
        #expect(!connections.transportMade)
        #expect(model.settings.connections != nil, "Settings › Connections is wired")
    }

    @Test("a server paired, This Mac in use: the indicator says This Mac and offers the server")
    func pairedOnThisMac() {
        let preferences = Preferences(store: MemoryStore())
        let connections = Self.connections(preferences, transport: SilentServer(), paired: true, inUse: false)
        let model = AppViewModel(info: ["ApogeeChannel": "dev"], preferences: preferences, connections: connections)
        let state = model.shell.connection
        #expect(state?.kind == .thisMac)
        #expect(state?.choices.map(\.name) == ["This Mac", "studio.local"])
        #expect(model.title == "Apogee Dev")
        #expect(!connections.transportMade)
    }

    @Test("the server in use unreachable: said in the title and indicator, no binary handed to any place, this Mac never run")
    func unreachableNeverFallsBack() async throws {
        let preferences = Preferences(store: MemoryStore())
        let transport = SilentServer()
        let connections = Self.connections(preferences, transport: transport, paired: true, inUse: true)
        let model = AppViewModel(info: ["ApogeeChannel": "dev"], preferences: preferences, connections: connections)
        #expect(model.title == "Apogee Dev — studio.local")
        await model.start()
        #expect(model.sessions.binaryURL == nil, "never this Mac's binary in the server's place")
        #expect(model.settings.binary == nil)
        let state = try #require(model.shell.connection)
        #expect(state.kind == .unreachable)
        #expect(state.label == "studio.local — unreachable")
        #expect(transport.count > 0, "the server was asked")
        #expect(model.shell.connection?.localOnly(.video) != nil)
    }

    @Test("This Mac chosen from the indicator: the connection switched and said")
    func chooseThisMac() async {
        let preferences = Preferences(store: MemoryStore())
        let connections = Self.connections(preferences, transport: SilentServer(), paired: true, inUse: true)
        let model = AppViewModel(info: ["ApogeeChannel": "dev"], preferences: preferences, connections: connections)
        model.shell.chooseConnection(nil)
        #expect(connections.active == .thisMac)
        #expect(model.shell.toast?.text == "Using This Mac")
        #expect(model.title == "Apogee Dev")
    }

    @Test("a server's own window keeps its server whatever the main window uses, and its window state is its own")
    func serverWindowFixed() {
        let preferences = Preferences(store: MemoryStore(["route": "voice"]))
        let connections = Self.connections(preferences, transport: SilentServer(), paired: true, inUse: false)
        let main = AppViewModel(info: ["ApogeeChannel": "dev"], preferences: preferences, connections: connections)
        let window = AppViewModel(server: "studio", beside: main, bundle: .main)
        #expect(window.connection == .server(id: "studio"))
        #expect(window.shell.connection?.fixed == true)
        #expect(window.shell.route == .sessions, "the main window's place stays the main window's")
        window.choose(nil)
        #expect(window.connection == .server(id: "studio"))
        #expect(main.connection == .thisMac)
        #expect(window.children === main.children)
    }
}
