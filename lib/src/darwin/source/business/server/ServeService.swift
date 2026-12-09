import DataProtocol
import Foundation

/// `serve service status --output-format json` (the CLI's 62d): the server as
/// a launchd user agent -- whether it is installed, loaded and running, its
/// label (the binary's channel's, so a development build's is
/// `apogee-dev.serve`), when it starts, and what is wrong with it. Every
/// field kept in `document`.
public struct ServeService: Sendable, Equatable {
    public let label: String
    /// launchd exists here: false off macOS, where every leaf exits 1.
    public let supported: Bool
    public let installed: Bool
    public let enabled: Bool
    public let loaded: Bool
    public let running: Bool
    public let pid: Int?
    /// launchd's word for it (`running`), `nil` when not loaded.
    public let state: String?
    /// Where its output goes: `<root>/logs/serve.log`.
    public let log: String
    /// When it starts, in the CLI's words: at login, not at boot.
    public let starts: String
    /// A stale plist, the binary gone, restarting after a failure, a version differing.
    public let problems: [String]
    /// The document as it came.
    public let document: ReadDocument

    public init(document: ReadDocument) {
        self.document = document
        let value = document.value
        label = value["label"]?.stringValue ?? ""
        supported = value["supported"]?.boolValue ?? false
        installed = value["installed"]?.boolValue ?? false
        enabled = value["enabled"]?.boolValue ?? false
        loaded = value["loaded"]?.boolValue ?? false
        running = value["running"]?.boolValue ?? false
        pid = value["pid"]?.intValue
        state = value["state"]?.stringValue
        log = value["log"]?.stringValue ?? ""
        starts = value["starts"]?.stringValue ?? ""
        problems = (value["problems"]?.arrayValue ?? []).compactMap(\.stringValue)
    }
}
