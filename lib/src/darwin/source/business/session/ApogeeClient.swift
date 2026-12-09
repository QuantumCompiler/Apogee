import BusinessJobs
import DataDiscovery
import DataProtocol
import Foundation
import InfrastructureProcess

/// Who is driving: written in the `hello` line, recorded in the CLI's log.
/// Every client names itself -- the Mac app as `Apogee`, an app embedding
/// ApogeeKit as itself -- so there is no default name (GUI 7d): an app that
/// forgot would otherwise be logged as Apogee.
public struct ClientIdentity: Sendable, Equatable {
    public let name: String
    public let version: String

    public init(name: String, version: String) {
        self.name = name
        self.version = version
    }
}

/// The client core's front door: find the binary, start a session on it.
public struct ApogeeClient: Sendable {
    public let identity: ClientIdentity
    /// The CLI's install channel this client drives (GUI M18): the build's,
    /// handed down by the composition root. A client named none is the
    /// release channel's.
    public let channel: InstallChannel
    private let spawner: any ChildSpawner
    /// The binary the person pointed their app at, read at each locate so a
    /// change applies to the next one (GUI 7d: handed in, where the Mac app
    /// once handed its whole preferences); `nil` is none.
    private let binaryOverride: @Sendable () -> URL?
    private let home: URL
    /// Where each session's child is listed while it runs; none for a client
    /// no monitor reads.
    private let children: ChildRegistry?
    /// Where the binary is looked for (GUI 7a): handed this Mac's own
    /// search, it answers with it, or with the paired server in use -- never
    /// this Mac's binary in the server's place. `nil` is this Mac's alone.
    private let locate: (@Sendable (_ local: @Sendable () async -> DiscoveryOutcome) async -> DiscoveryOutcome)?

    /// A client over `spawner`, its sessions listed nowhere.
    public init(identity: ClientIdentity, spawner: any ChildSpawner, binaryOverride: @escaping @Sendable () -> URL?, home: URL) {
        self.init(identity: identity, spawner: spawner, binaryOverride: binaryOverride, home: home, children: nil)
    }

    /// A client over `spawner`, its sessions listed in `children` while they run.
    public init(
        identity: ClientIdentity, spawner: any ChildSpawner, binaryOverride: @escaping @Sendable () -> URL?, home: URL,
        children: ChildRegistry?
    ) {
        self.init(
            identity: identity, spawner: spawner, binaryOverride: binaryOverride, home: home, children: children,
            channel: .release)
    }

    /// A client over `spawner` on `channel`, its sessions listed in
    /// `children` while they run.
    public init(
        identity: ClientIdentity, spawner: any ChildSpawner, binaryOverride: @escaping @Sendable () -> URL?, home: URL,
        children: ChildRegistry?, channel: InstallChannel
    ) {
        self.init(
            identity: identity, spawner: spawner, binaryOverride: binaryOverride, home: home, children: children,
            channel: channel, locate: nil)
    }

    /// A client over `spawner` on `channel` whose binary is found by
    /// `locate` (GUI 7a): the app's, over its connection -- This Mac's own
    /// search, or the server in use.
    public init(
        identity: ClientIdentity, spawner: any ChildSpawner, binaryOverride: @escaping @Sendable () -> URL?, home: URL,
        children: ChildRegistry?, channel: InstallChannel,
        locate: (@Sendable (_ local: @Sendable () async -> DiscoveryOutcome) async -> DiscoveryOutcome)?
    ) {
        self.identity = identity
        self.spawner = spawner
        self.binaryOverride = binaryOverride
        self.home = home
        self.children = children
        self.channel = channel
        self.locate = locate
    }

    /// The binary to drive: the person's override first, then the client's
    /// channel's places -- or the typed condition that none answered, with
    /// that channel's install line.
    public func locateBinary() async -> DiscoveryOutcome {
        let local: @Sendable () async -> DiscoveryOutcome = { [spawner, home, binaryOverride, channel] in
            await BinaryDiscovery(spawner: spawner, home: home).locate(
                override: binaryOverride(), channel: channel)
        }
        guard let locate else { return await local() }
        return await locate(local)
    }

    /// A chat session on `binary`, working in `folder` -- the user's home
    /// directory unless one is given: a `.app` starts in `/`, which is no
    /// place for a chat's tools to work.
    public func startChat(
        binary: URL, launch: ChatLaunch = ChatLaunch(), folder: URL? = nil, environment: [String: String] = [:]
    ) -> MachineSession {
        var command = launch.command(binary: binary)
        command.workingDirectory = folder ?? launch.folder ?? home
        command.environment = environment
        return MachineSession.start(
            spawner: spawner, command: command,
            hello: .hello(
                clientName: identity.name, clientVersion: identity.version, wants: launch.tools ? ["tools"] : []),
            registry: children)
    }
}
