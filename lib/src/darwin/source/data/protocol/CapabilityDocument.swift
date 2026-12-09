/// What an install lets its caller use (the CLI's 59g): `apogee
/// __capabilities` locally, `GET /v1/harness/capabilities` over a paired
/// connection -- one document from one core (machine-mode.md -> What may I
/// use: the capability document).
///
/// Read tolerantly: every list may be absent (read as empty), an entry
/// missing a field it needs is left out, and every field the document adds
/// later is kept in `value`. What a scope does not name is absent, never
/// denied, so an empty list means "nothing you may use", not an error.
public struct CapabilityDocument: Sendable, Equatable {
    public struct Caller: Sendable, Equatable {
        /// `local`, `device` or `app` -- a string that may grow.
        public let kind: String
        /// The paired device's or app's name; `nil` for a local caller.
        public let name: String?
    }

    public struct Backend: Sendable, Equatable {
        public let name: String
        /// `mock`, `llamacpp`, `anthropic` ...
        public let type: String
        /// `local`, `api` or `subscription` -- a string that may grow.
        public let kind: String
        /// The model an entry names; `nil` for local weights.
        public let model: String?
        public let isDefault: Bool
        public let generates: Bool
        public let embeds: Bool
        public let sees: Bool
        /// Whether the OpenAI door serves it.
        public let openai: Bool
    }

    public struct Collection: Sendable, Equatable {
        public let name: String
        public let chunks: Int
        public let sources: Int
        public let graph: Bool
    }

    public struct Graph: Sendable, Equatable {
        public let name: String
        public let collections: [String]
    }

    public struct Tool: Sendable, Equatable {
        public let name: String
        public let description: String
        public let inputSchema: JSONValue
        public let readOnly: Bool
    }

    public struct Recipe: Sendable, Equatable {
        public let name: String
        public let description: String
        public let input: String
        public let tools: Bool
    }

    public struct Agent: Sendable, Equatable {
        public let name: String
        public let description: String
        public let outputSchema: Bool
    }

    public struct Command: Sendable, Equatable {
        public let family: String
        public let leaves: [String]
    }

    public struct Problem: Sendable, Equatable {
        public let kind: String
        public let message: String
        public let name: String?
    }

    /// The document whole, as it arrived.
    public let value: JSONValue
    public let protocolVersion: Int?
    /// The machine-schema date of the binary that answered.
    public let schema: String?
    /// The binary's version.
    public let version: String?
    public let caller: Caller
    public let backends: [Backend]
    public let collections: [Collection]
    public let graphs: [Graph]
    public let tools: [Tool]
    /// The enabled MCP servers, by name.
    public let mcpServers: [String]
    public let recipes: [Recipe]
    public let agents: [Agent]
    public let commands: [Command]
    public let problems: [Problem]

    /// The document `text` holds; `nil` when it is not one JSON object.
    public init?(text: String) {
        guard let value = JSONValue.parse(text) else { return nil }
        self.init(value: value)
    }

    /// The document `value` is; `nil` when it is not a JSON object.
    public init?(value: JSONValue) {
        guard value.objectValue != nil else { return nil }
        self.value = value
        func list<T>(_ key: String, _ entry: (JSONValue) -> T?) -> [T] {
            (value[key]?.arrayValue ?? []).compactMap(entry)
        }
        protocolVersion = value["protocol_version"]?.intValue
        schema = value["schema"]?.stringValue
        version = value["version"]?.stringValue
        caller = Caller(
            kind: value["caller"]?["kind"]?.stringValue ?? "local", name: value["caller"]?["name"]?.stringValue)
        backends = list("backends") { entry in
            guard let name = entry["name"]?.stringValue else { return nil }
            return Backend(
                name: name, type: entry["type"]?.stringValue ?? "", kind: entry["kind"]?.stringValue ?? "",
                model: entry["model"]?.stringValue, isDefault: entry["default"]?.boolValue ?? false,
                generates: entry["generates"]?.boolValue ?? true, embeds: entry["embeds"]?.boolValue ?? false,
                sees: entry["sees"]?.boolValue ?? false, openai: entry["openai"]?.boolValue ?? false)
        }
        collections = list("collections") { entry in
            entry["name"]?.stringValue.map {
                Collection(
                    name: $0, chunks: entry["chunks"]?.intValue ?? 0, sources: entry["sources"]?.intValue ?? 0,
                    graph: entry["graph"]?.boolValue ?? false)
            }
        }
        graphs = list("graphs") { entry in
            entry["name"]?.stringValue.map {
                Graph(name: $0, collections: entry["collections"]?.arrayValue?.compactMap(\.stringValue) ?? [])
            }
        }
        tools = list("tools") { entry in
            entry["name"]?.stringValue.map {
                Tool(
                    name: $0, description: entry["description"]?.stringValue ?? "",
                    inputSchema: entry["input_schema"] ?? .object([:]), readOnly: entry["read_only"]?.boolValue ?? false)
            }
        }
        mcpServers = list("mcp_servers") { $0["name"]?.stringValue }
        recipes = list("recipes") { entry in
            entry["name"]?.stringValue.map {
                Recipe(
                    name: $0, description: entry["description"]?.stringValue ?? "",
                    input: entry["input"]?.stringValue ?? "", tools: entry["tools"]?.boolValue ?? false)
            }
        }
        agents = list("agents") { entry in
            entry["name"]?.stringValue.map {
                Agent(
                    name: $0, description: entry["description"]?.stringValue ?? "",
                    outputSchema: entry["output_schema"]?.boolValue ?? false)
            }
        }
        commands = list("commands") { entry in
            entry["family"]?.stringValue.map {
                Command(family: $0, leaves: entry["leaves"]?.arrayValue?.compactMap(\.stringValue) ?? [])
            }
        }
        problems = list("problems") { entry in
            guard let kind = entry["kind"]?.stringValue else { return nil }
            return Problem(kind: kind, message: entry["message"]?.stringValue ?? "", name: entry["name"]?.stringValue)
        }
    }

    /// The default backend, where a request naming none lands.
    public var defaultBackend: Backend? { backends.first(where: \.isDefault) }

    /// Every key this type reads, by list (`""` for the document's own):
    /// held to the binary's `$defs/capability_document` by a test over the
    /// recorded schema, so a field the schema names that this type ignores
    /// fails it.
    public static let readKeys: [String: Set<String>] = [
        "": [
            "object", "protocol_version", "schema", "version", "caller", "backends", "collections", "graphs", "tools",
            "mcp_servers", "recipes", "agents", "commands", "problems",
        ],
        "caller": ["kind", "name"],
        "backends": ["name", "type", "kind", "model", "default", "generates", "embeds", "sees", "openai"],
        "collections": ["name", "chunks", "sources", "graph"],
        "graphs": ["name", "collections"],
        "tools": ["name", "description", "input_schema", "read_only"],
        "mcp_servers": ["name"],
        "recipes": ["name", "description", "input", "tools"],
        "agents": ["name", "description", "output_schema"],
        "commands": ["family", "leaves"],
        "problems": ["kind", "message", "name"],
    ]
}
