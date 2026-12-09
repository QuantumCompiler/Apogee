import DataConnections
import Foundation

/// The app keeps its paired servers and the connection in use in its own
/// preferences (GUI 7a), under the build's own bundle identifier, so a
/// development build's are its own (GUI M18). ApogeeKit's `ConnectionsStore`
/// is handed them as its storage (GUI 7d): the package holds the records,
/// the app where they live.
extension Preferences: ConnectionsStorage {}

extension ConnectionsStore {
    /// The store over the app's own preferences.
    public init(preferences: Preferences) {
        self.init(storage: preferences)
    }
}
