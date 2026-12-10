/// One line the `apogee` child wrote on stdout, read.
///
/// The known events of machine-mode.md as typed cases; a task run's lifecycle
/// kept whole as `task`; everything else `unknown` -- and every event keeps
/// its every field in `fields`, the ones this client reads and the ones it
/// does not. Decoding never fails: a type this client has not heard of, a
/// field it does not know, even a line that is not JSON, all arrive as events
/// (rule 1 of the protocol: tolerate what is new).
public struct ProtocolEvent: Sendable, Equatable {
    public enum Kind: Sendable, Equatable {
        /// Once, first: the protocol, the model, what the session can do.
        case session(SessionInfo)
        /// The model began reasoning; again with `budgetReached` when the
        /// reasoning was ended at its budget.
        case thinking(budgetReached: Bool)
        /// A chunk of reasoning. Droppable.
        case thinkingDelta(String)
        /// What a turn was handed from earlier conversations; since the CLI's
        /// 52a, `recalled` names the chats.
        case memory(chats: Int, decisions: Int)
        /// The excerpts retrieval sent the model this turn (52a), in order:
        /// number them to cite them.
        case sources([Source])
        /// A tool, or another model call, at work -- a line for display.
        case toolStatus(String)
        /// One tool call's state as it moves (the CLI's 56a), beside its
        /// `tool_status` line -- the line is what a transcript draws of it.
        case toolCall(ToolCall)
        /// A line for the user that is neither progress nor an error.
        case notice(String)
        /// The session's todo, whole: drawn in place of the last.
        case todo([TodoItem])
        case answerStart
        /// A chunk of the answer. Concatenated in order.
        case answerDelta(String)
        case answerEnd
        /// The turn's end, carrying the whole answer.
        case result(TurnResult)
        /// The child waits for answers: `ask_user`, or the permission gate.
        case question(Question)
        /// The turn failed, in the CLI's own words.
        case error(message: String)
        /// A task run's lifecycle event (`task_started`, `task_round` ...),
        /// kept whole in `fields`; the type is the line's own.
        case task(type: String)
        /// A type this client does not know -- or a known type it could not
        /// read, a field it needs missing. Kept, never dropped.
        case unknown(type: String)
        /// A line that is not one JSON object with a type. stdout should never
        /// carry one; if it does, it is shown, not swallowed.
        case unreadable(line: String)
    }

    public let kind: Kind
    /// Every field the line carried, as it carried it.
    public let fields: [String: JSONValue]

    public init(kind: Kind, fields: [String: JSONValue]) {
        self.kind = kind
        self.fields = fields
    }

    /// The line's `type`.
    public var type: String { fields["type"]?.stringValue ?? "" }

    /// The turn the event belongs to: the number of the `user` line it answers.
    public var turn: Int? { fields["turn"]?.intValue }

    /// A `memory` event's chats, named (the CLI's 52a); empty from a build
    /// before it, which gives counts alone.
    public var recalled: [RecalledChat] {
        (fields["sessions"]?.arrayValue ?? []).compactMap { entry in
            guard let id = entry["id"]?.stringValue else { return nil }
            return RecalledChat(id: id, name: entry["name"]?.stringValue ?? id, updated: entry["updated"]?.stringValue)
        }
    }
}

/// A past chat a turn recalled: what `--resume` takes, and the name and time
/// the recall index recorded.
public struct RecalledChat: Sendable, Equatable {
    public let id: String
    public let name: String
    public let updated: String?

    public init(id: String, name: String, updated: String?) {
        self.id = id
        self.name = name
        self.updated = updated
    }
}

/// One excerpt a turn's retrieval sent the model: its file, where in it, and
/// its score on its retriever's own scale.
public struct Source: Sendable, Equatable {
    public let file: String
    /// `[first, last]` when the excerpt's chunks record them.
    public let pages: [Int]?
    public let lines: [Int]?
    /// Seconds, for a recording.
    public let times: [Double]?
    public let score: Double?
    /// `lexical`, `vector` or `hybrid` -- scores of different retrievers do not compare.
    public let retriever: String?

