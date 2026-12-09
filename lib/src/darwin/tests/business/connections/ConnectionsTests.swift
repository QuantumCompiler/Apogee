import BusinessConnections
import DataConnections
import DataDiscovery
import DataProtocol
import Foundation
import InfrastructureConnection
import InfrastructureKeychain
import InfrastructureProcess
import Synchronization
import Testing

/// A local spawner that records what it was asked and runs nothing.
final class RecordingSpawner: ChildSpawner, @unchecked Sendable {
    private let asked = Mutex<[ChildCommand]>([])
    var commands: [ChildCommand] { asked.withLock { $0 } }

    func spawn(_ command: ChildCommand) throws -> any RunningChild {
        asked.withLock { $0.append(command) }
        throw ChildError.couldNotStart(executable: command.executable.path, reason: "recorded only")
    }
}

final class Counter: Sendable {
    private let value = Mutex(0)
    var count: Int { value.withLock { $0 } }
    func add() { value.withLock { $0 += 1 } }
}

let quick = ReconnectPolicy(attempts: 1, delay: .milliseconds(1))
let pin = "sha256//9ndc7uEkofq0oETc9vPC5bEqGudngHxu6uBEHnfb8oM="
let token = "apd_" + String(repeating: "b", count: 64)

/// A world: a store in memory, a credential store in memory, a scripted
/// transport counted as it is made, and this Mac's addresses fixed.
struct World {
    let preferences = MemoryConnectionsStorage()
    let credentials = MemoryCredentialStore()
    let transport = ScriptedTransport()
    let made = Counter()
    let connections: Connections

    init(channel: InstallChannel = .dev) {
        let transport = transport
        let made = made
        connections = Connections(
            channel: channel, store: ConnectionsStore(storage: preferences), credentials: credentials,
            transport: {
                made.add()
                return transport
            },
            ownAddresses: { ["192.168.1.5", "127.0.0.1", "::1"] }, ownNames: { ["mymac", "mymac.local", "localhost"] },
            policy: quick, now: { Date(timeIntervalSince1970: 1_796_700_000) })
    }

