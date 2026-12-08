import Foundation
import Synchronization

/// Where the paired servers and the connection in use are kept between
/// launches: two texts, as `ConnectionsStore` writes them. The Mac app keeps
/// them in its own preferences (`DataPreferences`, which conforms); an app
/// embedding ApogeeKit keeps them where it keeps its settings (GUI 7d). No
/// secret ever passes through it.
public protocol ConnectionsStorage: Sendable {
    /// The paired servers, as JSON; `nil` before the first.
    var pairedServers: String? { get nonmutating set }
    /// The connection in use, as `ActiveConnection.stored` names it; `nil`
    /// is this device.
    var activeConnection: String? { get nonmutating set }
}

/// Storage in memory: a test's, a preview's, or an app that keeps nothing
/// between launches.
public final class MemoryConnectionsStorage: ConnectionsStorage {
    private let values = Mutex<(servers: String?, active: String?)>((nil, nil))

    public init() {}

    public var pairedServers: String? {
        get { values.withLock { $0.servers } }
        set { values.withLock { $0.servers = newValue } }
    }

    public var activeConnection: String? {
        get { values.withLock { $0.active } }
        set { values.withLock { $0.active = newValue } }
    }
}

/// The paired servers and the active connection (GUI 7a), kept in the
/// storage it is handed -- the Mac app's own preferences, under the build's
/// own bundle identifier, so a development build's are its own (GUI M18).
/// No secret is kept here.
public struct ConnectionsStore: Sendable {
    private let preferences: any ConnectionsStorage

    public init(storage: any ConnectionsStorage) {
        self.preferences = storage
    }

    /// The paired servers, in the order paired. A record the app cannot read
    /// is left out, never a crash.
    public var servers: [PairedServer] {
        guard let text = preferences.pairedServers else { return [] }
        let decoder = JSONDecoder()
        decoder.dateDecodingStrategy = .iso8601
        return (try? decoder.decode([PairedServer].self, from: Data(text.utf8))) ?? []
    }

    public func save(_ servers: [PairedServer]) {
        guard !servers.isEmpty else {
            preferences.pairedServers = nil
            return
        }
        let encoder = JSONEncoder()
        encoder.dateEncodingStrategy = .iso8601
        encoder.outputFormatting = [.sortedKeys]
        preferences.pairedServers = (try? encoder.encode(servers)).map { String(decoding: $0, as: UTF8.self) }
    }

    /// The paired server with `id`, if there is one.
    public func server(_ id: String) -> PairedServer? {
        servers.first { $0.id == id }
    }

    /// The connection in use. One naming a server no longer paired reads as
    /// that server still -- the router fails it closed, never runs it here.
    public var active: ActiveConnection {
        get { ActiveConnection(stored: preferences.activeConnection) }
        nonmutating set { preferences.activeConnection = newValue.stored }
    }
}
