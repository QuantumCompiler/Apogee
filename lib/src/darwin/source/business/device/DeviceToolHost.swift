import BusinessJobs
import BusinessSession
import DataDiscovery
import Foundation
import InfrastructureProcess

/// A paired server, as the device relay needs it (GUI 7b): its id, the name
/// the person knows it by, and this Mac's name in its registry.
public struct DeviceServer: Sendable, Equatable {
    public let id: String
    public let name: String
    /// This Mac's paired name on the server: what its `tool_request` names,
    /// and the `<device>` of `device__<device>__<tool>`.
    public let device: String

    public init(id: String, name: String, device: String) {
        self.id = id
        self.name = name
        self.device = device
    }

    /// The device's name as a word, as the CLI makes it for a tool's name
    /// (60b): each byte outside `[A-Za-z0-9-]` a `-`.
    public var word: String {
        let made = String(device.utf8.map { byte -> Character in
            let c = Character(UnicodeScalar(byte))
            return (c.isASCII && (c.isLetter || c.isNumber)) || c == "-" ? c : "-"
        })
        return made.isEmpty ? "device" : made
    }
}

/// Where sessions come from, with this Mac's files offered to a served one
/// (GUI 7b): a session on a paired server is wrapped in a `DeviceSession`,
/// which offers the folder it opened in -- once the person has granted it --
/// through this Mac's own `apogee`, and relays each device call. Every other
/// session is handed on as its base opened it: a local session never reaches
/// this code, so with no server paired nothing changes.
public struct DeviceToolHost: ChatStarting {
    /// The starter every session opens through, wrapped or not.
    public let base: any ChatStarting
    private let book: DeviceGrantBook
    private let spawner: any ChildSpawner
    private let server: @Sendable (URL) -> DeviceServer?
    private let locateLocal: @Sendable () async -> DiscoveryOutcome
    private let home: URL
    private let apogeeHomes: [URL]
    private let registry: ChildRegistry?

    /// - Parameters:
    ///   - spawner: this Mac's own processes: the device child is always a
    ///     pipe child here, never carried to a server.
    ///   - server: the paired server a binary's handle names; `nil` for a
    ///     binary on this Mac.
    ///   - locateLocal: this Mac's own binary on the build's channel
    ///     (`apogee`, or `apogee-dev` on the dev channel).
    ///   - apogeeHomes: this Mac's Apogee homes, never grantable.
    public init(
        base: any ChatStarting, book: DeviceGrantBook, spawner: any ChildSpawner,
        server: @escaping @Sendable (URL) -> DeviceServer?, locateLocal: @escaping @Sendable () async -> DiscoveryOutcome,
        home: URL, apogeeHomes: [URL], registry: ChildRegistry?
    ) {
        self.base = base
        self.book = book
        self.spawner = spawner
        self.server = server
        self.locateLocal = locateLocal
        self.home = home
        self.apogeeHomes = apogeeHomes
        self.registry = registry
    }

    public func locateBinary() async -> DiscoveryOutcome { await base.locateBinary() }

    public func openChat(binary: URL, launch: ChatLaunch) -> any ChatSession {
        let inner = base.openChat(binary: binary, launch: launch)
        guard let server = server(binary) else { return inner }
        return DeviceSession.start(
            inner: inner, server: server, folder: launch.folder, book: book, spawner: spawner, locateLocal: locateLocal,
            home: home, apogeeHomes: apogeeHomes, registry: registry)
    }
}
