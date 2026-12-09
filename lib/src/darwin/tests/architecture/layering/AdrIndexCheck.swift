import Foundation

/// The GUI's architecture decision records held to their indexes (GUI 7e):
/// the GUI's series is one, shared by `adrs/gui/` and `adrs/darwin/` (and its
/// platform folders), so a record is easy to lose between them.
///
/// - every record in a folder -- a `.md` file but `README.md` -- is listed in
///   that folder's `README.md`, by its number, and every record a README lists
///   is there, under the number its title gives;
/// - every record opens `# ADR NNNN — <rule>`, carries its **Status:** and
///   **Date:** line, and its Context, Decision, Consequences and Enforcement
///   sections (the series' format, `adrs/gui/README.md`);
/// - no number is used twice across the series.
struct AdrIndexCheck {
    /// The series' folders, under `lib/documentation/adrs/`.
    static let series = ["gui", "darwin"]
    static let sections = ["Context", "Decision", "Consequences", "Enforcement"]

    let tree: AdrTree

    func violations() -> [String] {
        var found: [String] = []
        let files = tree.markdownFiles().filter { file in Self.series.contains { file.hasPrefix($0 + "/") } }
        let folders = Set(files.map(Self.folder(of:))).sorted()
        var numbers: [String: [String]] = [:]
        for folder in folders {
            let index = "\(folder)/README.md"
            let records = files.filter { Self.folder(of: $0) == folder && !$0.hasSuffix("/README.md") }.sorted()
            let listed = Self.rows(in: tree.contents(of: index) ?? "")
            for row in listed {
                let path = "\(folder)/\(row.file)"
                guard records.contains(path) else {
                    found.append("\(index) lists \(row.file), which is not a record here")
                    continue
                }
                if let number = Self.number(of: tree.contents(of: path) ?? ""), number != row.number {
                    found.append("\(index) lists \(row.file) as \(row.number), but the record is ADR \(number)")
                }
            }
            for record in records {
                let text = tree.contents(of: record) ?? ""
                let number = Self.number(of: text)
                if let number {
                    numbers[number, default: []].append(record)
                } else {
                    found.append("\(record) has no title \"# ADR NNNN — <rule>\"")
                }
                if !(text.contains("**Status:**") && text.contains("**Date:**")) {
                    found.append("\(record) has no **Status:** and **Date:** line")
                }
                for section in Self.sections where !text.contains("\n## \(section)") {
                    found.append("\(record) has no \"## \(section)\" section")
                }
                let file = String(record.dropFirst(folder.count + 1))
                if !listed.contains(where: { $0.file == file }) {
                    found.append("\(record) (ADR \(number ?? "unnumbered")) is not in \(index)'s index")
                }
            }
        }
        for (number, records) in numbers.sorted(by: { $0.key < $1.key }) where records.count > 1 {
            found.append(
                "ADR \(number) is used by more than one record: \(records.sorted().joined(separator: ", ")) -- the GUI's series numbers each record once")
        }
        return found
    }

    private static func folder(of file: String) -> String {
        file.split(separator: "/").dropLast().joined(separator: "/")
    }

    /// The index's rows: `| [NNNN](file.md) | … |`.
    static func rows(in index: String) -> [(number: String, file: String)] {
        let regex = try! NSRegularExpression(pattern: #"^\|\s*\[(\d{4})\]\(([^)#]+\.md)\)"#, options: [.anchorsMatchLines])
        return regex.matches(in: index, range: NSRange(index.startIndex..., in: index)).compactMap { match in
            guard let number = Range(match.range(at: 1), in: index), let file = Range(match.range(at: 2), in: index)
            else { return nil }
            return (String(index[number]), String(index[file]))
        }
    }

    /// A record's number, from its first line `# ADR NNNN — …`.
    static func number(of record: String) -> String? {
        guard let first = record.split(separator: "\n", maxSplits: 1).first,
            let match = first.firstMatch(of: /^# ADR (\d{4}) — \S/)
        else { return nil }
        return String(match.1)
    }
}

/// The markdown files the check reads, relative to `lib/documentation/adrs/`.
protocol AdrTree {
    func markdownFiles() -> [String]
    func contents(of path: String) -> String?
}

struct AdrDiskTree: AdrTree {
    let root: URL

    func markdownFiles() -> [String] {
        guard let walker = FileManager.default.enumerator(at: root, includingPropertiesForKeys: nil) else { return [] }
        let base = root.standardizedFileURL.path
        var found: [String] = []
        for case let url as URL in walker where url.pathExtension == "md" {
            found.append(String(url.standardizedFileURL.path.dropFirst(base.count + 1)))
        }
        return found.sorted()
    }

    func contents(of path: String) -> String? {
        try? String(contentsOf: root.appendingPathComponent(path), encoding: .utf8)
    }
}

struct AdrPlantedTree: AdrTree {
    var files: [String: String]

    func markdownFiles() -> [String] { files.keys.filter { $0.hasSuffix(".md") }.sorted() }
    func contents(of path: String) -> String? { files[path] }
}
