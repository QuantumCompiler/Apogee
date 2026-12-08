// apogeekit-interface.swift -- the refresh of ApogeeKit's public-interface
// baseline (GUI 7e, ADR 0005). Compiled by refresh-apogeekit-interface.sh
// beside tests/architecture/layering/PublicInterface.swift, so the refresh and
// the check read the package one way.
//
//   apogeekit-interface <repository-root> <scratch> <baseline> <release>
//
// Dumps the package's interface, keeps each deprecation's release from the
// baseline it replaces, writes the baseline, and prints what changed.
import Foundation

@main
enum RefreshInterface {
    static func main() throws {
        let arguments = CommandLine.arguments
        guard arguments.count == 5 else {
            FileHandle.standardError.write(Data("usage: apogeekit-interface <repository-root> <scratch> <baseline> <release>\n".utf8))
            exit(2)
        }
        let root = URL(fileURLWithPath: arguments[1])
        let scratch = URL(fileURLWithPath: arguments[2])
        let baselineFile = URL(fileURLWithPath: arguments[3])
        let release = arguments[4]
        let previous = PublicInterface.baseline((try? String(contentsOf: baselineFile, encoding: .utf8)) ?? "")
        let current = try PublicInterface.dump(packageAt: root, scratch: scratch, release: release)
        let written = PublicInterface.refreshed(current: current, keeping: previous)
        try PublicInterface.render(written).write(to: baselineFile, atomically: true, encoding: .utf8)
        let before = Set(previous.map(\.key))
        let after = Set(written.map(\.key))
        for symbol in previous where !after.contains(symbol.key) { print("- \(symbol.kind) \(symbol.named)") }
        for symbol in written where !before.contains(symbol.key) { print("+ \(symbol.kind) \(symbol.named)") }
        print("\(written.count) public symbols in \(baselineFile.path)")
    }
}
