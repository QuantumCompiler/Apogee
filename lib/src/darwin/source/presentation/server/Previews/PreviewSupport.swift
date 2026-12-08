#if DEBUG
import BusinessReads
import DataProtocol
import Foundation
import InfrastructureProcess
import Synchronization

/// Preview support (ADR 0004). Each module keeps its own copy, as each test
/// bundle keeps its own scripted support.

/// Answers a preview's reads from the binary's own documents, a refusal in
/// an older binary's words, and every command with what it printed: nothing
/// starts the binary or touches the person's files.
final class PreviewRunner: CommandRunning, Sendable {
    /// Arguments and the document each answers, changed when a preview's
    /// world does (the offer gone while the window is open).
    let reads: Mutex<[[String]: String]>
    /// Arguments an older binary refuses, with its exit and stderr.
    let refused: [[String]: (Int32, String)]

    init(
        reads: [[String]: String] = [:], refused: [[String]: (Int32, String)] = [:],
        completions: [String: String] = [
            "serve": "activity\nreload\nservice\nstatus\n", "devices": "pair\nlist\npending\nrename\nadmin\nrevoke\n",
            "apps": "pair\nlist\nscope\nrename\nrevoke\n", "people": "add\nlist\nrename\nremove\ngrants\naccess\n",
        ],
        commands: [[String]: String] = [:]
    ) {
        self.reads = Mutex(reads)
        self.refused = refused
        self.completions = completions
        self.commands = commands
    }

    /// What each text command prints (GUI 10c: `config get tasks.*`), by its arguments.
    let commands: [[String]: String]

    func read(binary: URL, _ arguments: [String]) async -> ReadOutcome {
        if let (exit, stderr) = refused[arguments] {
            var tail = BoundedTail()
            tail.append(Data(stderr.utf8))
            return .failed(exit: ChildExit(reason: .exited, status: exit), stderrTail: tail)
        }
        guard let text = reads.withLock({ $0[arguments] }) else {
            return .couldNotStart("no preview document for apogee \(arguments.joined(separator: " "))")
        }
        // Every preview document is one JSON object.
        return .document(ReadDocument(text: text)!)
    }

    /// What each family's completion answers, by its family.
    let completions: [String: String]

    func command(binary: URL, _ arguments: [String]) async -> CommandOutcome {
        guard arguments.first == "__complete", arguments.count > 1 else { return .done(stdout: commands[arguments] ?? "") }
        return .done(stdout: completions[arguments[1]] ?? "")
    }
}

/// Where a preview says the binary is; never run.
let previewBinary = URL(fileURLWithPath: "/Users/someone/.local/bin/apogee")
#endif
