import DataPreferences
import Foundation
import Synchronization

/// The folders this Mac offers its paired servers (GUI 7b), one per server
/// and folder, kept in the app's own preferences -- a dev build's in its own
/// domain (GUI M18) -- and shared app-wide, so a Revoke in Settings reaches
/// every session holding that grant at once.
public final class DeviceGrantBook: Sendable {
    private let preferences: Preferences
    private let now: @Sendable () -> Date
    private struct Watcher {
        let token: Int
        let grant: String
        let revoked: @Sendable () -> Void
    }
    private let state = Mutex<(next: Int, watchers: [Watcher])>((1, []))

    public init(preferences: Preferences, now: @escaping @Sendable () -> Date = { Date() }) {
        self.preferences = preferences
        self.now = now
    }

    /// Every grant, in the order made.
    public var grants: [DeviceGrant] { state.withLock { _ in preferences.deviceGrants } }

    /// The grant `server` holds on `folder`, if it holds one.
    public func held(server: String, folder: String) -> DeviceGrant? {
        grants.first { $0.id == DeviceGrant.key(server: server, folder: folder) }
    }

    /// Grants `server` the folder at `folder` -- or answers the grant it holds.
    @discardableResult
    public func add(server: String, folder: String) -> DeviceGrant {
        state.withLock { _ in
            if let held = preferences.deviceGrants.first(where: { $0.id == DeviceGrant.key(server: server, folder: folder) }) {
                return held
            }
            // Whole seconds: the date is kept as ISO 8601, which holds no fraction.
            let grant = DeviceGrant(server: server, folder: folder, granted: Date(timeIntervalSince1970: now().timeIntervalSince1970.rounded(.down)))
            preferences.deviceGrants.append(grant)
            return grant
        }
    }

    /// Revokes the grant `id`, at once: it is forgotten, and every session
    /// watching it is told.
    public func revoke(_ id: String) {
        let told = state.withLock { state -> [Watcher] in
            preferences.deviceGrants.removeAll { $0.id == id }
            let told = state.watchers.filter { $0.grant == id }
            state.watchers.removeAll { $0.grant == id }
            return told
        }
        told.forEach { $0.revoked() }
    }

    /// Tells `revoked` when grant `id` is revoked, once; stop with `unwatch`.
    public func watch(_ id: String, _ revoked: @escaping @Sendable () -> Void) -> Int {
        state.withLock { state in
            defer { state.next += 1 }
            state.watchers.append(Watcher(token: state.next, grant: id, revoked: revoked))
            return state.next
        }
    }

    public func unwatch(_ token: Int) {
        state.withLock { $0.watchers.removeAll { $0.token == token } }
    }
}
