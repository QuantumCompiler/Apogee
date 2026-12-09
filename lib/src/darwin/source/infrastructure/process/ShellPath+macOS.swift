#if os(macOS)
import Foundation

/// The ask itself (GUI 7d: a platform file, by 8a's rule): the person's
/// login shell, run once a launch, exists on a Mac alone.
extension ShellPath {
    /// Asks the shell, the first time; every later call does nothing. Returns
    /// at once: the ask runs on a global queue -- never the main actor, and
    /// never Swift's cooperative pool, which a blocking wait must not hold --
    /// and is over by the deadline.
    public func begin() {
        let first = state.withLock { state -> Bool in
            defer { state.asked = true }
            return !state.asked
        }
        guard first else { return }
        DispatchQueue.global(qos: .userInitiated).async { [self] in
            let answer = ask()
            let waiters = state.withLock { state -> [CheckedContinuation<Resolution, Never>] in
                state.answer = answer
                defer { state.waiters = [] }
                return state.waiters
            }
            waiters.forEach { $0.resume(returning: answer) }
        }
    }

    // MARK: - The ask

    func ask() -> Resolution {
        let marker = Data("apogee-path-\(UUID().uuidString)".utf8)
        var environment = self.environment
        environment[Self.markerVariable] = String(decoding: marker, as: UTF8.self)
        let run = LoginShell(
            executable: shell, arguments: ["-ilc", Self.command], environment: environment, directory: home,
            deadline: deadline
        ).run { Self.between(marker, in: $0) != nil }
        return resolution(of: run, marker: marker)
    }

    /// What a run of the shell says: the `PATH` between the markers from a
    /// shell that exited cleanly, or the fallback and why.
    func resolution(of run: LoginShell.Run, marker: Data) -> Resolution {
        func fallingBack(_ reason: String) -> Resolution {
            Resolution(path: fallback.path, source: .fallback, shell: shell, reason: reason)
        }
        switch run.end {
        case .couldNotStart(let error):
            return fallingBack(error == ENOENT ? "isn't there" : "couldn't be started (\(String(cString: strerror(error))))")
        case .timedOut:
            return fallingBack("didn't answer within \(Self.said(deadline))")
        case .signalled(let signal):
            return fallingBack("was ended by signal \(signal)")
        case .exited(let status) where status != 0:
            return fallingBack("exited with status \(status)")
        case .exited:
            break
        }
        guard let answered = Self.between(marker, in: run.output) else {
            return fallingBack(run.overflowed ? "printed more than 1 MiB before its PATH" : "didn't print its PATH")
        }
        let path = String(decoding: answered, as: UTF8.self).trimmingCharacters(in: .newlines)
        guard !path.isEmpty else { return fallingBack("answered an empty PATH") }
        return Resolution(path: path, source: .shell, shell: shell)
    }
}
#endif
