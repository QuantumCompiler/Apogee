import Foundation

/// ADR 0005, mechanically: ApogeeKit's public interface only grows.
///
/// The interface is what SwiftPM's own symbol graphs say the package publishes
/// (`swift package dump-symbol-graph`, public and open symbols, members a
/// protocol or class hands down left out), one `Symbol` each, and each public
/// type's conformances. It is compared with the committed baseline,
/// `tests/architecture/layering/Fixtures/apogeekit-interface.txt`:
///
/// - a symbol in the baseline and not in the package -- removed, renamed, or
///   its declaration changed -- fails, naming it, unless the baseline marks it
///   deprecated in an earlier release; then its line must go;
/// - a symbol in the package and not in the baseline fails until the baseline
///   has it: an addition updates the baseline in the same change;
/// - a deprecation is marked in the baseline with the release it shipped in,
///   and named in ApogeeKit's changelog, a section of the darwin MILESTONES.
///
/// The baseline is written by `scripts/refresh-apogeekit-interface.sh`, which
/// compiles this file beside `scripts/apogeekit-interface.swift`: one
/// implementation for the check and the refresh. Foundation alone, so it
/// builds outside the test bundle.
enum PublicInterface {
    /// One public symbol: a declaration, or a public type's conformance.
    struct Symbol: Hashable, Comparable, Sendable {
        let module: String
        /// The symbol graph's kind without its `swift.` prefix (`struct`,
        /// `method`, `type.property` ...), or `conformance`.
        let kind: String
        /// Its path in its module (`ReadRunner.capabilities(binary:)`), or for
        /// a conformance the type and the protocol (`ReadRunner: Swift.Sendable`).
        let path: String
        /// Its declaration as Swift prints it, attributes left out and spaces
        /// collapsed: a changed type or label changes it.
        let declaration: String
        /// The compiler's precise identifier (its mangled name), or a
        /// conformance's two.
        let usr: String
        /// The release it was deprecated in, or `nil`.
        let deprecatedSince: String?
        /// The file declaring it, relative to the repository, where a dump
        /// says; never in the baseline, so a declaration moved between files
        /// changes nothing.
        var file: String? = nil

        /// What makes it the same symbol: a deprecation is a mark on it.
        var key: String { "\(module)\t\(usr)\t\(declaration)" }

        var named: String { "\(module).\(path)" }

        static func < (lhs: Symbol, rhs: Symbol) -> Bool {
            (lhs.module, lhs.path, lhs.kind, lhs.declaration, lhs.usr)
                < (rhs.module, rhs.path, rhs.kind, rhs.declaration, rhs.usr)
        }
    }

    /// The marker protocols the compiler infers for every type, which a
    /// toolchain may list or not as it changes (`SendableMetatype` arrived
    /// with Swift 6.2): never a conformance the package wrote, so never in
    /// the baseline.
    static let inferredMarkers: Set<String> = [
        "Swift.Copyable", "Swift.Escapable", "Swift.SendableMetatype", "Swift.BitwiseCopyable",
    ]

    /// Where the baseline sits, and where its dump builds, under lib/src/darwin.
    static let baselinePath = "tests/architecture/layering/Fixtures/apogeekit-interface.txt"
    static let scratchPath = "build/apogeekit-interface"

    /// The script that rewrites the baseline, as the messages name it.
    static let refresh = "scripts/refresh-apogeekit-interface.sh"

    // MARK: - The check

