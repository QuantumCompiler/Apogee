import Foundation

/// Where one paired server is reached, and what it is held to (GUI 7a): its
/// address and port, the pin its certificate must present, and this device's
/// token -- `nil` only while pairing, before there is one.
///
/// Every connection is TLS held to `pin` alone, as the CLI's 59a states it
/// ("the pin alone is the trust"): no certificate authority, no host-name
/// match. The token travels only as the `Authorization: Bearer` header; it is
/// never put in a URL, and `description` never says it.
public struct ServerEndpoint: Sendable, Equatable, CustomStringConvertible, CustomDebugStringConvertible, CustomReflectable {
    /// A host name or an address, as the person or the QR code gave it.
    public let host: String
    public let port: Int
    /// `sha256//<base64>`.
    public let pin: String
    public let token: String?

    public init(host: String, port: Int, pin: String, token: String?) {
        self.host = host
        self.port = port
        self.pin = pin
        self.token = token
    }

    /// `host:port`, an IPv6 address in brackets -- as a person reads it.
    public var authority: String {
        (host.contains(":") ? "[\(host)]" : host) + ":\(port)"
    }

    /// `https://host:port` plus `path` (which starts with `/`).
    public func url(_ path: String, scheme: String = "https", query: [URLQueryItem] = []) -> URL? {
        var parts = URLComponents()
        parts.scheme = scheme
        parts.host = host
        parts.port = port
        parts.path = path
        parts.queryItems = query.isEmpty ? nil : query
        return parts.url
    }

    /// Says where, never the token.
    public var description: String { "ServerEndpoint(\(authority), pin: \(pin))" }

    public var debugDescription: String { description }

    /// A mirror without the token, so `dump` never says it either.
    public var customMirror: Mirror { Mirror(self, children: ["host": host, "port": port, "pin": pin]) }
}

/// What a server presents before anything is exchanged (the pair sheet's
/// second step, GUI 7a): its certificate's name and its pin, for the person
/// to compare with the server's start line.
public struct ServerIdentity: Sendable, Equatable {
    /// The certificate's subject, as the system summarizes it: the server's
    /// host name for Apogee's own self-signed identity.
    public let name: String
    /// `sha256//<base64>`.
    public let pin: String

    public init(name: String, pin: String) {
        self.name = name
        self.pin = pin
    }
}
