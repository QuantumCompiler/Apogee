/// ApogeeKit, the client core as a Swift package (GUI 7d): the facts an
/// embedder reads about the package itself.
public enum ApogeeKit {
    /// The machine-schema date this package speaks -- the newest vocabulary
    /// its types read (`x-apogee.schema` of the binary it was built against).
    /// A binary that announces an older date still works for everything it
    /// has; a typed call it lacks fails as `KitUnavailable`, naming the date.
    public static let schema = "2026-12-10"
}

/// A capability a typed call of the package needs from the binary, with the
/// machine-schema date the binary first announced it under.
public enum KitFeature: String, Sendable, Equatable, CaseIterable {
    /// `apogee __capabilities` (the CLI's 59g).
    case capabilities
    /// A turn held to a schema: `user.schema` and `complete --json-schema
    /// --output-format json` (the CLI's 59h).
    case structuredOutput
    /// The driver's own tools on a session (the CLI's 60c).
    case clientTools

    /// The schema date the feature needs (machine-mode.md: 59g moved the
    /// date to 2026-11-30 and 59h kept it; 60a moved it to 2026-12-05, the
    /// day 60c shipped under; APG-34's `result.tools` moved it to 2026-12-10,
    /// read tolerantly, so no feature here needs that date).
    public var since: String {
        switch self {
        case .capabilities, .structuredOutput: "2026-11-30"
        case .clientTools: "2026-12-05"
        }
    }

    /// How a person reads it.
    public var name: String {
        switch self {
        case .capabilities: "capability discovery"
        case .structuredOutput: "structured output"
        case .clientTools: "an app's own tools"
        }
    }
}

/// A typed call the binary is too old for: what it needs, and what the
/// binary announced (`nil` when it announced no schema at all).
public struct KitUnavailable: Error, Sendable, Equatable, CustomStringConvertible {
    public let feature: KitFeature
    public let binarySchema: String?

    public init(feature: KitFeature, binarySchema: String?) {
        self.feature = feature
        self.binarySchema = binarySchema
    }

    /// The date it needs.
    public var needs: String { feature.since }

    public var description: String {
        let said = binarySchema.map { "this binary's is \($0)" } ?? "this binary announces none"
        return "\(feature.name) needs an apogee whose machine schema is \(needs) or later; \(said). Update apogee."
    }
}

extension MachineSchema {
    /// Whether the binary announced `feature`'s date or a later one: dates
    /// are `YYYY-MM-DD`, so they order as text.
    public func offers(_ feature: KitFeature) -> Bool { schema >= feature.since }

    /// Throws `KitUnavailable` when `schema` -- what a binary announced, or
    /// `nil` for one that announced nothing -- is older than `feature` needs.
    public static func require(_ feature: KitFeature, of schema: MachineSchema?) throws(KitUnavailable) {
        guard let schema, schema.offers(feature) else {
            throw KitUnavailable(feature: feature, binarySchema: schema?.schema)
        }
    }
}
