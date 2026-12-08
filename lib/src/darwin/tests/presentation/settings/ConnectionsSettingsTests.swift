import BusinessConnections
import DataConnections
import DataDiscovery
import DataPreferences
import BusinessJobs
import Foundation
import InfrastructureConnection
import InfrastructureKeychain
import Synchronization
import Testing

@testable import PresentationSettings

/// A server with no socket: it presents `name` and `pin`, answers the pair
/// exchange with `status`, and `version` on `channel`. Records each path.
final class ServerTransport: ConnectionTransport, @unchecked Sendable {
    static let pin = "sha256//9ndc7uEkofq0oETc9vPC5bEqGudngHxu6uBEHnfb8oM="
    static let token = "apd_" + String(repeating: "c", count: 64)

    private let kept = Mutex<[String]>([])
    var paths: [String] { kept.withLock { $0 } }
    let identity: Result<ServerIdentity, ConnectionError>
    let channel: String
    let pairStatus: Int
    private let up: Mutex<Bool>
    var reachable: Bool {
        get { up.withLock { $0 } }
        set { up.withLock { $0 = newValue } }
    }

    init(
        name: String = "studio.local", channel: String = "dev", pairStatus: Int = 200, reachable: Bool = true,
        identity: Result<ServerIdentity, ConnectionError>? = nil
    ) {
        self.identity = identity ?? .success(ServerIdentity(name: name, pin: Self.pin))
        self.channel = channel
        self.pairStatus = pairStatus
        up = Mutex(reachable)
    }

    func request(_ exchange: HTTPExchange, to endpoint: ServerEndpoint) async throws -> HTTPAnswer {
        kept.withLock { $0.append(exchange.path) }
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
        throw ConnectionError.unreachable("no events here")
    }

    func open(_ path: String, to endpoint: ServerEndpoint) async throws -> any MessageChannel {
        throw ConnectionError.unreachable("no sessions here")
    }

    func identify(host: String, port: Int) async throws -> ServerIdentity { try identity.get() }
}

@MainActor
private struct Pane {
    let preferences = Preferences(store: MemoryStore())
    let credentials = MemoryCredentialStore()
    let transport: ServerTransport
    let connections: Connections
    let model: ConnectionsSettings
    let said = Box<[String]>([])
    let used = Box<[ActiveConnection]>([])

    init(_ transport: ServerTransport = ServerTransport(), channel: InstallChannel = .dev) {
        self.transport = transport
        connections = Connections(
            channel: channel, store: ConnectionsStore(preferences: preferences), credentials: credentials,
            transport: { transport },
            ownAddresses: { ["192.168.1.5", "127.0.0.1"] }, ownNames: { ["mymac.local", "localhost"] },
            policy: ReconnectPolicy(attempts: 1, delay: .milliseconds(1)),
            now: { Date(timeIntervalSince1970: 1_796_700_000) })
        model = ConnectionsSettings(connections: connections, deviceName: "laptop")
        let said = said
        let used = used
        model.say = { said.value.append($0) }
        model.use = { used.value.append($0) }
    }

    /// Pairs by code with studio.local, through the sheet.
    func pairByCode(code: String = "K7M2Q-8XR4T", host: String = "studio.local") async {
        model.beginPairing()
        model.code = code
        model.address = host
        await model.connect()
        await model.pair()
    }
}

@MainActor
final class Box<Value> {
    var value: Value
    init(_ value: Value) { self.value = value }
}

@Suite("Settings › Connections (GUI 7a)", .timeLimit(.minutes(1)))
@MainActor
struct ConnectionsSettingsTests {
    @Test("nothing paired: This Mac alone, in use, and no transport made")
    func nothingPaired() {
        let pane = Pane()
        #expect(pane.model.rows.map(\.name) == ["This Mac"])
        #expect(pane.model.rows.first?.inUse == true)
        #expect(pane.model.nothingPaired)
        #expect(pane.model.serverInUse == nil)
        #expect(!pane.connections.transportMade)
    }

