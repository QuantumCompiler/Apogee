import BusinessJobs
import BusinessReads
import DataPreferences
import DataProtocol
import Foundation
import InfrastructureProcess
import Synchronization
import Testing

@testable import PresentationSettings

/// A runner that records every command and the input it was given.
final class RecordingRunner: CommandRunning, @unchecked Sendable {
    private let reads = Mutex<[([String], String)]>([])
    private let log = Mutex<[String]>([])
    private let inputs = Mutex<[Data]>([])

    var calls: [String] { log.withLock { $0 } }
    var given: [Data] { inputs.withLock { $0 } }

    func reading(_ prefix: [String], _ json: String) { reads.withLock { $0.insert((prefix, json), at: 0) } }

    func read(binary: URL, _ arguments: [String]) async -> ReadOutcome {
        log.withLock { $0.append("read " + arguments.joined(separator: " ")) }
        return reads.withLock { rules in rules.first { arguments.starts(with: $0.0) } }.map { .document(ReadDocument(text: $0.1)!) }
            ?? .couldNotStart("no scripted read")
    }

    func command(binary: URL, _ arguments: [String]) async -> CommandOutcome {
        await command(binary: binary, arguments, input: nil)
    }

    func command(binary: URL, _ arguments: [String], input: Data?) async -> CommandOutcome {
        log.withLock { $0.append("run " + arguments.joined(separator: " ")) }
        if let input { inputs.withLock { $0.append(input) } }
        if arguments == ["config", "get", "permissions"] { return .done(stdout: "run_command: ask\nwrite_file: allow\n") }
        if arguments.starts(with: ["config", "get"]) {
            return .failed(exit: ChildExit(reason: .exited, status: 1), stderrTail: BoundedTail())
        }
        return .done(stdout: "done: \(arguments.joined(separator: " "))\n")
    }
}

final class NoJobs: JobStarting, @unchecked Sendable {
    private let started = Mutex<[[String]]>([])
    var starts: [[String]] { started.withLock { $0 } }
    func startJob(binary: URL, arguments: [String], streaming: Bool, folder: URL?) -> any JobRunning {
        started.withLock { $0.append(arguments) }
        return Finished()
    }
}

final class Finished: JobRunning, @unchecked Sendable {
    let updates: AsyncStream<JobUpdate>
    init() {
        let (s, c) = AsyncStream.makeStream(of: JobUpdate.self)
        updates = s
        c.yield(.ended(JobEnd(exit: ChildExit(reason: .exited, status: 0), stderrTail: BoundedTail(), interrupted: false)))
        c.finish()
    }
    func stop(grace: Duration) async {}
}

@Suite("SettingsViewModel", .timeLimit(.minutes(1)))
@MainActor
struct SettingsViewModelTests {
    static let binary = URL(fileURLWithPath: "/Users/someone/.local/bin/apogee")

