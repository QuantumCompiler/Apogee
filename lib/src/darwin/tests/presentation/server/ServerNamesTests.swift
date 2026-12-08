import BusinessReads
import BusinessServer
import Foundation
import Testing

/// Devices' and Apps' names reach their verbs as words (GUI M23, GUI 10d). A
/// device or an app may be named `-x`, `-h` or `--graph` -- the CLI writes
/// such a name after `--` itself -- and a person may type one in Rename….
/// Every line the two places build goes through `ServerVerbs`, each name
/// after `--`, so the sweep builds each with every dash-led name and holds it
/// to the binary's recorded verdict: none may be the parser's refusal.
@Suite("Server names")
struct ServerNamesTests {
    static func lines(_ name: String) -> [[String]] {
        [
            ServerVerbs.revokeDevice(name), ServerVerbs.revokeApp(name),
            ServerVerbs.renameDevice(name, to: "Renamed"), ServerVerbs.renameDevice("iPad", to: name),
            ServerVerbs.renameApp(name, to: "Renamed"), ServerVerbs.renameApp("Notes", to: name),
            ServerVerbs.mark(name, on: true), ServerVerbs.mark(name, on: false),
            ServerVerbs.cancel(name),
            ServerVerbs.grantRequested(name),
            ServerVerbs.scope(name, allow: "tools:read"), ServerVerbs.scope(name, deny: "tools:read"),
        ]
    }

    @Test("every name stands after --, never where the parser reads an option")
    func afterTheSeparator() {
        for name in NameVerdicts.names {
            for line in Self.lines(name) {
                let separator = line.firstIndex(of: "--") ?? line.endIndex
                #expect(separator < line.endIndex && !line[..<separator].contains(name), "\(line)")
            }
        }
    }

    @Test("every line Devices and Apps build with -x, -h or --graph reaches the verb: each recorded from the built CLI, none the parser's refusal")
    func sweep() {
        let (missing, refused) = NameVerdicts.judged(NameVerdicts.names.flatMap(Self.lines))
        #expect(missing.isEmpty, "never recorded -- add these rows to tests/presentation/shell/Fixtures/argv-name-verdicts.txt and run scripts/refresh-argv-name-verdicts.sh <the built apogee>:\n\(missing.joined(separator: "\n"))")
        #expect(refused.isEmpty, "the parser refuses:\n\(refused.joined(separator: "\n"))")
    }
}
