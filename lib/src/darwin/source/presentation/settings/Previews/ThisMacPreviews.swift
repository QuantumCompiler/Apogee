#if DEBUG
import DataPreferences
import Foundation

/// The This Mac pane's view-model for its previews (ADR 0004): grants held
/// in memory, a server named studio.local -- nothing of the person's own
/// preferences, and no device child.
@MainActor
enum ThisMacPreview {
    static let granted = Date(timeIntervalSince1970: 1_765_152_000)

    static let grants = [
        DeviceGrant(server: "studio", folder: "/Users/me/project", granted: granted),
        DeviceGrant(server: "studio", folder: "/Users/me/notes", granted: granted.addingTimeInterval(86_400)),
    ]

    /// The grants a preview holds, revoked in memory.
    final class Held {
        var grants: [DeviceGrant]
        init(_ grants: [DeviceGrant]) { self.grants = grants }
    }

    static func settings(grants: [DeviceGrant] = grants) -> ThisMacSettings {
        let held = Held(grants)
        return ThisMacSettings(
            grants: { held.grants }, revoke: { id in held.grants.removeAll { $0.id == id } },
            serverName: { $0 == "studio" ? "studio.local" : nil }, paired: { true })
    }
}
#endif