    @Test("pairing by code: Connect shows the server's name and pin's first groups; Pair keeps it and lists it")
    func pairsByCode() async {
        let pane = Pane()
        pane.model.beginPairing()
        #expect(!pane.model.canConnect)
        pane.model.code = "K7M2Q-8XR4T"
        pane.model.address = "studio.local"
        #expect(pane.model.canConnect)
        await pane.model.connect()
        guard case .confirming(let name, let groups) = pane.model.step else {
            Issue.record("expected the confirm step, got \(pane.model.step)")
            return
        }
        #expect(name == "studio.local")
        #expect(groups == CertificatePin.firstGroups(of: ServerTransport.pin))
        #expect(pane.connections.servers.isEmpty, "nothing kept before the person's yes")
        await pane.model.pair()
        #expect(!pane.model.pairing)
        #expect(pane.model.rows.map(\.name) == ["This Mac", "studio.local"])
        #expect(pane.model.rows.last?.detail.contains("studio.local:8080 · dev channel") == true)
        #expect(pane.said.value == ["Paired with studio.local"])
        #expect(pane.model.rows.first?.inUse == true, "pairing does not switch the app")
        #expect(pane.used.value.isEmpty)
    }

    @Test("a code that is not a pairing code is refused in words before anything is reached")
    func badCode() async {
        let transport = ServerTransport()
        let pane = Pane(transport)
        pane.model.beginPairing()
        pane.model.code = "hello"
        pane.model.address = "studio.local"
        await pane.model.connect()
        #expect(pane.model.refusal != nil)
        #expect(pane.model.step == .entering)
        #expect(transport.paths.isEmpty)
    }

    @Test("this Mac's own address is refused: the app never pairs with itself")
    func ownMac() async {
        let pane = Pane()
        pane.model.beginPairing()
        pane.model.code = "K7M2Q-8XR4T"
        pane.model.address = "localhost"
        await pane.model.connect()
        #expect(pane.model.refusal == PairingRefusal.thisMac.description)
        #expect(pane.model.step == .entering)
    }

    @Test("a refused code says so, keeps nothing and returns to the code")
    func codeRefused() async {
        let pane = Pane(ServerTransport(pairStatus: 401))
        await pane.pairByCode()
        #expect(pane.model.pairing)
        #expect(pane.model.refusal == PairingRefusal.codeRefused.description)
        #expect(pane.model.step == .entering)
        #expect(pane.connections.servers.isEmpty)
        #expect(pane.credentials.servers.isEmpty)
    }

    @Test("a server on another channel is refused, nothing kept")
    func wrongChannel() async {
        let pane = Pane(ServerTransport(channel: "release"), channel: .dev)
        await pane.pairByCode()
        #expect(pane.model.refusal?.contains("release") == true)
        #expect(pane.connections.servers.isEmpty)
        #expect(pane.credentials.servers.isEmpty)
    }

    @Test("an unreachable address is said, and the sheet stays to try again")
    func unreachable() async {
        let pane = Pane(ServerTransport(identity: .failure(.unreachable("connection refused"))))
        pane.model.beginPairing()
        pane.model.code = "K7M2Q-8XR4T"
        pane.model.address = "192.168.1.20"
        await pane.model.connect()
        #expect(pane.model.refusal?.contains("connection refused") == true)
        #expect(pane.model.pairing)
        #expect(pane.model.canConnect)
    }

