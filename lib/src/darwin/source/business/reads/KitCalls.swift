import DataProtocol
import Foundation

/// The typed calls an embedder makes as reads (GUI 7d): what the binary
/// speaks, what the install lets it use (the CLI's 59g), and a one-shot
/// answer held to a schema (59h). Each needing a later machine schema than
/// the binary announces fails as `KitUnavailable`, naming the date, before
/// the call runs.
extension CommandRunning {
    /// `apogee __machine-schema`, read: `nil` when the binary printed none
    /// (one from before the CLI's 28h).
    public func machineSchema(binary: URL) async -> MachineSchema? {
        guard case .done(let text) = await command(binary: binary, ["__machine-schema"]) else { return nil }
        return MachineSchema(text: text)
    }

    /// What this install lets its caller use: `apogee __capabilities` (a
    /// local caller sees everything the config has).
    public func capabilities(binary: URL) async throws -> CapabilityDocument {
        try MachineSchema.require(.capabilities, of: await machineSchema(binary: binary))
        // The verb prints its document and takes no --output-format, so it
        // runs as a command.
        let outcome = await command(binary: binary, ["__capabilities"])
        guard case .done(let text) = outcome else { throw KitCallError.failed(outcome.failure ?? "") }
        guard let document = CapabilityDocument(text: text) else {
            throw KitCallError.undecodable(String(text.prefix(4096)))
        }
        return document
    }

    /// One answer held to `schema` (a JSON Schema, draft-07), decoded as
    /// `type`: `apogee complete --json-schema … --output-format json`, on
    /// `backend` (the config's default when `nil`) with `instructions` as the
    /// turn's system prompt. Apogee checks the answer and corrects it once; an
    /// answer that never conforms throws `.nonConforming` with the
    /// validator's errors and the raw text -- never a guess.
    public func complete<T: Decodable>(
        _ prompt: String, instructions: String? = nil, backend: String? = nil, schema: JSONValue, as type: T.Type,
        binary: URL
    ) async throws -> T {
        try MachineSchema.require(.structuredOutput, of: await machineSchema(binary: binary))
        var options: [Argv.Option] = []
        if let backend { options.append(.value("-m", backend)) }
        if let instructions { options.append(.value("-s", instructions)) }
        options.append(.value("--json-schema", schema.serialized))
        // The prompt after `--`, so a prompt starting with `-` stays text.
        let arguments = Argv.line(["complete"], options: options, names: [prompt])
        // `report`: a never-conforming answer exits 2 and still prints its document.
        let outcome = await report(binary: binary, arguments)
        guard let document = outcome.document else { throw KitCallError.failed(outcome.failure ?? "") }
        guard let verdict = SchemaVerdict(document.value) else {
            throw KitCallError.undecodable(document.value.serialized)
        }
        let text = document.value["text"]?.stringValue ?? ""
        guard verdict.conforms, let json = verdict.json else {
            throw KitCallError.nonConforming(errors: verdict.errors, text: text)
        }
        do {
            return try JSONDecoder().decode(T.self, from: Data(json.serialized.utf8))
        } catch {
            throw KitCallError.notDecodable(type: "\(T.self)", reason: "\(error)", text: text)
        }
    }
}

/// Why a typed call has no answer.
public enum KitCallError: Error, Equatable, CustomStringConvertible {
    /// The binary refused or failed, in its own words.
    case failed(String)
    /// It printed something this call cannot read (the first 4 KiB).
    case undecodable(String)
    /// The answer never conformed to the schema, even after Apogee's one
    /// correction: the validator's errors and the answer as given.
    case nonConforming(errors: [String], text: String)
    /// The answer conformed to the schema but not to the caller's type --
    /// the schema and the type disagree.
    case notDecodable(type: String, reason: String, text: String)

    public var description: String {
        switch self {
        case .failed(let reason): reason
        case .undecodable: "apogee printed something that is not the document this call reads"
        case .nonConforming(let errors, _):
            "the answer does not conform to the schema: " + errors.joined(separator: "; ")
        case .notDecodable(let type, let reason, _): "the answer conforms to the schema but is not a \(type): \(reason)"
        }
    }
}
