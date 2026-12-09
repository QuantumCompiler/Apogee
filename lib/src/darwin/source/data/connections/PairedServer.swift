import Foundation

/// A server this Mac paired with (GUI 7a): what the app shows and connects
/// by. It holds no secret -- the device token and the server's pin live in
/// the Keychain alone, keyed by `id`.
public struct PairedServer: Sendable, Equatable, Codable, Identifiable {
    /// The app's own name for the pairing, a UUID: the Keychain item's
    /// account and the connection handle's host.
    public let id: String
    /// What the person sees: the server's certificate's name, `studio.local`.
    public var name: String
    /// The address the app connects to: the one the person typed, or the QR
    /// code's first that answered.
    public var host: String
    /// Every address the server offered, the QR code's.
    public var addresses: [String]
    public var port: Int
    /// The channel the server reported at pairing: `release` or `dev`.
    public var channel: String
    /// This Mac's name in the server's registry, as `POST /v1/pair` answered
    /// it: what `apogee devices revoke` takes on the server.
    public var device: String
    public var pairedAt: Date

    public init(
        id: String, name: String, host: String, addresses: [String], port: Int, channel: String, device: String,
        pairedAt: Date
    ) {
        self.id = id
        self.name = name
        self.host = host
        self.addresses = addresses
        self.port = port
        self.channel = channel
        self.device = device
        self.pairedAt = pairedAt
    }

    /// `host:port`, an IPv6 address in brackets.
    public var authority: String { (host.contains(":") ? "[\(host)]" : host) + ":\(port)" }
}

/// Which connection the app uses: the CLI on this Mac over its pipes, or one
/// paired server.
public enum ActiveConnection: Sendable, Equatable, Hashable {
    case thisMac
    case server(id: String)

    /// As `Preferences.activeConnection` keeps it: `nil` for This Mac.
    public var stored: String? {
        switch self {
        case .thisMac: nil
        case .server(let id): "server:" + id
        }
    }

    public init(stored: String?) {
        if let stored, stored.hasPrefix("server:"), stored.count > 7 {
            self = .server(id: String(stored.dropFirst(7)))
        } else {
            self = .thisMac
        }
    }

    /// The paired server's id, or `nil` for This Mac.
    public var serverID: String? {
        if case .server(let id) = self { id } else { nil }
    }
}