    /// Every way `current` breaks the rule against `baseline`, in a stable
    /// order; empty when the package holds it. `release` is the release being
    /// built (`lib/release/VERSION`); `changelog`, ApogeeKit's changelog.
    static func violations(baseline: [Symbol], current: [Symbol], release: String, changelog: String) -> [String] {
        var found: [String] = []
        let now = Dictionary(current.map { ($0.key, $0) }, uniquingKeysWith: { first, _ in first })
        let was = Dictionary(baseline.map { ($0.key, $0) }, uniquingKeysWith: { first, _ in first })
        for old in baseline.sorted() {
            guard let new = now[old.key] else {
                let from = location(of: old, in: current).map { " from \($0)" } ?? ""
                if let since = old.deprecatedSince, isEarlier(since, than: release) {
                    found.append(
                        "ApogeeKit's \(old.named), deprecated in \(since), is removed: take its line out of the baseline in the same change (\(refresh))")
                } else {
                    let declared = old.declaration.isEmpty ? "" : " (\(old.declaration))"
                    let pending = old.deprecatedSince.map { "; it was deprecated in \($0), this release" } ?? ""
                    found.append(
                        "ApogeeKit's public \(old.kind) \(old.named) is gone\(from)\(declared): the public interface only grows -- a removal or a rename ships its deprecation a release first (ADR 0005)\(pending)")
                }
                continue
            }
            switch (old.deprecatedSince, new.deprecatedSince) {
            case (nil, .some):
                found.append(
                    "ApogeeKit deprecates \(old.named): mark it in the baseline (\(refresh)) and say it in ApogeeKit's changelog (darwin MILESTONES)")
            case (.some, nil):
                found.append(
                    "ApogeeKit's \(old.named) is marked deprecated in the baseline but is not deprecated: refresh the baseline (\(refresh))")
            case (.some, .some):
                if !changelog.contains("`\(old.named)`") {
                    found.append(
                        "ApogeeKit's changelog (darwin MILESTONES) does not name the deprecated `\(old.named)`: a deprecation is said there the release it ships")
                }
            case (nil, nil):
                break
            }
        }
        for new in current.sorted() where was[new.key] == nil {
            let place = new.file.map { " in \($0)" } ?? ""
            found.append(
                "ApogeeKit adds the public \(new.kind) \(new.named)\(place): add it to the baseline in the same change (\(refresh))")
        }
        return found
    }

    /// Where a symbol the package no longer has was: the file of the same
    /// path now (a changed declaration), else of the nearest type around it
    /// still there, else its module's folder -- or `nil` when the dump says
    /// nothing of the module.
    static func location(of old: Symbol, in current: [Symbol]) -> String? {
        let module = current.filter { $0.module == old.module && $0.file != nil }
        var path = old.kind == "conformance" ? String(old.path.prefix { $0 != ":" }) : old.path
        while !path.isEmpty {
            if let found = module.first(where: { $0.path == path && $0.kind != "conformance" })?.file { return found }
            guard let dot = path.lastIndex(of: ".") else { break }
            path = String(path[..<dot])
        }
        // lib/src/darwin/source/<layer>/<package>/: the module's folder.
        guard let any = module.first?.file else { return nil }
        let parts = any.split(separator: "/")
        return parts.count > 6 ? parts.prefix(6).joined(separator: "/") + "/" : any
    }

    /// Whether release `lhs` came before `rhs`, compared part by part as numbers.
    static func isEarlier(_ lhs: String, than rhs: String) -> Bool {
        let parts = { (release: String) in release.split(separator: ".").map { Int($0) ?? 0 } }
        let (left, right) = (parts(lhs), parts(rhs))
        for index in 0..<max(left.count, right.count) {
            let (a, b) = (index < left.count ? left[index] : 0, index < right.count ? right[index] : 0)
            if a != b { return a < b }
        }
        return false
    }

    /// ApogeeKit's changelog: its section of the darwin MILESTONES, from its
    /// heading to the next second-level heading, or nothing.
    static func changelog(in milestones: String) -> String {
        guard let start = milestones.range(of: "\n## ApogeeKit's changelog") else { return "" }
        let rest = milestones[start.upperBound...]
        let end = rest.range(of: "\n## ")?.lowerBound ?? rest.endIndex
        return String(rest[..<end])
    }

    // MARK: - The baseline

