import DataPreferences
import Foundation

/// The paired servers and the active connection, kept in the app's own
/// preferences (GUI 7a) -- under the build's own bundle identifier, so a
/// development build's are its own (GUI M18). No secret is kept here.
public struct ConnectionsStore: Sendable {
    private let preferences: Preferences

    public init(preferences: Preferences) {
        self.preferences = preferences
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