    public init(file: String, pages: [Int]?, lines: [Int]?, times: [Double]?, score: Double?, retriever: String?) {
        self.file = file
        self.pages = pages
        self.lines = lines
        self.times = times
        self.score = score
        self.retriever = retriever
    }

    /// Where in the file, as a person reads it: `pages 41–42`, `line 12`, `0:30–1:05`.
    public var place: String? {
        func span(_ range: [String]) -> String? {
            guard let first = range.first else { return nil }
            let last = range.count > 1 ? range[1] : first
            return first == last ? first : "\(first)–\(last)"
        }
        if let pages, let text = span(pages.map(String.init)) { return (pages.count > 1 && pages[0] != pages[1] ? "pages " : "page ") + text }
        if let lines, let text = span(lines.map(String.init)) { return (lines.count > 1 && lines[0] != lines[1] ? "lines " : "line ") + text }
        if let times {
            let clock = times.map { t in String(format: "%d:%02d", Int(t) / 60, Int(t) % 60) }
            return span(clock)
        }
        return nil
    }
}

/// The `session` event's facts.
public struct SessionInfo: Sendable, Equatable {
    public let protocolVersion: Int
    public let model: String
    /// The number the next `user` line will get.
    public let nextTurn: Int
    /// Absent from a binary that predates them.
    public let capabilities: Capabilities?
    /// A chat that writes nothing: `chat --private` (the CLI's 52d).
    public let isPrivate: Bool
    /// The chat the session writes, by the id `chats list` lists it by and
    /// `--resume` takes (`chat_id`, the CLI's M28): a new chat's own, a
    /// resumed chat's. `nil` from a session that writes none (`--private`)
    /// and from a binary before M28, which never says -- a host then guesses.
    /// A new chat is written only once a turn of it is answered.
    public let chatID: String?
    /// The suite the session runs under (`suite`, the CLI's M29): the one
    /// `--suite` named, a resumed chat's own, or `models.default_suite` --
    /// the suite the chat saves. `nil` when the event names none: from a
    /// binary that names its suite (`namesItsSuite`) the session runs under
    /// none; from one before M29 it is not said, never "none".
    public let suite: String?
    /// An `execute` session's: whether its root model may play the
    /// symphonies on its own (`orchestrating`, M29) -- `--orchestrate`, or the
    /// suite's `orchestrate: true`. `nil` when not said: a chat, or a binary
    /// before M29.
    public let orchestrating: Bool?

    public init(
        protocolVersion: Int, model: String, nextTurn: Int, capabilities: Capabilities?, isPrivate: Bool = false,
        chatID: String? = nil, suite: String? = nil, orchestrating: Bool? = nil
    ) {
        self.protocolVersion = protocolVersion
        self.model = model
        self.nextTurn = nextTurn
        self.capabilities = capabilities
        self.isPrivate = isPrivate
        self.chatID = chatID
        self.suite = suite
        self.orchestrating = orchestrating
    }

    /// Whether the session's binary names its suite on this event -- one that
    /// named one, or a vocabulary dated `MachineProtocol.namesSuite` or later
    /// -- so a `session` with no `suite` says it runs under none. From an
    /// older binary (2026-10-24, 2026-10-25 and before) nothing is said.
    public var namesItsSuite: Bool {
        suite != nil || (capabilities?.schema ?? "") >= MachineProtocol.namesSuite
    }
}

