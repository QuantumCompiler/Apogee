import BusinessReads
import DataProtocol
import Foundation

/// One of the config's `serve` keys (the CLI's 62c), as the window's How
/// clients connect form edits it: its name after `serve.`, and the kind of
/// value `config set` takes for it.
public enum ServeKey: String, Sendable, CaseIterable {
    case bind
    case port
    case allowRemote = "allow_remote"
    case tls
    case devicesOnly = "devices_only"
    case openaiDoor = "openai_door"
    case tools
    case sessionTTL = "session_ttl"

    /// What `config set` takes.
    public enum Kind: Sendable, Equatable {
        /// A host to listen on.
        case host
        /// A whole number from `range`.
        case number(ClosedRange<Int>)
        /// `true` or `false`.
        case flag
        /// One of these words.
        case choice([String])
    }

    public var kind: Kind {
        switch self {
        case .bind: .host
        case .port: .number(0...65535)
        case .allowRemote, .devicesOnly, .openaiDoor, .tools: .flag
        case .tls: .choice(["auto", "on", "off"])
        case .sessionTTL: .number(0...525_600)
        }
    }

    /// The key as `config set` names it: `serve.port`.
    public var path: String { "serve." + rawValue }
}

/// `config get serve --output-format json` (the CLI's 62c): how clients
/// connect to `serve`, as a bare `serve` would start -- each key's value,
/// JSON-typed, and whether it is the built-in default or the file's.
public struct ServeSettings: Sendable, Equatable {
    /// The section's values by key name (`port`), as JSON.
    public let values: [String: JSONValue]
    /// For each key, `config` (the file's) or `default`.
    public let sources: [String: String]
    /// Each value the loader could not take, in the CLI's words.
    public let problems: [String]
    /// The document as it came.
    public let document: ReadDocument

    public init(document: ReadDocument) {
        self.document = document
        values = document.value["value"]?.objectValue ?? [:]
        sources = (document.value["source"]?.objectValue ?? [:]).compactMapValues(\.stringValue)
        problems = document.problems.compactMap { problem in
            problem["message"]?.stringValue.map { message in
                problem["key"]?.stringValue.map { "\($0): \(message)" } ?? message
            }
        }
    }

    /// `key`'s value as `config set` would take it back: a word, a number, `true` or `false`.
    public func value(_ key: ServeKey) -> String {
        switch values[key.rawValue] {
        case .string(let text): text
        case .bool(let flag): flag ? "true" : "false"
        case let value?: value.intValue.map(String.init) ?? value.serialized
        case nil: ""
        }
    }

    /// Whether the file sets `key`, rather than the built-in default.
    public func isSet(_ key: ServeKey) -> Bool {
        sources[key.rawValue] == "config"
    }

    /// Whether the file holds a `serve` section of its own: any key it sets.
    public var hasSection: Bool {
        sources.values.contains("config")
    }
}
