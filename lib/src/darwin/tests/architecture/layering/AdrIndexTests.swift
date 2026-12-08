import Foundation
import Testing

/// lib/documentation/adrs: this file is
/// lib/src/darwin/tests/architecture/layering/AdrIndexTests.swift.
private let adrsRoot = URL(fileURLWithPath: #filePath)
    .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    .appendingPathComponent("documentation/adrs")

/// A clean pair of indexes in miniature, the GUI's and darwin's.
private func planted() -> [String: String] {
    let record = { (number: String, title: String) in
        "# ADR \(number) — \(title)\n\n**Status:** Accepted · **Date:** 2026-12-08\n\n## Context\n\n## Decision\n\n## Consequences\n\n## Enforcement\n"
    }
    return [
        "gui/README.md": "# GUI\n\n## Index\n\n| ADR | Rule |\n|---|---|\n| [0001](layer-enforcement.md) | Four layers |\n",
        "gui/layer-enforcement.md": record("0001", "Four layers"),
        "darwin/README.md": "# Darwin\n\n| ADR | Rule |\n|---|---|\n| [0002](presentation-mvvm.md) | MVVM |\n",
        "darwin/presentation-mvvm.md": record("0002", "MVVM"),
        "darwin/macos/README.md": "# macOS\n\nNothing here yet: see [`darwin/`](../).\n",
    ]
}

@Suite("The GUI's ADRs are held to their indexes")
struct AdrIndexTests {
    @Test("the GUI's and the Apple apps' records are each in their index, numbered once, with every section")
    func thisRepositoryHolds() {
        let violations = AdrIndexCheck(tree: AdrDiskTree(root: adrsRoot)).violations()
        #expect(violations.isEmpty, "\(violations.joined(separator: "\n"))")
    }

    @Test("the miniature is clean before anything is planted")
    func miniatureIsClean() {
        #expect(AdrIndexCheck(tree: AdrPlantedTree(files: planted())).violations() == [])
    }

    @Test("a record missing from its index fails, and so does an index row naming no record or the wrong number")
    func recordAndIndexAgree() {
        var files = planted()
        files["darwin/apogeekit.md"] = files["darwin/presentation-mvvm.md"]!
            .replacingOccurrences(of: "0002 — MVVM", with: "0005 — ApogeeKit")
        files["darwin/README.md"]! += "| [0006](gone.md) | Gone |\n| [0004](presentation-mvvm.md) | Misnumbered |\n"
        #expect(AdrIndexCheck(tree: AdrPlantedTree(files: files)).violations() == [
            "darwin/README.md lists gone.md, which is not a record here",
            "darwin/README.md lists presentation-mvvm.md as 0004, but the record is ADR 0002",
            "darwin/apogeekit.md (ADR 0005) is not in darwin/README.md's index",
        ])
    }

    @Test("a number used twice across the shared series fails")
    func numberedOnce() {
        var files = planted()
        files["darwin/presentation-mvvm.md"] = files["darwin/presentation-mvvm.md"]!.replacingOccurrences(of: "0002", with: "0001")
        files["darwin/README.md"] = files["darwin/README.md"]!.replacingOccurrences(of: "[0002]", with: "[0001]")
        #expect(AdrIndexCheck(tree: AdrPlantedTree(files: files)).violations() == [
            "ADR 0001 is used by more than one record: darwin/presentation-mvvm.md, gui/layer-enforcement.md -- the GUI's series numbers each record once"
        ])
    }

    @Test("a record without its title, its status line or a section fails, naming what it lacks")
    func recordShape() {
        var files = planted()
        files["gui/layer-enforcement.md"] = "# Four layers\n\n## Context\n\n## Decision\n"
        #expect(AdrIndexCheck(tree: AdrPlantedTree(files: files)).violations() == [
            "gui/layer-enforcement.md has no title \"# ADR NNNN — <rule>\"",
            "gui/layer-enforcement.md has no **Status:** and **Date:** line",
            "gui/layer-enforcement.md has no \"## Consequences\" section",
            "gui/layer-enforcement.md has no \"## Enforcement\" section",
        ])
    }

    @Test("a record in a platform's folder is held to that folder's index")
    func platformFolders() {
        var files = planted()
        files["darwin/macos/menus.md"] = files["darwin/presentation-mvvm.md"]!.replacingOccurrences(of: "0002", with: "0009")
        #expect(AdrIndexCheck(tree: AdrPlantedTree(files: files)).violations() == [
            "darwin/macos/menus.md (ADR 0009) is not in darwin/macos/README.md's index"
        ])
    }
}