    static let header = """
        # ApogeeKit's public interface (ADR 0005): every public symbol of the package,
        # as SwiftPM's symbol graphs state it on macOS. The interface only grows: a line
        # is added with its symbol, and leaves only a release after it was marked
        # deprecated. Written by lib/src/darwin/scripts/refresh-apogeekit-interface.sh,
        # never by hand; held by PublicInterfaceTests.
        # module<TAB>kind<TAB>path<TAB>declaration<TAB>usr[<TAB>deprecated <release>]

        """

    /// The baseline's text, sorted, a line a symbol.
    static func render(_ symbols: [Symbol]) -> String {
        header
            + symbols.sorted().map { symbol in
                [symbol.module, symbol.kind, symbol.path, symbol.declaration, symbol.usr]
                    .joined(separator: "\t") + (symbol.deprecatedSince.map { "\tdeprecated \($0)" } ?? "")
            }.joined(separator: "\n") + "\n"
    }

    /// The symbols a baseline's text lists; comments and blank lines skipped.
    static func baseline(_ text: String) -> [Symbol] {
        text.split(separator: "\n", omittingEmptySubsequences: true).compactMap { line in
            guard !line.hasPrefix("#") else { return nil }
            let fields = line.split(separator: "\t", omittingEmptySubsequences: false).map(String.init)
            guard fields.count >= 5 else { return nil }
            let mark = fields.count > 5 && fields[5].hasPrefix("deprecated ") ? String(fields[5].dropFirst(11)) : nil
            return Symbol(
                module: fields[0], kind: fields[1], path: fields[2], declaration: fields[3], usr: fields[4],
                deprecatedSince: mark)
        }.sorted()
    }

    /// The baseline a refresh writes: `current`, each deprecation keeping the
    /// release an earlier baseline marked it in.
    static func refreshed(current: [Symbol], keeping baseline: [Symbol]) -> [Symbol] {
        let marks = Dictionary(baseline.map { ($0.key, $0.deprecatedSince) }, uniquingKeysWith: { first, _ in first })
        return current.map { symbol in
            guard symbol.deprecatedSince != nil, let kept = marks[symbol.key] ?? nil else { return symbol }
            return Symbol(
                module: symbol.module, kind: symbol.kind, path: symbol.path, declaration: symbol.declaration,
                usr: symbol.usr, deprecatedSince: kept)
        }.sorted()
    }

    // MARK: - Reading a symbol graph

    enum DumpError: Error, CustomStringConvertible {
        case toolchain(String)
        case malformed(String)

        var description: String {
            switch self {
            case .toolchain(let said), .malformed(let said): said
            }
        }
    }

