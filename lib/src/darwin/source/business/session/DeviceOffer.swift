import DataProtocol
import Foundation

/// A served session's ask for a folder of this Mac (GUI 7b): when a session
/// on a paired server opens in a folder this Mac has not granted that server,
/// the person is asked once -- Allow, or Not now -- in the session window.
/// The server never asks for one.
public struct GrantRequest: Sendable, Equatable, Identifiable {
    /// The paired server's id and its name, as the person knows it.
    public let serverID: String
    public let serverName: String
    /// The folder the session opened in.
    public let folder: URL
    /// Why the folder can never be granted -- the file system's root, the
    /// home folder, a folder holding or inside an Apogee home -- in one line;
    /// `nil` when it can be.
    public let refusal: String?

    public init(serverID: String, serverName: String, folder: URL, refusal: String?) {
        self.serverID = serverID
        self.serverName = serverName
        self.folder = folder
        self.refusal = refusal
    }

    public var id: String { serverID + "\t" + folder.path }

    /// The sheet's question: "Let studio.local work in project on this Mac?"
    public var question: String { "Let \(serverName) work in \(folder.lastPathComponent) on this Mac?" }
}

/// A session that may offer this Mac's files to its server (GUI 7b): it says
/// when it needs the person's grant, and takes their answer.
public protocol GrantAsking: ChatSession {
    /// Each ask, as the session reaches it: at most one per session.
    var grantRequests: AsyncStream<GrantRequest> { get }
    /// The person's answer to the standing ask: Allow records the grant and
    /// offers the folder; Not now offers nothing. Returns why a grant was
    /// refused, or `nil`.
    func decideGrant(allow: Bool) async -> String?
}

/// The fields the device relay adds to the events it hands on (GUI 7b), so
/// the window can mark what happens on this Mac. They are the app's own,
/// never the CLI's.
public enum DeviceMarks {
    /// On a `question`: the card is this Mac's -- raised by its own device
    /// child, or by the relay for a read -- and answered here.
    public static let onThisMac = "on_this_mac"
    /// On a `notice`: every card of this Mac's still standing is closed
    /// unanswered (a revoked grant, a device child that ended).
    public static let closesCards = "closes_device_cards"

    /// Whether `event` carries `mark` as `true`.
    public static func marked(_ event: ProtocolEvent, _ mark: String) -> Bool {
        event.fields[mark]?.boolValue == true
    }
}
