import DataConnections
import DataDiscovery
import Foundation
import InfrastructureConnection
import InfrastructureKeychain
import InfrastructureProcess
import Synchronization

/// The app's connections (GUI 7a): This Mac, always, and the servers it
/// paired with -- paired, tested, forgotten and chosen here, each server's
/// spawner made here for the router.
///
/// - **Standalone never needs a server.** Nothing here opens a connection,
///   builds a transport or reads the Keychain until a server is paired and a
///   run, a test or a pairing asks for one.
/// - **The token is the Keychain's alone**, with the server's pin, for this
///   device only; the paired servers' records hold no secret.
/// - **Never this Mac, never another channel.** A server address that is
///   this Mac's own is refused at pairing, and so is a server on another
///   channel than the build's.
public final class Connections: Sendable {
    public let channel: InstallChannel
    private let store: ConnectionsStore
    private let credentials: any CredentialStore
    private let makeTransport: @Sendable () -> any ConnectionTransport
    private let ownAddresses: @Sendable () -> Set<String>
    private let ownNames: @Sendable () -> Set<String>
    private let policy: ReconnectPolicy
    private let now: @Sendable () -> Date
    /// The transport, made at its first use, and each server's spawner.
    private let made = Mutex<(transport: (any ConnectionTransport)?, spawners: [String: RemoteSpawner])>((nil, [:]))

    public init(
        channel: InstallChannel, store: ConnectionsStore, credentials: any CredentialStore,
        transport: @escaping @Sendable () -> any ConnectionTransport,
        ownAddresses: @escaping @Sendable () -> Set<String> = LocalAddresses.interfaceAddresses,
        ownNames: @escaping @Sendable () -> Set<String> = LocalAddresses.hostNames,
        policy: ReconnectPolicy = .app, now: @escaping @Sendable () -> Date = Date.init
    ) {
        self.channel = channel
        self.store = store
        self.credentials = credentials
        makeTransport = transport
        self.ownAddresses = ownAddresses
        self.ownNames = ownNames
        self.policy = policy
        self.now = now
    }

    /// Whether a transport has been made: never, while nothing is paired
    /// and nothing asked (the anti-goal's test).
    public var transportMade: Bool { made.withLock { $0.transport != nil } }

    private var transport: any ConnectionTransport {
        made.withLock { made in
            if let transport = made.transport { return transport }
            let transport = makeTransport()
            made.transport = transport
            return transport
        }
    }

    // MARK: - What is paired, and what is in use

    public var servers: [PairedServer] { store.servers }

    public func server(_ id: String) -> PairedServer? { store.server(id) }

    /// The connection in use app-wide.
    public var active: ActiveConnection { store.active }

    /// Uses `connection` app-wide from now on.
    public func choose(_ connection: ActiveConnection) {
        store.active = connection
    }

    /// Forgets a server: its credential deleted from the Keychain, its
    /// record removed, and This Mac in use if it was. The server still lists
    /// this Mac until `apogee devices revoke` is run there.
    public func forget(_ id: String) throws {
        try credentials.delete(for: id)
        store.save(store.servers.filter { $0.id != id })
        made.withLock { _ = $0.spawners.removeValue(forKey: id) }
        if store.active == .server(id: id) { store.active = .thisMac }
    }

    // MARK: - The router's side

    /// The spawner for server `id`, or `nil` when it is not paired or its
    /// credential is gone -- which the router fails closed.
    public func spawner(for id: String) -> (any ChildSpawner)? {
        if let kept = made.withLock({ $0.spawners[id] }) { return kept }
        guard let server = store.server(id), let credential = try? credentials.credential(for: id) else { return nil }
        let spawner = RemoteSpawner(
            endpoint: ServerEndpoint(host: server.host, port: server.port, pin: credential.pin, token: credential.token),
            transport: transport, policy: policy)
        made.withLock { $0.spawners[id] = spawner }
        return spawner
    }

    /// The app's router: a file URL to `local`, a server's handle to its spawner.
    public func router(local: any ChildSpawner) -> RoutingSpawner {
        RoutingSpawner(local: local) { [weak self] id in self?.spawner(for: id) }
    }

