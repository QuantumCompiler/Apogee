import Foundation
import Testing

/// The repository root: this file is
/// lib/src/darwin/tests/architecture/layering/PublicInterfaceTests.swift.
private let repositoryRoot = URL(fileURLWithPath: #filePath)
    .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    .deletingLastPathComponent()

private let appRoot = repositoryRoot.appendingPathComponent("lib/src/darwin")

/// A public symbol of the kit, as a test plants it.
private func symbol(
    _ module: String, _ kind: String, _ path: String, _ declaration: String = "", deprecated: String? = nil,
    file: String? = nil
) -> PublicInterface.Symbol {
    PublicInterface.Symbol(
        module: module, kind: kind, path: path, declaration: declaration, usr: "s:\(module).\(path)",
        deprecatedSince: deprecated, file: file)
}

private let readsFile = "lib/src/darwin/source/business/reads/ReadRunner.swift"

/// A miniature of the kit's interface: a type, its members and a conformance.
private let miniature: [PublicInterface.Symbol] = [
    symbol("BusinessReads", "struct", "ReadRunner", "struct ReadRunner"),
    symbol("BusinessReads", "init", "ReadRunner.init(spawner:)", "init(spawner: any ChildSpawner)"),
    symbol(
        "BusinessReads", "method", "ReadRunner.capabilities(binary:)",
        "func capabilities(binary: URL) async throws -> CapabilityDocument"),
    symbol("BusinessReads", "conformance", "ReadRunner: Sendable"),
    symbol("DataProtocol", "enum", "MachineProtocol", "enum MachineProtocol"),
]

/// The changelog the miniature's deprecations are said in.
private let changelog = "## ApogeeKit's changelog\n\n- 0.2.4: `DataProtocol.MachineProtocol` deprecated.\n"

@Suite("ApogeeKit's public interface only grows (ADR 0005)")
struct PublicInterfaceCheckTests {
    @Test("an interface equal to its baseline holds")
    func unchangedHolds() {
        #expect(PublicInterface.violations(baseline: miniature, current: miniature, release: "0.2.4", changelog: "") == [])
    }

    @Test("a renamed public type fails, naming the symbol it removed and the ones it added")
    func renamedTypeFails() {
        let renamed = miniature.map { old -> PublicInterface.Symbol in
            guard old.module == "BusinessReads" else { return old }
            let path = old.path.replacingOccurrences(of: "ReadRunner", with: "ReadRunning")
            return symbol(
                old.module, old.kind, path, old.declaration.replacingOccurrences(of: "ReadRunner", with: "ReadRunning"),
                file: readsFile)
        }
        let violations = PublicInterface.violations(baseline: miniature, current: renamed, release: "0.2.4", changelog: "")
        #expect(violations.contains(
            "ApogeeKit's public struct BusinessReads.ReadRunner is gone from lib/src/darwin/source/business/reads/ (struct ReadRunner): the public interface only grows -- a removal or a rename ships its deprecation a release first (ADR 0005)"))
        #expect(violations.contains(
            "ApogeeKit's public method BusinessReads.ReadRunner.capabilities(binary:) is gone from lib/src/darwin/source/business/reads/ (func capabilities(binary: URL) async throws -> CapabilityDocument): the public interface only grows -- a removal or a rename ships its deprecation a release first (ADR 0005)"))
        #expect(violations.contains(
            "ApogeeKit adds the public struct BusinessReads.ReadRunning in lib/src/darwin/source/business/reads/ReadRunner.swift: add it to the baseline in the same change (scripts/refresh-apogeekit-interface.sh)"))
        #expect(violations.count == 8)
    }

    @Test("a changed declaration is a removal: a member's type or labels change only by a new member beside the old")
    func changedDeclarationFails() {
        var changed = miniature
        changed[2] = symbol(
            "BusinessReads", "method", "ReadRunner.capabilities(binary:)",
            "func capabilities(binary: String) async throws -> CapabilityDocument", file: readsFile)
        let violations = PublicInterface.violations(baseline: miniature, current: changed, release: "0.2.4", changelog: "")
        #expect(violations == [
            "ApogeeKit's public method BusinessReads.ReadRunner.capabilities(binary:) is gone from lib/src/darwin/source/business/reads/ReadRunner.swift (func capabilities(binary: URL) async throws -> CapabilityDocument): the public interface only grows -- a removal or a rename ships its deprecation a release first (ADR 0005)",
            "ApogeeKit adds the public method BusinessReads.ReadRunner.capabilities(binary:) in lib/src/darwin/source/business/reads/ReadRunner.swift: add it to the baseline in the same change (scripts/refresh-apogeekit-interface.sh)",
        ])
    }

    @Test("an addition fails until the baseline has it, then holds")
    func additionUpdatesTheBaseline() {
        let added = miniature + [symbol("BusinessReads", "method", "ReadRunner.tools(binary:)", "func tools(binary: URL)")]
        #expect(PublicInterface.violations(baseline: miniature, current: added, release: "0.2.4", changelog: "") == [
            "ApogeeKit adds the public method BusinessReads.ReadRunner.tools(binary:): add it to the baseline in the same change (scripts/refresh-apogeekit-interface.sh)"
        ])
        #expect(PublicInterface.violations(baseline: added, current: added, release: "0.2.4", changelog: "") == [])
    }

    @Test("a deprecation is marked in the baseline with its release and said in the changelog")
    func deprecationIsMarked() {
        var deprecated = miniature
        deprecated[4] = symbol("DataProtocol", "enum", "MachineProtocol", "enum MachineProtocol", deprecated: "0.2.4")
        #expect(PublicInterface.violations(baseline: miniature, current: deprecated, release: "0.2.4", changelog: changelog) == [
            "ApogeeKit deprecates DataProtocol.MachineProtocol: mark it in the baseline (scripts/refresh-apogeekit-interface.sh) and say it in ApogeeKit's changelog (darwin MILESTONES)"
        ])
        #expect(PublicInterface.violations(baseline: deprecated, current: deprecated, release: "0.2.4", changelog: changelog) == [])
        #expect(PublicInterface.violations(baseline: deprecated, current: deprecated, release: "0.2.4", changelog: "") == [
            "ApogeeKit's changelog (darwin MILESTONES) does not name the deprecated `DataProtocol.MachineProtocol`: a deprecation is said there the release it ships"
        ])
        #expect(PublicInterface.violations(baseline: deprecated, current: miniature, release: "0.2.4", changelog: changelog) == [
            "ApogeeKit's DataProtocol.MachineProtocol is marked deprecated in the baseline but is not deprecated: refresh the baseline (scripts/refresh-apogeekit-interface.sh)"
        ])
    }

    @Test("a deprecated symbol is removed only a release after its deprecation shipped, and its line goes with it")
    func removalAfterDeprecation() {
        var deprecated = miniature
        deprecated[4] = symbol("DataProtocol", "enum", "MachineProtocol", "enum MachineProtocol", deprecated: "0.2.4")
        let removed = Array(miniature.dropLast())
        #expect(PublicInterface.violations(baseline: deprecated, current: removed, release: "0.2.4", changelog: changelog) == [
            "ApogeeKit's public enum DataProtocol.MachineProtocol is gone (enum MachineProtocol): the public interface only grows -- a removal or a rename ships its deprecation a release first (ADR 0005); it was deprecated in 0.2.4, this release"
        ])
        #expect(PublicInterface.violations(baseline: deprecated, current: removed, release: "0.2.5", changelog: changelog) == [
            "ApogeeKit's DataProtocol.MachineProtocol, deprecated in 0.2.4, is removed: take its line out of the baseline in the same change (scripts/refresh-apogeekit-interface.sh)"
        ])
        #expect(PublicInterface.violations(baseline: removed, current: removed, release: "0.2.5", changelog: changelog) == [])
    }

    @Test("releases compare as numbers, not text")
    func releasesCompareAsNumbers() {
        #expect(PublicInterface.isEarlier("0.2.9", than: "0.2.10"))
        #expect(!PublicInterface.isEarlier("0.2.4", than: "0.2.4"))
        #expect(PublicInterface.isEarlier("0.2.4", than: "0.3.0"))
        #expect(!PublicInterface.isEarlier("1.0.0", than: "0.9.9"))
    }

    @Test("the baseline is written and read back line for line, its marks kept and a new deprecation stamped with the release")
    func baselineRoundTrips() {
        var deprecated = miniature
        deprecated[4] = symbol("DataProtocol", "enum", "MachineProtocol", "enum MachineProtocol", deprecated: "0.2.3")
        let text = PublicInterface.render(deprecated)
        #expect(text.hasPrefix("# ApogeeKit's public interface"))
        #expect(PublicInterface.baseline(text) == deprecated.sorted())

        // A dump marks a deprecated symbol with the release it is dumped in;
        // a refresh keeps the release an earlier baseline recorded.
        var dumped = miniature
        dumped[4] = symbol("DataProtocol", "enum", "MachineProtocol", "enum MachineProtocol", deprecated: "0.2.5")
        dumped[0] = symbol("BusinessReads", "struct", "ReadRunner", "struct ReadRunner", deprecated: "0.2.5")
        let refreshed = PublicInterface.refreshed(current: dumped, keeping: deprecated)
        #expect(refreshed.first { $0.path == "MachineProtocol" }?.deprecatedSince == "0.2.3")
        #expect(refreshed.first { $0.path == "ReadRunner" }?.deprecatedSince == "0.2.5")
    }

    @Test("a symbol graph is read as SwiftPM writes it: public symbols, declarations without attributes, deprecations, and conformances but the compiler's inferred markers")
    func symbolGraphRead() throws {
        let json = #"""
            {"metadata":{},"module":{"name":"BusinessReads"},
             "symbols":[
              {"kind":{"identifier":"swift.struct"},"identifier":{"precise":"s:13BusinessReads10ReadRunnerV"},
               "pathComponents":["ReadRunner"],"accessLevel":"public",
               "location":{"uri":"file:///repo/lib/src/darwin/source/business/reads/ReadRunner.swift","position":{"line":3,"character":14}},
               "declarationFragments":[{"kind":"keyword","spelling":"struct"},{"kind":"text","spelling":" "},{"kind":"identifier","spelling":"ReadRunner"}]},
              {"kind":{"identifier":"swift.method"},"identifier":{"precise":"s:13BusinessReads10ReadRunnerV3oldyyF"},
               "pathComponents":["ReadRunner","old()"],"accessLevel":"public",
               "availability":[{"domain":"*","isUnconditionallyDeprecated":true}],
               "declarationFragments":[{"kind":"attribute","spelling":"@discardableResult"},{"kind":"text","spelling":"\n"},
                 {"kind":"keyword","spelling":"func"},{"kind":"text","spelling":"  "},{"kind":"identifier","spelling":"old"},{"kind":"text","spelling":"()"}]},
              {"kind":{"identifier":"swift.property"},"identifier":{"precise":"s:13BusinessReads10ReadRunnerV6secretSSvp"},
               "pathComponents":["ReadRunner","secret"],"accessLevel":"internal",
               "declarationFragments":[{"kind":"keyword","spelling":"var"}]}
             ],
             "relationships":[
              {"kind":"conformsTo","source":"s:13BusinessReads10ReadRunnerV","target":"s:s8SendableP","targetFallback":"Swift.Sendable"},
              {"kind":"conformsTo","source":"s:13BusinessReads10ReadRunnerV","target":"s:s16SendableMetatypeP","targetFallback":"Swift.SendableMetatype"},
              {"kind":"conformsTo","source":"s:13BusinessReads10ReadRunnerV","target":"s:s8CopyableP","targetFallback":"Swift.Copyable"},
              {"kind":"memberOf","source":"s:13BusinessReads10ReadRunnerV3oldyyF","target":"s:13BusinessReads10ReadRunnerV"}
             ]}
            """#
        let symbols = try PublicInterface.symbols(
            fromGraph: Data(json.utf8), module: "BusinessReads", release: "0.2.4", root: "/repo")
        #expect(symbols == [
            .init(module: "BusinessReads", kind: "struct", path: "ReadRunner", declaration: "struct ReadRunner",
                  usr: "s:13BusinessReads10ReadRunnerV", deprecatedSince: nil, file: readsFile),
            .init(module: "BusinessReads", kind: "method", path: "ReadRunner.old()", declaration: "func old()",
                  usr: "s:13BusinessReads10ReadRunnerV3oldyyF", deprecatedSince: "0.2.4"),
            .init(module: "BusinessReads", kind: "conformance", path: "ReadRunner: Swift.Sendable", declaration: "",
                  usr: "s:13BusinessReads10ReadRunnerV: s:s8SendableP", deprecatedSince: nil),
        ])
    }
}

@Suite("ApogeeKit's public interface, on this package (ADR 0005)")
struct PublicInterfaceOnThisPackageTests {
    @Test("the package's public interface, dumped by SwiftPM, equals the committed baseline")
    func thisPackageMatchesItsBaseline() throws {
        let release = try String(contentsOf: repositoryRoot.appendingPathComponent("lib/release/VERSION"), encoding: .utf8)
            .trimmingCharacters(in: .whitespacesAndNewlines)
        let current = try PublicInterface.dump(
            packageAt: repositoryRoot, scratch: appRoot.appendingPathComponent(PublicInterface.scratchPath), release: release)
        let baseline = PublicInterface.baseline(
            try String(contentsOf: appRoot.appendingPathComponent(PublicInterface.baselinePath), encoding: .utf8))
        let milestones = try String(
            contentsOf: repositoryRoot.appendingPathComponent("lib/documentation/assistant/darwin/MILESTONES.md"), encoding: .utf8)
        #expect(current.count > 1000, "a dump of the whole kit, not an empty one: \(current.count) symbols")
        #expect(Set(current.map(\.module)).count == 11, "every one of the kit's modules is dumped")
        let violations = PublicInterface.violations(
            baseline: baseline, current: current, release: release, changelog: PublicInterface.changelog(in: milestones))
        #expect(violations.isEmpty, "\(violations.joined(separator: "\n"))")

        // The real package with `ReadRunner` renamed, as a refactor of the
        // app would: the check names the type it lost, where it was.
        let renamed = current.map { symbol -> PublicInterface.Symbol in
            guard symbol.module == "BusinessReads",
                symbol.path == "ReadRunner" || symbol.path.hasPrefix("ReadRunner.") || symbol.path.hasPrefix("ReadRunner:")
            else { return symbol }
            return PublicInterface.Symbol(
                module: symbol.module, kind: symbol.kind, path: "ReadRunning" + symbol.path.dropFirst("ReadRunner".count),
                declaration: symbol.declaration.replacingOccurrences(of: "ReadRunner", with: "ReadRunning"),
                usr: symbol.usr.replacingOccurrences(of: "10ReadRunner", with: "11ReadRunning"),
                deprecatedSince: symbol.deprecatedSince, file: symbol.file)
        }
        let broken = PublicInterface.violations(baseline: baseline, current: renamed, release: release, changelog: "")
        #expect(broken.contains(
            "ApogeeKit's public struct BusinessReads.ReadRunner is gone from lib/src/darwin/source/business/reads/ (struct ReadRunner): the public interface only grows -- a removal or a rename ships its deprecation a release first (ADR 0005)"),
            "\(broken.prefix(5).joined(separator: "\n"))")
        #expect(broken.contains { $0.hasPrefix("ApogeeKit adds the public struct BusinessReads.ReadRunning in lib/src/darwin/source/business/reads/") })
    }

    @Test("the changelog is ApogeeKit's own section of the darwin MILESTONES, never the whole file")
    func changelogIsItsSection() {
        let milestones = "# M\n\n## Milestone A\n\n`DataProtocol.X` named elsewhere\n\n## ApogeeKit's changelog\n\n- `DataProtocol.Y`\n\n## Milestone B\n"
        let section = PublicInterface.changelog(in: milestones)
        #expect(section.contains("`DataProtocol.Y`"))
        #expect(!section.contains("`DataProtocol.X`"))
        #expect(PublicInterface.changelog(in: "# no section\n") == "")
    }
}