    /// A server answering the pair exchange and `version` on `channel`.
    func serve(channel: String, pairStatus: Int = 200, issuing: String = token) {
        transport.identity = .success(ServerIdentity(name: "studio.local", pin: pin))
        transport.answer = { exchange in
            switch exchange.path {
            case "/v1/pair":
                pairStatus == 200
                    ? answer(200, #"{"object":"device.pairing","name":"laptop","kind":"mac","token":"\#(issuing)","pin":"\#(pin)"}"#)
                    : answer(pairStatus, #"{"error":{"message":"no","type":"authentication_error"}}"#)
            case "/v1/harness/run":
                answer(200, #"{"object":"harness.run","exit":0,"stdout":"apogee 0.2.4 (b59bd9c8, 2026-12-06, macos-arm64)\nchannel: \#(channel)\n","stderr_tail":""}"#)
            default: answer(404, "")
            }
        }
    }

    func pair(app: String? = nil) async -> Result<PairedServer, PairingRefusal> {
        let offer = try! PairingCode.typed(code: "K7M2Q-8XR4T", host: "studio.local", port: "8080").get()
        switch await connections.identify(offer) {
        case .success(let offered):
            if let app { return await connections.pairApp(offered, appName: app) }
            return await connections.pair(offered, deviceName: "laptop")
        case .failure(let refusal): return .failure(refusal)
        }
    }
}

@Suite("RoutingSpawner")
struct RoutingSpawnerTests {
    @Test("a file goes to the local spawner; nothing remote is asked, no transport made")
    func fileGoesLocal() throws {
        let world = World()
        let local = RecordingSpawner()
        let router = world.connections.router(local: local)
        #expect(throws: ChildError.self) { try router.spawn(ChildCommand(executable: URL(fileURLWithPath: "/usr/local/bin/apogee"))) }
        #expect(local.commands.count == 1)
        #expect(!world.connections.transportMade)
        #expect(world.made.count == 0, "standalone never builds a transport")
    }

    @Test("a handle naming no paired server fails closed, never running a local binary")
    func unknownHandleFailsClosed() {
        let world = World()
        let local = RecordingSpawner()
        let router = world.connections.router(local: local)
        #expect(throws: ChildError.self) { try router.spawn(ChildCommand(executable: ConnectionHandle.url(for: "nobody"))) }
        #expect(throws: ChildError.self) { try router.spawn(ChildCommand(executable: URL(string: "https://example.com/apogee")!)) }
        #expect(local.commands.isEmpty)
        #expect(!world.connections.transportMade)
    }

    @Test("a paired server's handle goes to that server, over its connection")
    func handleGoesToTheServer() async throws {
        let world = World()
        world.serve(channel: "dev")
        let paired = try await world.pair().get()
        let local = RecordingSpawner()
        let run = try await world.connections.router(local: local).capture(
            ChildCommand(executable: ConnectionHandle.url(for: paired.id), arguments: ["models", "list"]), timeout: .seconds(5))
        #expect(run.exit.succeeded)
        #expect(local.commands.isEmpty)
        #expect(world.transport.endpoints.last?.token == token)
        #expect(world.transport.endpoints.last?.pin == pin)
    }

    @Test("the handle names its server, and only a handle does")
    func handles() {
        #expect(ConnectionHandle.serverID(of: ConnectionHandle.url(for: "abc")) == "abc")
        #expect(ConnectionHandle.serverID(of: URL(fileURLWithPath: "/usr/bin/apogee")) == nil)
    }
}

@Suite("Connections: pairing")
struct PairingTests {
    @Test("a dev build pairs with a dev server: the proof bound to the pin, the token and pin in the Keychain alone")
    func pairs() async throws {
        let world = World(channel: .dev)
        world.serve(channel: "dev")
        let paired = try await world.pair().get()
        #expect(paired.name == "studio.local")
        #expect(paired.channel == "dev")
        #expect(paired.device == "laptop")
        #expect(world.connections.servers == [paired])
        #expect(try world.credentials.credential(for: paired.id) == ServerCredential(token: token, pin: pin))
        let pairBody = object(world.transport.requests.first { $0.path == "/v1/pair" }?.body)
        #expect(pairBody["proof"] as? String == PairingProof.proof(code: "K7M2Q-8XR4T", pin: pin))
        #expect(world.transport.endpoints.first?.token == nil, "nothing to send before the exchange")
        // The token is nowhere but the Keychain: not the preferences, not a URL.
        let kept = [world.preferences.pairedServers ?? "", world.preferences.activeConnection ?? ""].joined()
        #expect(!kept.contains("apd_"))
        #expect(!kept.contains(pin))
        #expect(world.transport.requests.allSatisfy { exchange in exchange.query.allSatisfy { !($0.value ?? "").contains("apd_") } })
        #expect(world.connections.active == .thisMac, "paired, not yet in use")
    }

    @Test("an app pairs with an apps-pair code (59f, GUI 7d): its apa_ token and the pin in the Keychain alone, no command asked")
    func pairsAnApp() async throws {
        let appToken = "apa_" + String(repeating: "c", count: 64)
        let world = World(channel: .release)
        world.serve(channel: "release", issuing: appToken)
        let paired = try await world.pair(app: "portfolio").get()
        #expect(try world.credentials.credential(for: paired.id) == ServerCredential(token: appToken, pin: pin))
        let pairBody = object(world.transport.requests.first { $0.path == "/v1/pair" }?.body)
        #expect(pairBody["name"] as? String == "portfolio" && pairBody["kind"] == nil, "an app offers its name, no device kind")
        #expect(!world.transport.requests.contains { $0.path == "/v1/harness/run" }, "an app's scope may grant no command")
        #expect(paired.channel.isEmpty)
        // The handle the embedder keeps holds no secret: reflected, no field
        // is a token and no value says one.
        let fields = Mirror(reflecting: paired).children
        #expect(!fields.contains { ($0.label ?? "").lowercased().contains("token") || ($0.label ?? "").lowercased().contains("pin") })
        #expect(!fields.contains { "\($0.value)".contains("apa_") || "\($0.value)".contains(pin) })
        let kept = [world.preferences.pairedServers ?? "", world.preferences.activeConnection ?? ""].joined()
        #expect(!kept.contains("apa_") && !kept.contains(pin))
    }

    @Test("a device token where an app's is expected, or an app's where a device's is, is refused and nothing kept")
    func tokenKinds() async {
        let world = World(channel: .dev)
        world.serve(channel: "dev")
        guard case .failure(.server(let said)) = await world.pair(app: "portfolio") else {
            Issue.record("an apd_ token taken for an app")
            return
        }
        #expect(said.contains("apps pair"))
        let other = World(channel: .dev)
        other.serve(channel: "dev", issuing: "apa_" + String(repeating: "c", count: 64))
        guard case .failure = await other.pair() else {
            Issue.record("an apa_ token taken for this Mac")
            return
        }
        #expect(world.connections.servers.isEmpty && other.connections.servers.isEmpty)
    }

    @Test("the wrong channel is refused, naming it, and nothing is kept", arguments: [
        (InstallChannel.dev, "release"), (InstallChannel.release, "dev"), (InstallChannel.release, "test"), (InstallChannel.dev, "test"),
    ])
    func wrongChannel(_ app: InstallChannel, _ server: String) async {
        let world = World(channel: app)
        world.serve(channel: server)
        guard case .failure(.wrongChannel(let said)) = await world.pair() else {
            Issue.record("\(app) paired with \(server)")
            return
        }
        #expect(said.contains("is on the \(server) channel"))
        #expect(said.contains("apogee devices revoke laptop"))
        #expect(world.connections.servers.isEmpty)
        #expect(world.credentials.servers.isEmpty)
    }

    @Test("this Mac's own address is refused at pairing, with nothing sent", arguments: [
        "127.0.0.1", "localhost", "::1", "192.168.1.5", "mymac.local", "[::1]",
    ])
    func thisMac(_ host: String) async throws {
        let world = World()
        let offer = try PairingCode.typed(code: "K7M2Q-8XR4T", host: host, port: "8080").get()
        guard case .failure(.thisMac) = await world.connections.identify(offer) else {
            Issue.record("\(host) was not refused")
            return
        }
        #expect(!world.connections.transportMade)
    }

    @Test("a code the server refuses is said; a QR code whose pin is not the server's is refused before any exchange")
    func refusals() async throws {
        let world = World()
        world.serve(channel: "dev", pairStatus: 401)
        guard case .failure(.codeRefused) = await world.pair() else { Issue.record("401 not said"); return }
        let qr = try PairingCode.scanned(
            #"{"apogee_pair":1,"addresses":["studio.local"],"port":8080,"pin":"sha256//another=","secret":"S"}"#
        ).get()
        guard case .failure(.wrongPin) = await world.connections.identify(qr) else { Issue.record("pin not held"); return }
    }

    @Test("forget: the credential deleted, the record gone, This Mac in use again")
    func forget() async throws {
        let world = World()
        world.serve(channel: "dev")
        let paired = try await world.pair().get()
        world.connections.choose(.server(id: paired.id))
        try world.connections.forget(paired.id)
        #expect(world.connections.servers.isEmpty)
        #expect(world.credentials.servers.isEmpty)
        #expect(world.connections.active == .thisMac)
        #expect(world.connections.spawner(for: paired.id) == nil)
    }
}

@Suite("Connections: discovery over a server")
struct ServerDiscoveryTests {
    @Test("This Mac locates as it always has; a server locates as its handle, its version read over the connection")
    func locate() async throws {
        let world = World()
        let local = DiscoveryOutcome.notFound(skipped: [], channel: .dev)
        #expect(await world.connections.locate(.thisMac) { local } == local)
        #expect(!world.connections.transportMade)
        world.serve(channel: "dev")
        let paired = try await world.pair().get()
        guard case .found(let found, _) = await world.connections.locate(.server(id: paired.id), local: { local }) else {
            Issue.record("not found")
            return
        }
        #expect(found.url == ConnectionHandle.url(for: paired.id))
        #expect(found.source == .server)
        #expect(found.version == "0.2.4")
    }

    @Test("a server lost, or one that changed channel, is unreachable -- never this Mac")
    func unreachable() async throws {
        let world = World()
        world.serve(channel: "dev")
        let paired = try await world.pair().get()
        world.serve(channel: "release")
        guard case .unreachable(let name, let reason) = await world.connections.locate(.server(id: paired.id), local: { .notFound(skipped: []) })
        else { Issue.record("not refused"); return }
        #expect(name == "studio.local")
        #expect(reason.contains("release channel"))
        world.transport.answer = { _ in answer(503, #"{"error":{"message":"server_busy"}}"#) }
        guard case .unreachable = await world.connections.locate(.server(id: paired.id), local: { .notFound(skipped: []) }) else {
            Issue.record("not unreachable")
            return
        }
        guard case .unreachable = await world.connections.locate(.server(id: "gone"), local: { .notFound(skipped: []) }) else {
            Issue.record("an unpaired server fell back")
            return
        }
    }

    @Test("version's channel line read; a server that says none is refused by name")
    func channelLine() {
        #expect(ServerDiscovery.read("apogee 0.2.4 (x)\nchannel: dev\nroot: /x")?.channel == "dev")
        #expect(ServerDiscovery.read("not apogee") == nil)
        #expect(ServerDiscovery.channelRefusal(server: "s", reported: nil, app: .release)?.contains("did not say") == true)
        #expect(ServerDiscovery.channelRefusal(server: "s", reported: "release", app: .release) == nil)
    }
}

@Suite("One protocol, two transports")
struct OneProtocolTests {
    static let fixture = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
        .appendingPathComponent("../../data/protocol/Fixtures/mock-actor.jsonl").standardizedFileURL

    @Test("the recorded mock-actor stream, replayed over the fake connection, decodes exactly as over the pipe")
    func recordedFixture() async throws {
        let recorded = try String(contentsOf: Self.fixture, encoding: .utf8).split(separator: "\n").map(String.init)
        // The server adds `seq` to each event's own bytes (the CLI's 59b).
        let relayed = recorded.enumerated().map { index, line in
            String(line.dropLast()) + #","seq":\#(index + 1)}"#
        }
        let channel = ScriptedChannel { line, channel in
            guard object(line)["type"] as? String == "net_connect" else {
                if object(line)["type"] as? String == "net_end" { channel.finish(.closed(reason: "the session ended")) }
                return
            }
            relayed.forEach { channel.say($0) }
            channel.say(#"{"type":"net_connected","session":"s1","last_seq":\#(relayed.count)}"#)
        }
        let transport = ScriptedTransport(channels: [.success(channel)])
        let child = try RemoteSpawner(endpoint: ServerEndpoint(host: "s", port: 1, pin: pin, token: token), transport: transport, policy: quick)
            .spawn(ChildCommand(executable: URL(fileURLWithPath: "/x"), arguments: ["chat", "--output-format", "stream-json", "--input-format", "stream-json"]))
        var lines: [String] = []
        for await line in child.lines {
            lines.append(line)
            if lines.count == recorded.count { child.closeInput() }
        }
        let overPipe = recorded.map { EventDecoder.decode(line: $0) }
        let overConnection = lines.map { EventDecoder.decode(line: $0) }
        #expect(overConnection.map(\.type) == overPipe.map(\.type))
        #expect(overConnection.map(\.kind) == overPipe.map(\.kind))
    }
}