    /// What the library looks for: This Mac's binary, or the server in use
    /// -- its `version` and channel read over the connection.
    public func locate(
        _ connection: ActiveConnection, local: @Sendable () async -> DiscoveryOutcome
    ) async -> DiscoveryOutcome {
        guard case .server(let id) = connection else { return await local() }
        guard let server = store.server(id) else {
            return .unreachable(server: "The server", reason: "it is no longer paired -- choose another connection in Settings › Connections")
        }
        guard let spawner = spawner(for: id) else {
            return .unreachable(server: server.name, reason: "this Mac no longer holds its credential -- pair it again in Settings › Connections")
        }
        return await ServerDiscovery(spawner: router(local: spawner)).locate(server: id, name: server.name, channel: channel)
    }

    /// Test: the server's `version` over the connection.
    public func test(_ id: String) async -> Result<ServerDiscovery.Said, PairingRefusal> {
        guard let server = store.server(id), let spawner = spawner(for: id) else {
            return .failure(.unreachable("this Mac no longer holds its credential -- pair it again"))
        }
        switch await ServerDiscovery(spawner: router(local: spawner)).said(by: id) {
        case .success(let said):
            if let refusal = ServerDiscovery.channelRefusal(server: server.name, reported: said.channel, app: channel) {
                return .failure(.wrongChannel(refusal))
            }
            return .success(said)
        case .failure(let error):
            return .failure(.unreachable("\(error)"))
        }
    }

    // MARK: - Pairing

    /// What a server presented before anything was exchanged: its name and
    /// pin, and the address that answered.
    public struct Offered: Sendable, Equatable {
        public let identity: ServerIdentity
        public let host: String
        public let offer: PairingCode

        public init(identity: ServerIdentity, host: String, offer: PairingCode) {
            self.identity = identity
            self.host = host
            self.offer = offer
        }

        /// The pin's first groups, for the person to compare.
        public var pinGroups: String { CertificatePin.firstGroups(of: identity.pin) }
    }

    /// Whether `host` is this Mac: loopback, or one of its own addresses or names.
    public func isThisMac(_ host: String) -> Bool {
        let host = host.lowercased().trimmingCharacters(in: CharacterSet(charactersIn: "[]"))
        if host == "localhost" || host.hasPrefix("127.") || host == "::1" || host == "0.0.0.0" || host == "::" { return true }
        return ownAddresses().contains(host) || ownNames().contains(host) || ownNames().contains(host.hasSuffix(".") ? String(host.dropLast()) : host)
    }

    /// The pair sheet's first step: refuse this Mac, then reach the server
    /// and read what it presents, with nothing sent and nothing trusted. A QR
    /// code's own pin must be the one presented.
    public func identify(_ offer: PairingCode) async -> Result<Offered, PairingRefusal> {
        if offer.addresses.contains(where: isThisMac) {
            return .failure(.thisMac)
        }
        var reasons: [String] = []
        for host in offer.addresses {
            do {
                let identity = try await transport.identify(host: host, port: offer.port)
                if let pin = offer.pin, pin != identity.pin {
                    return .failure(.wrongPin(
                        "\(host) presented the pin \(CertificatePin.firstGroups(of: identity.pin)), not the QR code's \(CertificatePin.firstGroups(of: pin)): it is not the server that drew the code"))
                }
                return .success(Offered(identity: identity, host: host, offer: offer))
            } catch {
                reasons.append("\(host):\(offer.port): \((error as? ConnectionError)?.description ?? error.localizedDescription)")
            }
        }
        return .failure(.unreachable("Could not reach " + reasons.joined(separator: "; ")))
    }

    /// The second step, on the person's yes: the proof bound to the pin they
    /// saw, the token taken once, the server's channel checked, and only then
    /// the token and pin kept in the Keychain and the server listed.
    public func pair(_ offered: Offered, deviceName: String) async -> Result<PairedServer, PairingRefusal> {
        await exchange(offered, name: deviceName, kind: "mac", tokenPrefix: "apd_")
    }

    /// The same exchange for an app (the CLI's 59f, GUI 7d): the code is the
    /// one `apogee apps pair` drew on the server, where the person approved
    /// the app's scope; the server answers an `apa_` token, kept in the
    /// Keychain service this store was made with -- the embedding app's own
    /// -- beside the pin. The server's channel is not asked: an app's scope
    /// grants no command unless the person allowed one, so its record keeps
    /// none. `appName` is offered; the server's name for the app wins.
    public func pairApp(_ offered: Offered, appName: String) async -> Result<PairedServer, PairingRefusal> {
        await exchange(offered, name: appName, kind: nil, tokenPrefix: "apa_")
    }

