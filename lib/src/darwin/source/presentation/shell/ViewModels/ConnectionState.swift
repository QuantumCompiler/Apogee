import Foundation

/// Which connection the window works over (GUI 7a), as the toolbar's
/// indicator and its menu say it: This Mac, a paired server, or a server in
/// use that cannot be reached. Set by the composition; the shell never
/// reaches a server itself.
public struct ConnectionState: Equatable, Sendable {
    public enum Kind: Equatable, Sendable {
        case thisMac
        case server
        /// The server in use did not answer: the app never falls back to
        /// this Mac.
        case unreachable
    }

    /// One entry of the indicator's menu: This Mac (`serverID` nil) or a
    /// paired server.
    public struct Choice: Equatable, Identifiable, Sendable {
        public let serverID: String?
        public let name: String
        public let inUse: Bool
        public var id: String { serverID ?? "this-mac" }

        public init(serverID: String?, name: String, inUse: Bool) {
            self.serverID = serverID
            self.name = name
            self.inUse = inUse
        }
    }

    /// The connection's name: "This Mac" or the server's.
    public let name: String
    public let kind: Kind
    /// This Mac, then each paired server.
    public let choices: [Choice]
    /// Whether the window's connection is fixed: a server's own window
    /// (New Window) never switches.
    public let fixed: Bool

    public init(name: String, kind: Kind, choices: [Choice], fixed: Bool = false) {
        self.name = name
        self.kind = kind
        self.choices = choices
        self.fixed = fixed
    }

    /// The scene a server's own window opens in, by its server's id.
    public static let serverWindow = "server"

    /// The indicator's words.
    public var label: String { kind == .unreachable ? "\(name) — unreachable" : name }

    /// The indicator's symbol.
    public var symbol: String {
        switch kind {
        case .thisMac: "laptopcomputer"
        case .server: "server.rack"
        case .unreachable: "exclamationmark.triangle"
        }
    }

    /// The paired servers, for New Window.
    public var servers: [Choice] { choices.filter { $0.serverID != nil } }

    /// Whether the window works over a server, reached or not.
    public var onServer: Bool { kind != .thisMac }

    /// The places whose work is this Mac's own files -- Video (with
    /// Compose) and Voice: while a server is in use they say so, until 7c
    /// carries them.
    public static let thisMacOnly: Set<Destination> = [.video, .voice]

    /// What `destination` shows in place of its screen while a server is in
    /// use, or `nil` when it shows its screen.
    public func localOnly(_ destination: Destination) -> String? {
        guard onServer, Self.thisMacOnly.contains(destination) else { return nil }
        let place = destination == .video ? "Video and Compose work" : "\(destination.title) works"
        return "\(place) with files on this Mac. While \(name) is in use, use it from This Mac (the indicator, or Settings › Connections)."
    }
}
