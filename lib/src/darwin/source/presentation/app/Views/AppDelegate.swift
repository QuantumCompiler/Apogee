import AppKit
import os

/// The application's delegate: it holds the app's state, which the scenes
/// share, and holds ⌘Q until the sessions have ended. AppKit would otherwise
/// exit with the window's shutdown still in flight -- a session's child
/// orphaned, a private session's promised delete never run.
@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    /// What the quit did, in the system log (`log stream --predicate
    /// 'subsystem == "com.quantumcompiler.apogee"'`).
    private static let log = Logger(subsystem: "com.quantumcompiler.apogee", category: "quit")

    /// The app's state, made once, on first use.
    private(set) lazy var model: AppViewModel = {
        let model = AppViewModel(bundle: .main)
        model.termination.log = { line in Self.log.notice("\(line, privacy: .public)") }
        return model
    }()

    /// Each paired server's own window's composition, by its server's id
    /// (GUI 7a): made when its window opens, dropped when it closes.
    private var servers: [String: AppViewModel] = [:]

    /// The composition for server `id`'s own window -- its connection fixed,
    /// its window state in memory, the app's connections and registry
    /// shared -- or `nil` once the server is no longer paired.
    func serverWindow(_ id: String) -> AppViewModel? {
        if let made = servers[id] { return made }
        guard model.connections.server(id) != nil else { return nil }
        let made = AppViewModel(server: id, beside: model, bundle: .main)
        servers[id] = made
        return made
    }

    /// Server `id`'s window closed: its composition goes with it.
    func closed(_ id: String, _ window: AppViewModel) {
        if servers[id] === window { servers[id] = nil }
    }

    /// The app became active: whether this Mac serves is read again
    /// (GUI 10b), so a server set up at a prompt is offered.
    func applicationDidBecomeActive(_ notification: Notification) {
        Task { await model.becameActive() }
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        switch model.termination.ask(reply: { sender.reply(toApplicationShouldTerminate: $0) }) {
        case .now:
            return .terminateNow
        case .later:
            // The backstop: a run-loop timer fires in the modal-panel mode
            // AppKit waits in, even when the main queue -- and so the main
            // actor the shutdown runs on -- can't be drained.
            let backstop = Termination.backstop.components
            let timer = Timer(timeInterval: TimeInterval(backstop.seconds), repeats: false) { [weak self] _ in
                MainActor.assumeIsolated { self?.model.termination.giveUp() }
            }
            RunLoop.main.add(timer, forMode: .common)
            return .terminateLater
        }
    }
}