    @Test("a QR code read from an image fills the offer; an image with none says so")
    func readsQR() {
        let pane = Pane()
        pane.model.beginPairing()
        pane.model.way = .qr
        #expect(!pane.model.canConnect)
        pane.model.readQR = { _ in [] }
        pane.model.readImage(URL(fileURLWithPath: "/tmp/photo.png"))
        #expect(pane.model.refusal?.contains("No QR code was found in photo.png") == true)
        pane.model.readQR = { _ in ["not ours"] }
        pane.model.readImage(URL(fileURLWithPath: "/tmp/photo.png"))
        #expect(pane.model.refusal != nil)
        #expect(!pane.model.canConnect)
        pane.model.readQR = { _ in
            ["not ours", #"{"apogee_pair":1,"addresses":["192.168.1.20"],"port":8443,"pin":"\#(ServerTransport.pin)","secret":"K7M2Q-8XR4T"}"#]
        }
        pane.model.readImage(URL(fileURLWithPath: "/tmp/photo.png"))
        #expect(pane.model.refusal == nil)
        #expect(pane.model.scannedLine == "Read the code: 192.168.1.20:8443")
        #expect(pane.model.canConnect)
    }

    @Test("a QR code's offer reaches its server and checks the pin it carries")
    func qrConnects() async {
        let pane = Pane()
        pane.model.beginPairing()
        pane.model.way = .qr
        pane.model.readQR = { _ in
            [#"{"apogee_pair":1,"addresses":["192.168.1.20"],"port":8080,"pin":"\#(ServerTransport.pin)","secret":"K7M2Q-8XR4T"}"#]
        }
        pane.model.readImage(URL(fileURLWithPath: "/tmp/photo.png"))
        await pane.model.connect()
        #expect(pane.model.step == .confirming(name: "studio.local", pinGroups: CertificatePin.firstGroups(of: ServerTransport.pin)))
        await pane.model.pair()
        #expect(pane.model.rows.count == 2)
    }

    @Test("Settings lists Connections second; while a server is in use a key is this Mac's alone, never sent")
    func settingsWindow() async throws {
        let pane = Pane()
        await pane.pairByCode()
        let settings = SettingsViewModel(runner: SettingsViewModelTests().runner(), starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        settings.attach(pane.model)
        #expect(SettingsViewModel.Pane.allCases.prefix(2) == [.general, .connections])
        #expect(SettingsViewModel.Pane.connections.symbol == "network")
        #expect(settings.serverInUse == nil)
        pane.model.choose(try #require(pane.model.rows.last))
        #expect(settings.serverInUse == "studio.local")
        let runner = RecordingRunner()
        let onServer = SettingsViewModel(runner: runner, starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        onServer.attach(pane.model)
        await onServer.connect(binary: SettingsViewModelTests.binary, version: nil)
        await onServer.addKey("sk-secret", for: "anthropic")
        await onServer.removeKey(for: "anthropic")
        #expect(!runner.calls.contains { $0.contains("auth add") || $0.contains("auth clear") })
        #expect(runner.given.isEmpty)
    }

    @Test("Use switches the app and says so; choosing the one in use does nothing")
    func uses() async throws {
        let pane = Pane()
        await pane.pairByCode()
        let server = try #require(pane.model.rows.last)
        pane.model.choose(server)
        #expect(pane.connections.active == .server(id: try #require(server.serverID)))
        #expect(pane.used.value == [.server(id: server.serverID!)])
        #expect(pane.model.serverInUse == "studio.local")
        #expect(pane.said.value.last == "Using studio.local")
        pane.model.choose(try #require(pane.model.rows.last))
        #expect(pane.used.value.count == 1)
        pane.model.choose(try #require(pane.model.rows.first))
        #expect(pane.used.value.last == .thisMac)
    }

    @Test("Test reads the server's version and channel; a server gone is said on its row")
    func tests() async throws {
        let pane = Pane()
        await pane.pairByCode()
        let server = try #require(pane.model.rows.last)
        await pane.model.test(server)
        #expect(pane.model.tested[server.serverID!] == "Reached studio.local: apogee 0.2.4, dev channel")
        #expect(!pane.model.testFailed.contains(server.serverID!))
        pane.transport.reachable = false
        await pane.model.test(server)
        #expect(pane.model.tested[server.serverID!]?.hasPrefix("Could not reach studio.local: ") == true)
        #expect(pane.model.testFailed.contains(server.serverID!))
    }

    @Test("Forget asks first, naming the token and revoke; then deletes the credential and goes back to This Mac")
    func forgets() async throws {
        let pane = Pane()
        await pane.pairByCode()
        let server = try #require(pane.model.rows.last)
        pane.model.choose(server)
        let question = pane.model.forgetQuestion(try #require(pane.model.rows.last))
        #expect(question.title == "Forget studio.local?")
        #expect(question.message.contains("apogee devices revoke"))
        pane.model.confirmForget(try #require(pane.model.rows.last))
        #expect(pane.model.rows.map(\.name) == ["This Mac"])
        #expect(pane.credentials.servers.isEmpty)
        #expect(pane.connections.active == .thisMac)
        #expect(pane.used.value.last == .thisMac)
        #expect(pane.said.value.last == "Forgot studio.local")
    }
}