/// What a session can do, announced before its first turn.
public struct Capabilities: Sendable, Equatable {
    /// Every event type the build can write.
    public let events: [String]
    /// The line types the session reads.
    public let accepts: [String]
    /// Whether the model can call tools.
    public let tools: Bool
    /// Whether questions reach the driver.
    public let ask: Bool
    /// The vocabulary's version, a date.
    public let schema: String
    /// Whether a connected device may offer the session its own files and
    /// shell (`device_tools`, the CLI's 60b): a served session's, never a
    /// stdio one's, and `false` from a binary that never says.
    public let deviceTools: Bool
    /// Whether a `user` line's `schema` holds its turn (`structured_output`,
    /// the CLI's 59h); `false` from a binary that never says.
    public let structuredOutput: Bool
    /// Whether the driver may offer its own tools (`client_tools`, the CLI's
    /// 60c); `false` from a binary that never says.
    public let clientTools: Bool

    public init(
        events: [String], accepts: [String], tools: Bool, ask: Bool, schema: String, deviceTools: Bool = false,
        structuredOutput: Bool = false, clientTools: Bool = false
    ) {
        self.events = events
        self.accepts = accepts
        self.tools = tools
        self.ask = ask
        self.schema = schema
        self.deviceTools = deviceTools
        self.structuredOutput = structuredOutput
        self.clientTools = clientTools
    }
}

/// A `tool_call` event (the CLI's 56a): one dispatched call's state, keyed on
/// the model's id for it. The id can repeat where a provider's wire gives a
/// call none, so a `pending` under an id seen before is a new call.
public struct ToolCall: Sendable, Equatable {
    public let id: String
    /// The tool.
    public let name: String
    /// `pending` (before its permission gate), `running`, `done` or `failed`
    /// -- or a state a later build adds.
    public let state: String
    /// What the call acts on, as the gate is told -- a path, a command, a
    /// host -- or `nil` when the tool names none.
    public let target: String?

    public init(id: String, name: String, state: String, target: String?) {
        self.id = id
        self.name = name
        self.state = state
        self.target = target
    }
}

public struct TodoItem: Sendable, Equatable {
    public let text: String
    /// `pending`, `active` or `done` -- or a state a later build adds.
    public let state: String

    public init(text: String, state: String) {
        self.text = text
        self.state = state
    }
}

/// A turn's `result`.
public struct TurnResult: Sendable, Equatable {
    /// The whole answer.
    public let text: String
    public let model: String?
    /// `stop`, `cancelled` ... a string that may grow.
    public let finishReason: String?
    /// Absent when the provider reported none: absent is not zero.
    public let usage: Usage?
    /// The verdict on a turn held to a schema (the CLI's 59h); `nil` for an
    /// ordinary turn, which carries none of its fields.
    public let verdict: SchemaVerdict?
    /// What the turn's tools did (the CLI's APG-34), on a turn of a session
    /// offering tools that can change something; `nil` elsewhere and from an
    /// older binary, which never says it -- read as "not said", never as
    /// "nothing ran".
    public let tools: TurnTools?

    public init(text: String, model: String?, finishReason: String?, usage: Usage?, verdict: SchemaVerdict? = nil) {
        self.init(text: text, model: model, finishReason: finishReason, usage: usage, verdict: verdict, tools: nil)
    }

    /// A result that says what its turn's tools did (APG-34).
    public init(
        text: String, model: String?, finishReason: String?, usage: Usage?, verdict: SchemaVerdict?, tools: TurnTools?
    ) {
        self.text = text
        self.model = model
        self.finishReason = finishReason
        self.usage = usage
        self.verdict = verdict
        self.tools = tools
    }

    public var wasCancelled: Bool { finishReason == "cancelled" }
}

/// What one turn's tools did (the CLI's APG-34): the `result`'s `tools` --
/// how many calls ran and failed, the files changed and the commands run, as
/// the harness counted them, never as the answer says.
public struct TurnTools: Sendable, Equatable {
    /// Calls that reached their tool and ran.
    public let ran: Int
    /// Calls that ended failed: an error result, or refused unrun.
    public let failed: Int
    /// The files changed, each once, in the order first changed.
    public let filesChanged: [String]
    /// The commands run, in order.
    public let commands: [String]

    public init(ran: Int, failed: Int, filesChanged: [String], commands: [String]) {
        self.ran = ran
        self.failed = failed
        self.filesChanged = filesChanged
        self.commands = commands
    }

