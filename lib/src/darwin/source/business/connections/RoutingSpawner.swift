import Foundation
import InfrastructureProcess

/// The handle a place is given for a paired server, where it would be given
/// a binary's file URL (GUI 7a): `apogee-server://<id>`. Every place builds
/// its commands on it exactly as on a file URL, and the router sends each to
/// that server -- nothing above the seam can tell which transport carries it.
public enum ConnectionHandle {
    public static let scheme = "apogee-server"

    /// The handle for the paired server `id`.
    public static func url(for id: String) -> URL {
        URL(string: "\(scheme)://\(id)")!
    }

    /// The server a handle names, or `nil` for anything else -- a file URL.
    public static func serverID(of url: URL) -> String? {
        guard url.scheme == scheme, let host = url.host(), !host.isEmpty else { return nil }
        return host
    }
}

/// Every child the app starts, sent where its executable says (GUI 7a): a
/// file URL to the local spawner, the child processes it always was; a
/// server's handle to that server's spawner. A handle naming no paired
/// server -- or one whose credential is gone -- fails closed as `couldNotStart`
/// and never runs a local binary instead.
///
/// No transport is built while nothing is paired: `remote` is asked only for
/// a handle, and a file URL never reaches it.
public struct RoutingSpawner: ChildSpawner {
    private let local: any ChildSpawner
    private let remote: @Sendable (String) -> (any ChildSpawner)?

    public init(local: any ChildSpawner, remote: @escaping @Sendable (String) -> (any ChildSpawner)?) {
        self.local = local
        self.remote = remote
    }

    public func spawn(_ command: ChildCommand) throws -> any RunningChild {
        if command.executable.isFileURL {
            return try local.spawn(command)
        }
        guard let id = ConnectionHandle.serverID(of: command.executable) else {
            throw ChildError.couldNotStart(
                executable: command.executable.absoluteString, reason: "it is neither a file on this Mac nor a paired server")
        }
        guard let spawner = remote(id) else {
            throw ChildError.couldNotStart(
                executable: command.executable.absoluteString,
                reason: "no paired server is known by it -- pair it again in Settings › Connections")
        }
        return try spawner.spawn(command)
    }
}
