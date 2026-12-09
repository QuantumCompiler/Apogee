import BusinessReads
import DataProtocol
import Foundation
import InfrastructureProcess
import Synchronization

/// The recorded documents (`Fixtures/`, written by
/// `scripts/refresh-server-fixtures.sh` from a real binary; `-handmade` ones
/// by hand where nothing may be run to record them).
let fixtures = URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("Fixtures")

func fixture(_ name: String) -> String {
    (try? String(contentsOf: fixtures.appendingPathComponent(name), encoding: .utf8)) ?? ""
}

func document(_ name: String) -> ReadDocument {
    ReadDocument(text: fixture(name))!
}

let localBinary = URL(fileURLWithPath: "/Users/someone/.local/bin/apogee")

/// Answers each read by its arguments and records every run, in order.
final class ScriptedRunner: CommandRunning, @unchecked Sendable {
    private let state = Mutex<(reads: [[String]: ReadOutcome], commands: [[String]: CommandOutcome], ran: [[String]])>(([:], [:], []))

    var ran: [[String]] { state.withLock { $0.ran } }

    func reading(_ arguments: [String], _ text: String) {
        state.withLock { $0.reads[arguments] = .document(ReadDocument(text: text)!) }
    }

    func refusing(_ arguments: [String], exit: Int32, stderr: String) {
        var tail = BoundedTail()
        tail.append(Data(stderr.utf8))
        state.withLock { $0.reads[arguments] = .failed(exit: ChildExit(reason: .exited, status: exit), stderrTail: tail) }
    }

    func outcome(_ arguments: [String], _ outcome: ReadOutcome) {
        state.withLock { $0.reads[arguments] = outcome }
    }

    func answering(_ arguments: [String], _ outcome: CommandOutcome) {
        state.withLock { $0.commands[arguments] = outcome }
    }

    func read(binary: URL, _ arguments: [String]) async -> ReadOutcome {
        state.withLock {
            $0.ran.append(arguments)
            return $0.reads[arguments] ?? .couldNotStart("no scripted read for \(arguments)")
        }
    }

    func command(binary: URL, _ arguments: [String]) async -> CommandOutcome {
        state.withLock {
            $0.ran.append(arguments)
            return $0.commands[arguments] ?? .done(stdout: "")
        }
    }
}
