/// The device-tools wire (the CLI's 60b), read from events the decoder keeps
/// whole: a served session's `tool_request` and `tool_cancel`, and the device
/// child's own `tools`, `tool_progress` and `tool_result`. None is a case of
/// `ProtocolEvent.Kind` -- each stays `unknown` under its own type, as an app
/// before them reads it -- and each is read here only by what relays it.

/// A call a served session asks this device to run (`tool_request`): its id,
/// the device it names, the tool's own name and its arguments.
public struct DeviceCall: Sendable, Equatable {
    /// The session's id for the call, `dt-<n>`: what the result answers.
    public let callID: String
    /// The device the relay names: this one's paired name.
    public let device: String?
    /// The tool's own name, as the device declared it -- `read_file`, never
    /// the session's `device__<device>__read_file`.
    public let name: String
    public let arguments: JSONValue
    /// The turn the call belongs to, when the event says it.
    public let turn: Int?

    /// The call a `tool_request` event carries; `nil` for any other event,
    /// or one without its id or tool.
    public init?(_ event: ProtocolEvent) {
        guard event.type == "tool_request", let id = event.fields["call_id"]?.stringValue, !id.isEmpty,
            let name = event.fields["name"]?.stringValue, !name.isEmpty
        else { return nil }
        callID = id
        device = event.fields["device"]?.stringValue
        self.name = name
        arguments = event.fields["arguments"] ?? .object([:])
        turn = event.turn
    }

    /// What the call acts on, as a person reads it: its path, its command, or
    /// its pattern -- the first the arguments hold.
    public var target: String? {
        for key in ["path", "command", "pattern", "query", "ref"] {
            if let value = arguments[key]?.stringValue, !value.isEmpty { return value }
        }
        return nil
    }
}

/// A served session stopping a device call (`tool_cancel`): its turn was
/// cancelled.
public struct DeviceCancel: Sendable, Equatable {
    public let callID: String

    public init?(_ event: ProtocolEvent) {
        guard event.type == "tool_cancel", let id = event.fields["call_id"]?.stringValue, !id.isEmpty else { return nil }
        callID = id
    }
}

/// What the device child offers (`tools`, its first line): the folder it was
/// granted, and each tool's definition (the CLI's 60a), kept whole.
public struct DeviceDeclaration: Sendable, Equatable {
    /// The granted folder, as the child names it.
    public let grant: String?
    /// Each definition, as the child wrote it.
    public let tools: [JSONValue]

    public init?(_ event: ProtocolEvent) {
        guard event.type == "tools", let tools = event.fields["tools"]?.arrayValue else { return nil }
        grant = event.fields["grant"]?.stringValue
        self.tools = tools
    }

    /// The tools' names, in the order declared.
    public var names: [String] { tools.compactMap { $0["name"]?.stringValue } }

    /// A tool's permission class (60a's `read`, `edit`, `write`, `outbound`,
    /// `listed`), or `nil` for a tool not declared.
    public func permission(of name: String) -> String? {
        tools.first { $0["name"]?.stringValue == name }?["permission"]?.stringValue
    }
}

/// A line of a device call's progress, from the device child (`tool_progress`).
public struct DeviceProgress: Sendable, Equatable {
    public let callID: String
    public let text: String

    public init?(_ event: ProtocolEvent) {
        guard event.type == "tool_progress", let id = event.fields["call_id"]?.stringValue,
            let text = event.fields["text"]?.stringValue
        else { return nil }
        callID = id
        self.text = text
    }
}

/// A device call's answer, from the device child (`tool_result`).
public struct DeviceResult: Sendable, Equatable {
    public let callID: String
    public let content: String
    public let isError: Bool

    public init?(_ event: ProtocolEvent) {
        guard event.type == "tool_result", let id = event.fields["call_id"]?.stringValue else { return nil }
        callID = id
        content = event.fields["content"]?.stringValue ?? ""
        isError = event.fields["is_error"]?.boolValue ?? false
    }
}