    private func exchange(
        _ offered: Offered, name deviceName: String, kind: String?, tokenPrefix: String
    ) async -> Result<PairedServer, PairingRefusal> {
        let pin = offered.identity.pin
        let endpoint = ServerEndpoint(host: offered.host, port: offered.offer.port, pin: pin, token: nil)
        var body: [String: String] = ["proof": PairingProof.proof(code: offered.offer.code, pin: pin), "name": deviceName]
        if let kind { body["kind"] = kind }
        let answer: HTTPAnswer
        do {
            answer = try await transport.request(
                HTTPExchange(method: "POST", path: "/v1/pair", body: try JSONSerialization.data(withJSONObject: body)), to: endpoint)
        } catch {
            return .failure(.unreachable((error as? ConnectionError)?.description ?? error.localizedDescription))
        }
        switch answer.status {
        case 200: break
        case 401: return .failure(.codeRefused)
        default: return .failure(.server(answer.message))
        }
        guard let object = try? JSONSerialization.jsonObject(with: answer.body) as? [String: Any],
            let token = object["token"] as? String, token.hasPrefix(tokenPrefix)
        else {
            return .failure(.server(
                tokenPrefix == "apa_"
                    ? "the server's answer held no app token: was the code drawn by apogee apps pair?"
                    : "the server's answer held no device token"))
        }
        let device = object["name"] as? String ?? deviceName
        let id = UUID().uuidString.lowercased()
        let server = PairedServer(
            id: id, name: offered.identity.name, host: offered.host, addresses: offered.offer.addresses,
            port: offered.offer.port, channel: "", device: device, pairedAt: now())
        var kept = server
        // A device's channel is checked before anything is kept.
        if tokenPrefix == "apd_" {
            switch await channelCheck(server, pin: pin, token: token) {
            case .failure(let refusal): return .failure(refusal)
            case .success(let channel): kept.channel = channel
            }
        }
        do {
            try credentials.save(ServerCredential(token: token, pin: pin), for: id)
        } catch {
            return .failure(.keychain("\(error)"))
        }
        store.save(store.servers + [kept])
        return .success(kept)
    }

    /// The channel, asked with the new token before anything is kept.
    private func channelCheck(
        _ server: PairedServer, pin: String, token: String
    ) async -> Result<String, PairingRefusal> {
        let device = server.device
        let probe = RemoteSpawner(
            endpoint: ServerEndpoint(host: server.host, port: server.port, pin: pin, token: token),
            transport: transport, policy: policy)
        let said: ServerDiscovery.Said
        switch await ServerDiscovery(spawner: RoutingSpawner(local: probe) { _ in probe }).said(by: server.id) {
        case .success(let read): said = read
        case .failure(let error):
            return .failure(.unreachable("paired, but the server's version could not be read: \(error) -- on the server, run apogee devices revoke \(device), then pair again"))
        }
        if let refusal = ServerDiscovery.channelRefusal(server: server.name, reported: said.channel, app: channel) {
            return .failure(.wrongChannel("\(refusal) On the server, run apogee devices revoke \(device) to remove this Mac."))
        }
        return .success(said.channel ?? "")
    }
}

/// Why pairing, or a test, did not go through -- said to the person.
public enum PairingRefusal: Error, Equatable, CustomStringConvertible {
    /// The address is this Mac's own.
    case thisMac
    case unreachable(String)
    /// The server presented another pin than the QR code's.
    case wrongPin(String)
    /// The server refused the code (`401`).
    case codeRefused
    /// The server is on another channel than the build's.
    case wrongChannel(String)
    /// The server's own words for any other refusal.
    case server(String)
    case keychain(String)

    public var description: String {
        switch self {
        case .thisMac:
            "That address is this Mac. A Mac with Apogee keeps its pipes: pair with your server on another machine."
        case .codeRefused:
            "The server refused the code: it may have expired, been used, or been mistyped. Run apogee devices pair again on the server."
        case .unreachable(let said), .wrongPin(let said), .wrongChannel(let said), .server(let said): said
        case .keychain(let said): "Paired, but the Keychain would not keep the credential: \(said)"
        }
    }
}
