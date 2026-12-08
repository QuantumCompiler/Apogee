import Foundation

/// Where a place's reads, commands and jobs run (GUI 7c): on this Mac, or on
/// the person's own server. A place is handed a binary as it always was; 7a
/// made that binary the connection -- a file URL is this Mac's `apogee`, a
/// server's handle (`apogee-server://<id>`) the paired server -- so a place
/// asks this, never the transport, and decides in its view-model what it
/// offers there (the iPad and iPhone apps reuse it unchanged).
public enum Reach: Equatable, Sendable {
    /// This Mac's own binary, over its pipes: every place as it always was.
    case thisMac
    /// The person's server, over 7a's connection: the server's data, and the
    /// acts it cannot do said in words (`NotOnServer`).
    case server

    /// Where `binary` runs: a file URL, or none yet, is this Mac.
    public init(binary: URL?) {
        self = binary.map { $0.isFileURL } == false ? .server : .thisMac
    }

    /// Whether the place works against a server.
    public var onServer: Bool { self == .server }
}

/// An act a place does not offer on a server, said in words, never by
/// failing (GUI 7c): its reason, and the server's version where an older
/// server lacking a read is the reason.
public struct NotOnServer: Equatable, Sendable {
    /// The reason, continuing a sentence: one of the constants below.
    public let reason: String
    /// The server's `apogee` version, where what it speaks is the reason.
    public let version: String?

    public init(reason: String, version: String? = nil) {
        self.reason = reason
        self.version = version
    }

    /// The line a place draws: the reason as a sentence, and the version
    /// the server runs where it is given.
    public var text: String {
        let sentence = reason.prefix(1).uppercased() + reason.dropFirst()
        return sentence + (version.map { " (it runs apogee \($0))" } ?? "") + "."
    }

    /// Show in Finder on a server's record or file.
    public static let showInFinder = "show in Finder is this Mac's: the file is on the server, not here"
    /// Adding a key while a server is in use: the admin plane takes a key
    /// from loopback peers only (`PUT /v1/admin/auth`), and the command door
    /// refuses `auth add` from a device.
    public static let addKey = "a key is added at the server itself -- run apogee auth add at its own prompt"
    /// Library's editor: no verb hands a definition's text back or takes
    /// it in, and a server's file is never opened on this Mac's disk.
    public static let editDefinition =
        "editing a definition's file is this Mac's: the server has no verb that hands its text over yet -- list, create, delete, show and play still run there"
    /// Video's and Voice's libraries: the CLI has no read of its media records.
    public static let mediaList =
        "this server doesn't list its media yet -- what you generate runs there, and its files stay on the server"
    /// A media folder added on this Mac.
    public static let addedFolder = "an added folder is this Mac's, and its files are not on the server"
    /// A task in a folder on this Mac: a task outlives the connection, and
    /// this Mac's files are reached only while a session holds 7b's grant.
    public static let taskFolderOnMac =
        "a task on the server runs in a folder on the server -- for a folder on this Mac, open a server session in it (it asks to work there), or run the task on This Mac"
    /// Playing a server's output here: the connection carries no file.
    public static let playback = "playback needs the file here, and the connection carries no files yet"
    /// Settings' binary override: the local connection's alone.
    public static let binaryOverride = "the binary is This Mac's setting: a server runs its own apogee"
    /// Settings' Xcode pane: Xcode's agents spawn this Mac's apogee.
    public static let xcode =
        "Xcode's agents run this Mac's apogee, so its pane sets up This Mac -- switch to This Mac to see it"
}