    /// The public symbols of one symbol graph file; a deprecated one marked
    /// with `release`, the release it is dumped in.
    /// `root`, the repository's path, is cut from each symbol's file.
    static func symbols(fromGraph data: Data, module: String, release: String, root: String? = nil) throws -> [Symbol] {
        guard let graph = try JSONSerialization.jsonObject(with: data) as? [String: Any],
            let entries = graph["symbols"] as? [[String: Any]]
        else { throw DumpError.malformed("\(module)'s symbol graph is not a symbol graph") }
        var found: [Symbol] = []
        var pathOf: [String: String] = [:]
        for entry in entries {
            guard let access = entry["accessLevel"] as? String, access == "public" || access == "open",
                let kind = (entry["kind"] as? [String: Any])?["identifier"] as? String,
                let usr = (entry["identifier"] as? [String: Any])?["precise"] as? String,
                let components = entry["pathComponents"] as? [String]
            else { continue }
            let path = components.joined(separator: ".")
            pathOf[usr] = path
            let fragments = (entry["declarationFragments"] as? [[String: Any]]) ?? []
            let declaration = fragments.filter { ($0["kind"] as? String) != "attribute" }
                .compactMap { $0["spelling"] as? String }.joined()
                .split(whereSeparator: { $0 == " " || $0.isNewline || $0 == "\t" }).joined(separator: " ")
            let availability = (entry["availability"] as? [[String: Any]]) ?? []
            let deprecated = availability.contains {
                ($0["isUnconditionallyDeprecated"] as? Bool) == true || $0["deprecated"] != nil
            }
            var file = ((entry["location"] as? [String: Any])?["uri"] as? String).flatMap { URL(string: $0)?.path }
            if let root, let whole = file, whole.hasPrefix(root + "/") { file = String(whole.dropFirst(root.count + 1)) }
            found.append(
                Symbol(
                    module: module, kind: kind.hasPrefix("swift.") ? String(kind.dropFirst(6)) : kind, path: path,
                    declaration: declaration, usr: usr, deprecatedSince: deprecated ? release : nil, file: file))
        }
        for relation in (graph["relationships"] as? [[String: Any]]) ?? [] where (relation["kind"] as? String) == "conformsTo" {
            guard let source = relation["source"] as? String, let type = pathOf[source],
                let target = relation["target"] as? String
            else { continue }
            let protocolName = pathOf[target] ?? (relation["targetFallback"] as? String) ?? target
            guard !inferredMarkers.contains(protocolName) else { continue }
            found.append(
                Symbol(
                    module: module, kind: "conformance", path: "\(type): \(protocolName)", declaration: "",
                    usr: "\(source): \(target)", deprecatedSince: nil))
        }
        return found
    }

    /// The package at `root`'s public interface, as SwiftPM dumps it: built in
    /// `scratch` (kept, so a second dump is incremental) and every
    /// `*.symbols.json` read. A toolchain that cannot be run fails, naming
    /// it -- never a skip.
    static func dump(packageAt root: URL, scratch: URL, release: String) throws -> [Symbol] {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/xcrun")
        process.arguments = [
            "swift", "package", "--package-path", root.path, "--scratch-path", scratch.path,
            "dump-symbol-graph", "--skip-synthesized-members",
        ]
        // One pipe for both streams, read to its end: the build's progress
        // cannot fill a second pipe nobody reads.
        let output = Pipe()
        process.standardOutput = output
        process.standardError = output
        process.standardInput = FileHandle.nullDevice
        do {
            try process.run()
        } catch {
            throw DumpError.toolchain("xcrun swift package dump-symbol-graph could not be run: \(error)")
        }
        let printed = String(decoding: output.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        process.waitUntilExit()
        guard process.terminationStatus == 0 else {
            throw DumpError.toolchain(
                "xcrun swift package dump-symbol-graph exited \(process.terminationStatus): \(String(printed.suffix(4000)))")
        }
        guard let line = printed.split(separator: "\n").last(where: { $0.hasPrefix("Files written to ") }) else {
            throw DumpError.malformed("dump-symbol-graph did not say where it wrote: \(String(printed.suffix(2000)))")
        }
        let folder = URL(fileURLWithPath: String(line.dropFirst("Files written to ".count)).trimmingCharacters(in: .whitespaces))
        let files = try FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)
            .filter { $0.lastPathComponent.hasSuffix(".symbols.json") }
            .sorted { $0.lastPathComponent < $1.lastPathComponent }
        guard !files.isEmpty else { throw DumpError.malformed("dump-symbol-graph wrote no symbol graph in \(folder.path)") }
        var symbols: [Symbol] = []
        for file in files {
            // `Module.symbols.json`, or `Module@Other.symbols.json` for its
            // extensions of another module's types.
            let name = file.lastPathComponent.dropLast(".symbols.json".count)
            let module = String(name.split(separator: "@").first ?? name)
            symbols += try Self.symbols(
                fromGraph: Data(contentsOf: file), module: module, release: release,
                root: root.standardizedFileURL.resolvingSymlinksInPath().path)
        }
        return symbols.sorted()
    }
}
