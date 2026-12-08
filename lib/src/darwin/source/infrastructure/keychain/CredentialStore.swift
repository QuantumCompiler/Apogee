import Foundation
import Synchronization

/// What this device keeps for one paired server (GUI 7a): its own token from
/// the server's pairing exchange (the CLI's 59a), and the server's pin --
/// the SHA-256 of its certificate's public key, `sha256//<base64>` -- that
/// every connection to it is held to.
///
/// The token is the one secret the app holds. It lives in the Keychain alone
/// -- never `UserDefaults`, a log, a fixture, the protocol stream, a URL or
/// the screen -- and its `description` never says it.
public struct ServerCredential: Sendable, Equatable, Codable, CustomStringConvertible, CustomDebugStringConvertible,
    CustomReflectable
{
    /// `apd_` and 64 hex characters: sent only as `Authorization: Bearer`.
    public let token: String
    /// `sha256//<base64>`.
    public let pin: String

    public init(token: String, pin: String) {
        self.token = token
        self.pin = pin
    }

    /// Says the pin, never the token.
    public var description: String { "ServerCredential(token: <kept>, pin: \(pin))" }

    public var debugDescription: String { description }

    /// A mirror without the token, so `dump` never says it either.
    public var customMirror: Mirror { Mirror(self, children: ["pin": pin]) }
}

/// Why the store could not do what it was asked.
public struct CredentialStoreError: Error, Equatable, CustomStringConvertible {
    /// The Security framework's status, or 0 for one of the store's own.
    public let status: Int32
    public let message: String

    public init(status: Int32, message: String) {
        self.status = status
        self.message = message
    }

    public var description: String { message }
}

/// Where each server's credential is kept, by the server's id: the system
/// Keychain in the app (`KeychainStore`), memory in a test or a preview.
public protocol CredentialStore: Sendable {
    func save(_ credential: ServerCredential, for server: String) throws
    /// `nil` when none is kept for `server`.
    func credential(for server: String) throws -> ServerCredential?
    /// Deleting what is not there is no error.
    func delete(for server: String) throws
}

/// A credential store in memory: a test's, a preview's.
public final class MemoryCredentialStore: CredentialStore {
    private let kept = Mutex<[String: ServerCredential]>([:])

    public init(_ credentials: [String: ServerCredential] = [:]) {
        kept.withLock { $0 = credentials }
    }

    public func save(_ credential: ServerCredential, for server: String) throws {
        kept.withLock { $0[server] = credential }
    }

    public func credential(for server: String) throws -> ServerCredential? {
        kept.withLock { $0[server] }
    }

    public func delete(for server: String) throws {
        kept.withLock { $0[server] = nil }
    }

    /// The servers it holds a credential for.
    public var servers: [String] { kept.withLock { $0.keys.sorted() } }
}