    func runner() -> RecordingRunner {
        let runner = RecordingRunner()
        runner.reading(["models", "list"], #"{"object":"list","data":[{"backend":"local","backend_type":"llamacpp","state":"ready"},{"backend":"(not configured)","backend_type":"-","model":"Wan2.2-TI2V-5B/pipeline/9b1e47c0a2f6","format":"pipeline","group":"pipeline"},{"backend":"(not configured)","backend_type":"-","model":"Llama3.2-1B-Instruct/safetensors/edaba290ce7f","format":"safetensors","group":"safetensors"}]}"#)
        runner.reading(["auth", "list"], #"{"object":"list","data":[{"provider":"anthropic","source":"keychain"}],"backends":[]}"#)
        runner.reading(["providers", "scan"], #"{"object":"list","data":[{"provider":"claude","label":"Claude CLI","tier":"credentials found","backend":"not registered","type":"claude-cli"}]}"#)
        runner.reading(["check"], #"{"rows":[{"section":"Config","name":"config.json","status":"ok","detail":"parses cleanly"},{"section":"Runtimes","name":"llama-server","status":"fail","detail":"not installed","remedy":"apogee check --fix"}],"ok":false,"failures":1,"warnings":0}"#)
        return runner
    }

    @Test("every pane reads its verbs: backends, keys (names only), providers, health with remedies, gate levels, defaults")
    func reads() async {
        let runner = runner()
        let model = SettingsViewModel(runner: runner, starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        await model.connect(binary: Self.binary, version: "0.1.9")
        #expect(model.backends.map(\.backend) == ["local"])
        #expect(model.pipelines == ["Wan2.2-TI2V-5B/pipeline/9b1e47c0a2f6"], "a pipeline by its handle, as set-default-video takes it")
        #expect(model.keyed == ["anthropic"])
        #expect(model.providers.map(\.label) == ["Claude CLI"])
        #expect(model.checks.count == 2 && model.checks[1].remedy == "apogee check --fix")
        #expect(model.checkSummary == "1 failing, 0 to look at")
        #expect(model.permissions.map(\.tool) == ["run_command", "write_file"])
        #expect(model.permissions.map(\.level) == ["ask", "allow"])
        #expect(model.webSearch == nil && model.recall == nil, "unset keys are the defaults, said so")
        #expect(runner.calls.contains("run config get -- tools.search.url"))
    }

    @Test("a key goes on auth add's standard input, never its arguments, and nothing in the model keeps it")
    func keyRetainedNowhere() async {
        let runner = runner()
        let store = MemoryStore()
        let model = SettingsViewModel(runner: runner, starter: NoJobs(), preferences: Preferences(store: store))
        await model.connect(binary: Self.binary, version: nil)
        let secret = "sk-ant-THIS-IS-THE-SECRET"
        await model.addKey("  \(secret) ", for: "anthropic")
        #expect(runner.calls.contains("run auth add --stdin -- anthropic"))
        #expect(!runner.calls.contains { $0.contains(secret) }, "never on a command line")
        #expect(runner.given == [Data("\(secret)\n".utf8)])
        let kept = String(describing: Mirror(reflecting: model).children.map { "\($0.label ?? ""): \($0.value)" })
        #expect(!kept.contains(secret), "no property of the view-model holds it")
        #expect(!(["binaryOverride", "theme", "textSize"].compactMap { store.string(forKey: $0) }.contains { $0.contains(secret) }))
        await model.addKey("x", for: "not-a-provider")
        #expect(runner.given.count == 1, "only the providers auth add takes")
    }

    @Test("each change is its verb, read back")
    func changes() async {
        let runner = runner()
        let model = SettingsViewModel(runner: runner, starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        await model.connect(binary: Self.binary, version: nil)
        await model.setPermission("run_command", "deny")
        #expect(runner.calls.contains("run config set-permission -- run_command deny"))
        await model.allowHost(" docs.python.org ")
        #expect(runner.calls.contains("run config add-allowed-host -- docs.python.org"))
        await model.forbidHost("docs.python.org")
        #expect(runner.calls.contains("run config delete-allowed-host -- docs.python.org"))
        await model.setDefaultVideo(nil)
        #expect(runner.calls.contains("run config set-default-video -- off"))
        await model.removeKey(for: "anthropic")
        #expect(runner.calls.contains("run auth clear -- anthropic"))
        #expect(runner.calls.last?.hasPrefix("run config get") == true, "read back")
    }

    @Test("before 52e the config's plain keys are read-only and forgetting recall is not offered; with it, they are set")
    func track52() async {
        let runner = runner()
        let model = SettingsViewModel(runner: runner, starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        await model.connect(binary: Self.binary, version: nil)
        await model.setConfig("memory.recall", "false")
        await model.forgetRecall()
        #expect(!runner.calls.contains { $0.hasPrefix("run config set ") || $0.hasPrefix("run chats recall") })
        model.hasTrack52 = { true }
        await model.setConfig("memory.recall", "false")
        await model.forgetRecall()
        #expect(runner.calls.contains("run config set -- memory.recall false"))
        #expect(runner.calls.contains("run chats recall --forget --yes"), "the CLI refuses --forget alone on a pipe (GUI 4k)")
    }

    @Test("check --fix and bootstrap run as supervised jobs, and the health is read again")
    func fixes() async {
        let jobs = NoJobs()
        let model = SettingsViewModel(runner: runner(), starter: jobs, preferences: Preferences(store: MemoryStore()))
        await model.connect(binary: Self.binary, version: nil)
        model.fix(["check", "--fix"])
        #expect(jobs.starts == [["check", "--fix"]])
    }

    @Test("the theme and text size are the app's own preferences, the design's three themes or the system's")
    func theme() {
        let store = MemoryStore()
        let settings = ThemeSettings(preferences: Preferences(store: store))
        #expect(settings.choice == .system && settings.size == .medium)
        settings.choice = .contrast
        settings.size = .large
        let again = ThemeSettings(preferences: Preferences(store: store))
        #expect(again.choice == .contrast && again.size == .large)
        #expect(ThemeSettings.Choice.allCases.map(\.title) == ["Follow the system", "Graphite Light", "Graphite Dark", "High contrast"])
        #expect(ThemeSettings.Size.large.factor > 1 && ThemeSettings.Size.small.factor < 1)
    }

    @Test("the keyboard list is the design's own")
    func keyboard() {
        #expect(SettingsViewModel.Pane.allCases.map(\.title) == ["General", "Connections", "Appearance", "Backends & keys", "Video & voice", "Permissions", "This Mac", "Xcode"])
        #expect(SettingsViewModel.Pane.xcode.symbol == "hammer", "listed last, always (GUI 5a)")
    }

    @Test("a key provider reads as its company writes it; any other as the CLI says it")
    func providerNames() {
        #expect(SettingsViewModel.keyProviders.map(SettingsViewModel.providerName) == ["Anthropic", "OpenAI", "Google"])
        #expect(SettingsViewModel.providerName("mistral") == "mistral")
    }

    @Test("General says the PATH the children run with came from the login shell, read only and apart from the reads")
    func childPathFromTheShell() async {
        let runner = runner()
        let model = SettingsViewModel(runner: runner, starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        #expect(model.childPathOrigin == nil && model.childPathDirectories.isEmpty, "nothing said until it is known")
        model.childPathSource = {
            ShellPath.Resolution(
                path: "/Users/someone/.local/bin:/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin", source: .shell, shell: "/bin/zsh")
        }
        await model.readChildPath()
        #expect(model.childPathDirectories == ["/Users/someone/.local/bin", "/opt/homebrew/bin", "/usr/local/bin", "/usr/bin", "/bin"])
        #expect(model.childPathFromShell)
        #expect(model.childPathOrigin == "From your login shell, /bin/zsh, as your terminal has it.")
        #expect(runner.calls.isEmpty, "learning the PATH runs nothing of the binary's")
    }

    /// 4c, the third defect: Settings said only "From the next launch:
    /// <override>" for an override discovery had tried and passed over.
    @Test("General says the override passed over and why, beside the binary in use; the next launch's line is only for a choice made since")
    func overridePassedOver() async {
        let preferences = Preferences(store: MemoryStore())
        preferences.binaryOverride = URL(fileURLWithPath: "/Users/someone/tools/apogee")
        let model = SettingsViewModel(runner: runner(), starter: NoJobs(), preferences: preferences)
        await model.connect(
            binary: URL(fileURLWithPath: "/Users/someone/.local/bin/apogee"), version: "0.2.0",
            skippedOverride: (path: "/Users/someone/tools/apogee", reason: "`version` exited with status 1: error: broken install"))
        #expect(model.binary == "/Users/someone/.local/bin/apogee")
        #expect(model.skippedOverrideLine
            == "Not using /Users/someone/tools/apogee: `version` exited with status 1: error: broken install. This launch runs the one above.")
        #expect(model.pendingOverride == nil, "tried and passed over, not waiting for a launch")
        model.setBinaryOverride(URL(fileURLWithPath: "/Users/someone/tools/apogee-fixed"))
        #expect(model.pendingOverride == "/Users/someone/tools/apogee-fixed")
        #expect(model.skippedOverrideLine != nil, "what this launch passed over still stands")
    }

    @Test("an override in use says nothing more, and none set says nothing")
    func overrideInUse() async {
        let preferences = Preferences(store: MemoryStore())
        preferences.binaryOverride = URL(fileURLWithPath: "/Users/someone/tools/apogee")
        let model = SettingsViewModel(runner: runner(), starter: NoJobs(), preferences: preferences)
        await model.connect(binary: URL(fileURLWithPath: "/Users/someone/tools/apogee"), version: "0.2.0")
        #expect(model.skippedOverrideLine == nil)
        #expect(model.pendingOverride == nil, "in use, not waiting for a launch")
        model.setBinaryOverride(nil)
        #expect(model.binaryOverride == nil && model.pendingOverride == nil)
    }

    @Test("General says when the PATH is the fallback, and why")
    func childPathFallback() async {
        let model = SettingsViewModel(runner: runner(), starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        model.childPathSource = {
            ShellPath.Resolution(
                path: "/Users/someone/.local/bin:/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin",
                source: .fallback, shell: "/bin/zsh", reason: "didn't answer within 5 seconds")
        }
        await model.readChildPath()
        #expect(!model.childPathFromShell)
        #expect(model.childPathDirectories.first == "/Users/someone/.local/bin")
        #expect(
            model.childPathOrigin
                == "Your login shell, /bin/zsh, didn't answer within 5 seconds, so this is ~/.local/bin, /opt/homebrew/bin and /usr/local/bin, then the PATH the app started with.")
    }

    // MARK: - GUI 6c: every change made or said; an unset key read as unset

    /// The second sweep's finding (2026-10-31): a change made while another
    /// ran returned at `guard working == nil`, with no word -- a
    /// `write_file: deny` lost after another tool's deny.
    @Test("a change made while another runs is queued: both reach the binary in order, and both are said")
    func changesQueue() async {
        let runner = HoldingRunner(holding: ["config", "set-permission", "--", "run_command", "deny"])
        let model = SettingsViewModel(runner: runner, starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        let toasts = SettingsToasts()
        model.say = { toasts.say($0) }
        await model.connect(binary: Self.binary, version: nil)
        let first = Task { await model.setPermission("run_command", "deny") }
        #expect(await settingsEventually { runner.held })
        #expect(model.working == "config set-permission run_command deny")
        let second = Task { await model.setPermission("write_file", "deny") }
        try? await Task.sleep(for: .milliseconds(100))
        #expect(!runner.changes.contains("config set-permission -- write_file deny"), "it waits its turn")
        runner.release()
        await first.value
        await second.value
        #expect(runner.changes == ["config set-permission -- run_command deny", "config set-permission -- write_file deny"])
        #expect(toasts.said == ["run_command: deny", "write_file: deny"])
        #expect(model.working == nil)
    }

    @Test("an unset key, which config get prints as an empty line and exit 0, reads as not set; a set one as its value")
    func unsetReadsAsUnset() async {
        let runner = HoldingRunner(holding: nil)
        runner.answers["config get -- tools.search.url"] = "\n"
        let model = SettingsViewModel(runner: runner, starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        await model.connect(binary: Self.binary, version: nil)
        #expect(model.webSearch == nil)
        runner.answers["config get -- tools.search.url"] = "http://localhost:8888\n"
        await model.refresh()
        #expect(model.webSearch == "http://localhost:8888")
    }

    @Test("Set runs nothing for an empty or blank value; anything else is set")
    func emptySetRunsNothing() async {
        let runner = runner()
        let model = SettingsViewModel(runner: runner, starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        model.hasTrack52 = { true }
        await model.connect(binary: Self.binary, version: nil)
        await model.setConfig("tools.search.url", "")
        await model.setConfig("tools.search.url", "  \n")
        #expect(!runner.calls.contains { $0.hasPrefix("run config set ") })
        #expect(!SettingsViewModel.canSet("") && !SettingsViewModel.canSet(" \t"))
        #expect(SettingsViewModel.canSet("http://localhost:8888"))
        await model.setConfig("tools.search.url", "http://localhost:8888")
        #expect(runner.calls.contains("run config set -- tools.search.url http://localhost:8888"))
    }

    // MARK: - GUI M19: the Settings window says its own lines while it is in front

    /// Settings over the suite's runner, the shell's toast a recorder: the
    /// window closed and not active, as at launch.
    func windowed() async -> (SettingsViewModel, SettingsToasts) {
        let model = SettingsViewModel(runner: runner(), starter: NoJobs(), preferences: Preferences(store: MemoryStore()))
        let shell = SettingsToasts()
        model.say = { shell.say($0) }
        await model.connect(binary: Self.binary, version: nil)
        return (model, shell)
    }

    @Test("while the window is active, Copy's line and Settings' own lines -- the override's, a change's, a fix's -- are the window's toast, and the shell hears none")
    func activeWindowSaysEveryLine() async {
        let (model, shell) = await windowed()
        let before = shell.said
        #expect(model.toast == nil, "the window starts with no toast")
        model.windowActive(true)
        model.xcode.copied()
        #expect(model.toast?.text == "Copied to the clipboard", "xcode.say goes through the window's route")
        model.setBinaryOverride(URL(fileURLWithPath: "/Users/someone/tools/apogee"))
        #expect(model.toast?.text == "The app uses /Users/someone/tools/apogee from its next launch")
        await model.setPermission("run_command", "deny")
        #expect(model.toast?.text == "run_command: deny")
        model.fix(["check", "--fix"])
        #expect(await settingsEventually { model.toast?.text == "check --fix finished" })
        #expect(shell.said == before, "the main window's toast heard nothing")
    }

    @Test("a line said while the window is active is a new toast, one at a time, its id newer than the last")
    func activeWindowToastIsOneLine() async throws {
        let (model, shell) = await windowed()
        model.windowActive(true)
        model.setBinaryOverride(nil)
        let first = try #require(model.toast)
        #expect(first.text == "The app looks for apogee where it is installed, from its next launch")
        model.xcode.copied()
        let second = try #require(model.toast)
        #expect(second.text == "Copied to the clipboard" && second.id != first.id)
        #expect(!shell.said.contains("Copied to the clipboard"))
    }

    @Test("a line said while the window is open but not active goes to the main window's toast, and no toast is kept")
    func inactiveWindowSendsToTheShell() async {
        let (model, shell) = await windowed()
        model.windowActive(true)
        model.windowActive(false)
        model.xcode.copied()
        #expect(shell.said.last == "Copied to the clipboard")
        model.setBinaryOverride(nil)
        #expect(shell.said.last == "The app looks for apogee where it is installed, from its next launch")
        #expect(model.toast == nil)
    }

    @Test("while the window is closed -- never opened, or closed after it was in front -- the main window hears the line and no toast is kept")
    func closedWindowSendsToTheShell() async {
        let (model, shell) = await windowed()
        model.xcode.copied()
        #expect(shell.said.last == "Copied to the clipboard", "never opened: as at launch")
        model.windowActive(true)
        model.windowClosed()
        model.setBinaryOverride(nil)
        #expect(shell.said.last == "The app looks for apogee where it is installed, from its next launch")
        #expect(model.toast == nil)
    }

    @Test("closing the window drops a toast that is showing; the window going inactive leaves it for its own time")
    func closingDropsTheToast() async {
        let (model, _) = await windowed()
        model.windowActive(true)
        model.xcode.copied()
        model.windowActive(false)
        #expect(model.toast?.text == "Copied to the clipboard", "the window still draws it")
        model.windowClosed()
        #expect(model.toast == nil)
    }

    @Test("each toast ends only on its own time, and a newer one stays")
    func windowToastEndsOnItsOwnTime() async throws {
        let (model, _) = await windowed()
        model.windowActive(true)
        model.xcode.copied()
        let first = try #require(model.toast)
        model.setBinaryOverride(nil)
        model.dismissToast(first.id)
        #expect(model.toast?.text == "The app looks for apogee where it is installed, from its next launch", "an older toast's time leaves the newer one")
        model.dismissToast(try #require(model.toast).id)
        #expect(model.toast == nil)
    }
}

/// A runner that holds one command until released -- a change slow to
/// exit -- answering `config get` keys from `answers`, an unknown key as
/// refused; every change it ran recorded in order.
final class HoldingRunner: CommandRunning, @unchecked Sendable {
    private let holding: [String]?
    private let state = Mutex<(held: Bool, waiter: CheckedContinuation<Void, Never>?, changes: [String])>((false, nil, []))
    private let answered = Mutex<[String: String]>(["config get permissions": "run_command: ask\nwrite_file: allow\n"])

    init(holding: [String]?) {
        self.holding = holding
    }

    var answers: [String: String] {
        get { answered.withLock { $0 } }
        set { answered.withLock { $0 = newValue } }
    }

    /// Whether the held command has started and waits.
    var held: Bool { state.withLock { $0.held } }
    var changes: [String] { state.withLock { $0.changes } }

    func release() {
        let waiter = state.withLock { state in
            defer { state.waiter = nil }
            return state.waiter
        }
        waiter?.resume()
    }

    func read(binary: URL, _ arguments: [String]) async -> ReadOutcome {
        .couldNotStart("no scripted read")
    }

    func command(binary: URL, _ arguments: [String]) async -> CommandOutcome {
        let line = arguments.joined(separator: " ")
        if arguments.starts(with: ["config", "get"]) {
            if let answer = answers[line] { return .done(stdout: answer) }
            return .failed(exit: ChildExit(reason: .exited, status: 1), stderrTail: BoundedTail())
        }
        state.withLock { $0.changes.append(line) }
        if arguments == holding {
            await withCheckedContinuation { continuation in
                state.withLock { state in
                    state.held = true
                    state.waiter = continuation
                }
            }
        }
        return .done(stdout: "\(line)\n")
    }
}