    /// The `tools` object `value` is, or `nil` when it is not one. A field
    /// missing reads as zero or empty, a field unknown is ignored.
    public init?(_ value: JSONValue) {
        guard value.objectValue != nil else { return nil }
        func strings(_ key: String) -> [String] { value[key]?.arrayValue?.compactMap(\.stringValue) ?? [] }
        self.init(
            ran: value["ran"]?.intValue ?? 0, failed: value["failed"]?.intValue ?? 0,
            filesChanged: strings("files_changed"), commands: strings("commands"))
    }

    /// Whether no tool ran at all this turn.
    public var noneRan: Bool { ran == 0 }
}

/// What Apogee found of an answer held to a schema (the CLI's 59h): the
/// `result`'s `json`, `conforms`, `attempts` and `errors`, on a driven turn
/// and on `complete --json-schema`'s document alike.
public struct SchemaVerdict: Sendable, Equatable {
    /// The answer parsed, conforming or not; `nil` when it held no JSON.
    public let json: JSONValue?
    public let conforms: Bool
    /// Model answers taken: 1, or 2 after the one correction.
    public let attempts: Int
    /// The validator's complaints, each a JSON pointer first; empty when it conforms.
    public let errors: [String]

    public init(json: JSONValue?, conforms: Bool, attempts: Int, errors: [String]) {
        self.json = json
        self.conforms = conforms
        self.attempts = attempts
        self.errors = errors
    }

    /// The verdict `fields` carry -- a `result` event's or `complete`'s
    /// document -- or `nil` when they carry no `conforms`.
    public init?(_ fields: JSONValue) {
        guard let conforms = fields["conforms"]?.boolValue else { return nil }
        let json = fields["json"].flatMap { $0 == .null ? nil : $0 }
        self.init(
            json: json, conforms: conforms, attempts: fields["attempts"]?.intValue ?? 1,
            errors: fields["errors"]?.arrayValue?.compactMap(\.stringValue) ?? [])
    }
}

public struct Usage: Sendable, Equatable {
    public let inputTokens: Int?
    public let outputTokens: Int?

    public init(inputTokens: Int?, outputTokens: Int?) {
        self.inputTokens = inputTokens
        self.outputTokens = outputTokens
    }
}

/// A `question` event: one or more questions, each answered by one `answer`
/// line, in order.
public struct Question: Sendable, Equatable {
    /// `permission` for the permission gate; absent for `ask_user`.
    public let kind: String?
    /// The tool asking, for a permission question.
    public let tool: String?
    /// What it would act on: a path, a command, a website.
    public let target: String?
    /// Whether answering yes sends data off the machine.
    public let outbound: Bool
    /// The whole of what would leave, for an outbound tool: show it.
    public let detail: String?
    public let items: [QuestionItem]
    /// The call the gate asks about (`tool_call_id`): on a device child's
    /// question (the CLI's 60b), the `call_id` of the request it answers.
    public let callID: String?

    public init(
        kind: String?, tool: String?, target: String?, outbound: Bool, detail: String?, items: [QuestionItem],
        callID: String? = nil
    ) {
        self.kind = kind
        self.tool = tool
        self.target = target
        self.outbound = outbound
        self.detail = detail
        self.items = items
        self.callID = callID
    }

    public var isPermission: Bool { kind == "permission" }
}

public struct QuestionItem: Sendable, Equatable {
    public let header: String
    public let question: String
    public let multiSelect: Bool
    /// A convenience, not a constraint: free text is always accepted.
    public let options: [QuestionOption]

    public init(header: String, question: String, multiSelect: Bool, options: [QuestionOption]) {
        self.header = header
        self.question = question
        self.multiSelect = multiSelect
        self.options = options
    }
}

public struct QuestionOption: Sendable, Equatable {
    public let label: String
    public let description: String

    public init(label: String, description: String) {
        self.label = label
        self.description = description
    }
}
