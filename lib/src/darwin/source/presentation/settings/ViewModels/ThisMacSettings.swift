import DataPreferences
import Foundation
import Observation

/// Settings › This Mac (GUI 7b): the folders this Mac offers its paired
/// servers, each with the server, the folder and the day it was granted,
/// and Revoke, which takes effect at once -- every session holding the grant
/// stops offering it. Listed only while a server is paired or a grant is
/// held: with no server configured, Settings is as it was.
@MainActor
@Observable
public final class ThisMacSettings {
    /// One grant as the pane shows it.
    public struct Row: Equatable, Identifiable, Sendable {
        public let id: String
        public let server: String
        public let folder: String
        public let granted: Date
    }

    public private(set) var rows: [Row] = []
    /// Whether a server was paired when the grants were read last.
    public private(set) var anyPaired = false
    /// The line a Revoke said, the window's.
    public var say: @MainActor (String) -> Void = { _ in }

    private let grants: @MainActor () -> [DeviceGrant]
    private let revokeGrant: @MainActor (String) -> Void
    private let serverName: @MainActor (String) -> String?
    private let paired: @MainActor () -> Bool

    /// - Parameters:
    ///   - grants: every grant held, in the order made.
    ///   - revoke: revokes a grant by its id, at once.
    ///   - serverName: a paired server's name by its id; `nil` once it is
    ///     forgotten.
    ///   - paired: whether any server is paired.
    public init(
        grants: @escaping @MainActor () -> [DeviceGrant], revoke: @escaping @MainActor (String) -> Void,
        serverName: @escaping @MainActor (String) -> String?, paired: @escaping @MainActor () -> Bool
    ) {
        self.grants = grants
        revokeGrant = revoke
        self.serverName = serverName
        self.paired = paired
        reload()
    }

    /// The grants and the pairings, read again: on opening Settings, and
    /// whenever a pairing comes or goes.
    public func reload() {
        anyPaired = paired()
        rows = grants().map { grant in
            Row(
                id: grant.id, server: serverName(grant.server) ?? "a server no longer paired", folder: grant.folder,
                granted: grant.granted)
        }
    }

    /// Whether Settings lists the pane: a server paired, or a grant held.
    public var listed: Bool { anyPaired || !rows.isEmpty }

    /// Revokes `row`'s grant now, and says so.
    public func revoke(_ row: Row) {
        revokeGrant(row.id)
        reload()
        say("This Mac no longer offers \(URL(fileURLWithPath: row.folder).lastPathComponent) to \(row.server).")
    }
}
