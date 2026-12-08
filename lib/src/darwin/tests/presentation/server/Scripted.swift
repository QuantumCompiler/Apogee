import BusinessReads
import DataProtocol
import Foundation
import InfrastructureProcess
import Synchronization

/// The recorded documents BusinessServer's tests read
/// (tests/business/server/Fixtures, written by
/// `scripts/refresh-server-fixtures.sh`; `-handmade` ones by hand).
let fixtures = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
    .appendingPathComponent("../../business/server/Fixtures").standardized

func fixture(_ name: String) -> String {
    (try? String(contentsOf: fixtures.appendingPathComponent(name), encoding: .utf8)) ?? ""
}

/// Where the window's `locate` says this Mac's binary is.
let localBinary = URL(fileURLWithPath: "/Users/someone/.local/bin/apogee")

/// Answers each read by its arguments, holds a command until released where
/// a test asks, and records every run -- and the binary it ran -- in order.
final class ScriptedRunner: CommandRunning, @unchecked Sendable {
    private struct State {
        var reads: [[String]: ReadOutcome] = [:]
        var commands: [[String]: CommandOutcome] = [:]
        var held: Set<[String]> = []
        var waiting: [[String]: [CheckedContinuation<Void, Never>]] = [:]
        var ran: [[String]] = []
        var binaries: [URL] = []
        var inputs: [[String]: Data] = [:]
    }

    private let state = Mutex(State())

    var ran: [[String]] { state.withLock { $0.ran } }
    var binaries: [URL] { state.withLock { $0.binaries } }
    /// What each command was handed on its standard input (GUI 10c: a key).
    var inputs: [[String]: Data] { state.withLock { $0.inputs } }

    /// How many times `arguments` ran.
    func count(_ arguments: [String]) -> Int { ran.filter { $0 == arguments }.count }

    func reading(_ arguments: [String], _ text: String) {
        state.withLock { $0.reads[arguments] = .document(ReadDocument(text: text)!) }
    }

    func refusing(_ arguments: [String], exit: Int32, stderr: String) {
        var tail = BoundedTail()
        tail.append(Data(stderr.utf8))
        state.withLock { $0.reads[arguments] = .failed(exit: ChildExit(reason: .exited, status: exit), stderrTail: tail) }
    }

    func answering(_ arguments: [String], _ outcome: CommandOutcome) {
        state.withLock { $0.commands[arguments] = outcome }
    }

    /// `arguments` waits, once run, until `release`.
    func hold(_ arguments: [String]) {
        state.withLock { _ = $0.held.insert(arguments) }
    }

    func release(_ arguments: [String]) {
        let waiting = state.withLock { state in
            state.held.remove(arguments)
            return state.waiting.removeValue(forKey: arguments) ?? []
        }
        waiting.forEach { $0.resume() }
    }

    func read(binary: URL, _ arguments: [String]) async -> ReadOutcome {
        let held = state.withLock {
            $0.ran.append(arguments)
            $0.binaries.append(binary)
            return $0.held.contains(arguments)
        }
        if held { await waitForRelease(arguments) }
        return state.withLock { $0.reads[arguments] ?? .couldNotStart("no scripted read for \(arguments)") }
    }

    /// Waits until `arguments` is released (GUI 10e: a read held as a command is).
    private func waitForRelease(_ arguments: [String]) async {
        await withCheckedContinuation { continuation in
            let resumeNow = state.withLock { state in
                guard state.held.contains(arguments) else { return true }
                state.waiting[arguments, default: []].append(continuation)
                return false
            }
            if resumeNow { continuation.resume() }
        }
    }

    func command(binary: URL, _ arguments: [String], input: Data?) async -> CommandOutcome {
        if let input { state.withLock { $0.inputs[arguments] = input } }
        return await command(binary: binary, arguments)
    }

    func command(binary: URL, _ arguments: [String]) async -> CommandOutcome {
        let held = state.withLock {
            $0.ran.append(arguments)
            $0.binaries.append(binary)
            return $0.held.contains(arguments)
        }
        if held {
            await withCheckedContinuation { continuation in
                let resumeNow = state.withLock { state in
                    guard state.held.contains(arguments) else { return true }
                    state.waiting[arguments, default: []].append(continuation)
                    return false
                }
                if resumeNow { continuation.resume() }
            }
        }
        return state.withLock { $0.commands[arguments] ?? .done(stdout: "") }
    }
}

@MainActor
func eventually(_ condition: @MainActor () -> Bool) async -> Bool {
    let deadline = ContinuousClock.now + .seconds(5)
    while !condition() {
        if ContinuousClock.now > deadline { return false }
        try? await Task.sleep(for: .milliseconds(10))
    }
    return true
}
