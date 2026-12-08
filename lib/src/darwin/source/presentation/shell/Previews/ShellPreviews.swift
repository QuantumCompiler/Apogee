#if DEBUG
import DataPreferences

/// The shell's view-model for its previews (ADR 0004): preferences held in
/// memory, never the person's own defaults.
@MainActor
enum ShellPreview {
    static func shell(at destination: Destination = .sessions, connection: ConnectionState? = nil) -> ShellViewModel {
        let shell = ShellViewModel(preferences: Preferences(store: MemoryStore()))
        shell.go(destination)
        shell.connection = connection
        return shell
    }

    static let choices = [
        ConnectionState.Choice(serverID: nil, name: "This Mac", inUse: false),
        ConnectionState.Choice(serverID: "studio", name: "studio.local", inUse: true),
    ]

    /// A paired server in use.
    static let onServer = ConnectionState(name: "studio.local", kind: .server, choices: choices)

    /// A paired server in use that did not answer.
    static let unreachable = ConnectionState(name: "studio.local", kind: .unreachable, choices: choices)

    /// The honest stand-in a place shows before its screen is built, in the
    /// words such a placeholder used (1b).
    static let placeholder = Placeholder(
        about: "Every model on this Mac and in the cloud: what each holds, and the roles it plays.",
        command: "apogee models list")
}
#endif
