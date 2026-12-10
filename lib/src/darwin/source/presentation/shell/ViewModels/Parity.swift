import Foundation

/// Where one of the CLI's top-level commands lives in the app (ADR 0003, the
/// parity law): every capability the CLI offers a person has a classified
/// place -- a screen, the console, or a carve-out with its reason.
public struct CommandPlace: Sendable, Equatable {
    public enum Kind: Sendable, Equatable {
        /// A screen of the app, named by the module that draws it.
        case screen(module: String)
        /// The console's: run there as typed (2b).
        case console
        /// A gap, named by the Jira key (`APG-<n>`) of the queued ticket that
        /// gives it its screen -- never "later".
        case queued(item: String)
        /// No place, on purpose: the console refuses it with this reason.
        case carvedOut(reason: String)
        /// A protocol other programs speak, never a person's page.
        case plumbing
    }

    public let command: String
    public let kind: Kind
    /// What the place covers, in a line.
    public let note: String
    /// What the command means while the app works against a server (GUI 7c).
    public let remote: RemoteMeaning

    public init(_ command: String, _ kind: Kind, _ note: String, remote: RemoteMeaning) {
        self.command = command
        self.kind = kind
        self.note = note
        self.remote = remote
    }
}

/// A command's meaning on a server (GUI 7c, ADR 0003's remote column): what
/// its place does while the app works against the person's own server.
public enum RemoteMeaning: Sendable, Equatable {
    /// It runs on the server, against the server's data.
    case onServer
    /// It runs on the server, and the named part happens on this device: an
    /// export saved here, the app's own version beside the server's.
    case onServerAndHere(here: String)
    /// Not offered on a server: the console refuses it with this reason,
    /// and its place says it.
    case notRemote(reason: String)
}

/// One row of the server's own command list (`GET /v1/harness/commands`,
/// the CLI's 59d and 62g), as `scripts/capture-server-fixture.sh` records
/// it: a leaf's words and its door.
public struct ServerCommandRow: Sendable, Equatable, Decodable {
    public let words: String
    /// `command`, `job`, `session`, `task`, `administer` or `refused`.
    public let door: String
    /// A flag form that raises its command to administering (`check --fix`).
    public let flag: String?

    public init(words: String, door: String, flag: String? = nil) {
        self.words = words
        self.door = door
        self.flag = flag
    }
}

/// A command the console refuses (ADR 0003), by the words it starts with --
/// a top-level command, or a command and its verb -- and the reason it says.
public struct Refusal: Sendable, Equatable {
    /// The command's words: `["reset"]`, `["agents", "edit"]`.
    public let words: [String]
    public let reason: String
    /// Refuses the command itself, never a verb under it (the CLI's 62a, its
    /// exec line's `exact`): bare `serve` serves and is refused, `serve
    /// status` asks and runs. The word right after `words` is a verb when
    /// the table classifies it; any other word there -- a flag included --
    /// is still refused.
    public let exact: Bool

    public init(_ words: String, _ reason: String, exact: Bool = false) {
        self.words = words.split(separator: " ").map(String.init)
        self.reason = reason
        self.exact = exact
    }

    /// Whether this refuses `path`, a command path past the root options.
    public func refuses(_ path: some Collection<String>) -> Bool {
        guard path.starts(with: words) else { return false }
        guard exact, let next = path.dropFirst(words.count).first else { return true }
        return ParityTable.place(of: (words + [next]).joined(separator: " ")) == nil
    }
}

/// THE table: every top-level command of `apogee`, today's truth -- the GUI's
/// analog of the CLI's `tui_parity.cpp`. A queued gap names its item, which
/// flips the row to its screen when it ships; a new CLI command fails the
/// app's suite until it is classified here. It is also the console's one
/// source of refusals, never a second list.
public enum ParityTable {
    public static let places: [CommandPlace] = [
        // --- screens: drawn in the app today ------------------------------------
        CommandPlace("chat", .screen(module: "PresentationSession"), "the session window: a conversation driven over machine mode, under a suite or none -- --suite at launch, and /suite or Suites' Switch the session to it relaunching it with --resume and --suite, as machine mode carries no suite", remote: .onServer),
        CommandPlace("chats", .screen(module: "PresentationSessions"), "Sessions: the saved conversations, renamed, deleted, resumed, their details (`chats info`), compacted when asked (`chats compact`), and what recall holds with Forget beside it (`chats recall`) -- and `chats show`, a resumed one's earlier turns drawn in the session window (PresentationSession)", remote: .onServer),
        CommandPlace("execute", .screen(module: "PresentationSessions"), "Sessions' execute door: a suite or bare, a project folder, orchestrate; /play in the session", remote: .onServer),
        CommandPlace("models", .screen(module: "PresentationModels"), "Models: the library, a model's details, the roles, downloads; and Suites' fit, each suite's footprint as models status --suite states it (PresentationSuites)", remote: .onServer),
        CommandPlace("config", .screen(module: "PresentationSettings"), "Settings' panes -- a vendor backend's server_tools consent shown beside it, read by config get; and Settings › Xcode, whether the xcode preset's server is in the config read by config get and removed by config delete-mcp-server -- Suites (PresentationSuites), a backend's adapters listed with their pins and edited by config set-backend --adapters (PresentationModels), and an MCP server removed by config delete-mcp-server (PresentationLibrary); and how clients connect, config get serve and config set serve.<key> read back in the Apogee Server window (PresentationServer, GUI 10b)", remote: .onServer),
        CommandPlace("version", .screen(module: "PresentationSettings"), "Settings › General, and the window's subtitle", remote: .onServerAndHere(here: "the app's own version, and this Mac's binary's where one is installed, beside the server's")),
        CommandPlace("tui", .screen(module: "PresentationShell"), "the window itself: the app is the full-screen shell's counterpart", remote: .notRemote(reason: "the terminal's full-screen shell runs at the server's own prompt, which the server refuses to a device -- this window is its counterpart on either connection")),
        CommandPlace("system", .screen(module: "PresentationMonitor"), "the system monitor overlay", remote: .onServer),
        CommandPlace("check", .screen(module: "PresentationSettings"), "Settings › Backends & keys: health, with each failing row's remedy; and Settings › Xcode: every row of its Xcode section, ok rows included", remote: .onServer),
        CommandPlace("providers", .screen(module: "PresentationSettings"), "Settings › Backends & keys: the providers on this machine, one scanned provider registered from its row as the TUI's r writes it (config add-backend, asked first)", remote: .onServer),
        CommandPlace("graph", .screen(module: "PresentationGraph"), "Code graph, and a collection's prose graph: its communities, report and decisions; exported to a file the person picks (graph export html|graphml|mermaid), its report saved the same way (graph report --out), deduped dry run first (graph dedupe) and deleted (graph delete), each asked", remote: .onServerAndHere(here: "an export and the report saved on this device, from the document the server returns")),
        CommandPlace("task", .screen(module: "PresentationTasks"), "Tasks, recipes in the new-task sheet", remote: .onServer),
        CommandPlace("auth", .screen(module: "PresentationSettings"), "Settings › Backends & keys: keys added on stdin, kept nowhere", remote: .onServer),
        CommandPlace("video", .screen(module: "PresentationVideo"), "Video: clips, and compositions (PresentationCompose)", remote: .onServerAndHere(here: "a clip generated or composed on the server; its files stay there until the server lists its media")),
        CommandPlace("voice", .screen(module: "PresentationVoice"), "Voice: speeches, say, playback by the timings", remote: .onServerAndHere(here: "a speech said on the server; its file stays there until the server lists its media")),
        CommandPlace("bootstrap", .screen(module: "PresentationSettings"), "Settings › Backends & keys: install runtimes and register providers", remote: .onServer),
        CommandPlace("knowledge", .screen(module: "PresentationKnowledge"), "Knowledge › Records: list, ask, capture, link, move, delete, export, and a record's raw conversation as knowledge info --raw prints it", remote: .onServer),
        CommandPlace("embed", .screen(module: "PresentationKnowledge"), "Knowledge › Collections: list, health, search, ingest, delete", remote: .onServer),
        CommandPlace("train", .screen(module: "PresentationTraining"), "Training › Runs, Pipelines, Cycle and Regimes: runs launched, gated, promoted -- merged, or the adapter alone (--adapter, gated on a quantized base by --suite and --judge) -- and rolled back; the named pipelines listed with their stage plans (train pipeline list|show), run, resumed and watched stage by stage (train pipeline run|resume|status); the cycle's state, one pass run, halted and resumed (train cycle run|status|halt|resume) -- its schedule the person's own, launchd or cron", remote: .onServer),
        CommandPlace("datasets", .screen(module: "PresentationTraining"), "Training › Datasets: create, pull from Hugging Face, synthesize, prepare, delete; the kits", remote: .onServer),
        CommandPlace("agents", .screen(module: "PresentationLibrary"), "Library › Agents: list, create, delete, the person's own files edited in place", remote: .onServer),
        CommandPlace("mcp", .screen(module: "PresentationLibrary"), "Library › MCP servers: connect state, presets registered, enable, disable, a tool tried, a server removed (config delete-mcp-server, asked first); and Settings › Xcode (PresentationSettings): the xcode preset from mcp presets, registered by mcp create --from xcode -- never mcp list or mcp test, which connect and would raise Xcode's approval", remote: .onServer),
        CommandPlace("symphonies", .screen(module: "PresentationLibrary"), "Library › Symphonies: the catalog, a play supervised, own spec files edited and checked", remote: .onServer),
        CommandPlace("review", .screen(module: "PresentationReview"), "Review, ⇧⌘R: a merge request dry run first, posted on consent; targets and sweeps; the skills", remote: .onServer),
        // --- gaps: each named by its queued item (none since 2g) ------------------
        // --- the console's: run there as typed ----------------------------------
        CommandPlace("analyze", .console, "a one-shot agent workflow over an input", remote: .onServer),
        CommandPlace("complete", .console, "a one-shot completion for scripts; a session is the conversation's place", remote: .notRemote(reason: "a one-shot completion is a session on a server -- ask it in a session")),
        CommandPlace("devices", .screen(module: "PresentationServer"), "Apogee Server › Devices (GUI 10d): the devices paired to this Mac's server (the CLI's 59a) and their apps, revoke asked first, the mark that lets a device administer (the CLI's 62g) turned on asked first, rename, and pending with its cancel (the CLI's 62h); pair runs only in the window's pairing sheet, its code shown there and nowhere else, polled by devices pending until it is redeemed or ends -- at the console pair stays refused", remote: .onServer),
        CommandPlace("apps", .screen(module: "PresentationServer"), "Apogee Server › Apps (GUI 10d): the apps paired to this Mac's server, each with its scope in plain words and what it asks for beyond it (the CLI's 59f), the scope edited item by item, Grant giving what it asked for, rename (the CLI's 62h) and revoke asked first; pair is refused -- its code or token is a live credential, said once at a prompt", remote: .onServer),
        CommandPlace("audit", .screen(module: "PresentationServer"), "Apogee Server › Audit (GUI 10e): who changed, approved or used what on this install and its server (the CLI's 62f), newest first, filtered by who (audit list --actor) and by kind (--door), read-only -- names and outcomes, never contents; the console still runs audit list as typed", remote: .onServer),
        CommandPlace("people", .screen(module: "PresentationServer"), "Apogee Server › People (GUI 10c): the owner and members this Mac's server serves (the CLI's 63a) with this period's use, a member's page -- access part by part, standing answers (63d), devices and apps with what an app holds beyond their access, the household key and its limit (63c), use by backend, what is kept as counts (63f) and the task limits (63e) -- add and access previewed by --dry-run (63h) before they write, rename, remove asked first naming what it revokes, and a device paired --for them in 10d's sheet; metadata only, never contents; the console still runs people as typed", remote: .onServer),
        CommandPlace("usage", .screen(module: "PresentationServer"), "Apogee Server › People (GUI 10c): each person's use this period on the list, a member's by backend over a day, a week or a month on their page, against their limit, billed marked (the CLI's 63c), and Activity's billed marks -- read-only, names and counts, never contents; the console still runs usage as typed", remote: .onServer),
        // --- carved out: no place, refused with the reason ----------------------
        CommandPlace("serve", .carvedOut(reason: "a daemon the app would orphan when it quits -- run it at a prompt, or under a service manager"), "a server deployment's daemon, refused bare -- its verbs below are the Apogee Server window's (GUI 10b), launchd's child under the service, so nothing is orphaned", remote: .notRemote(reason: "it is the server -- a device talks to it, never starts another; run it at the server's own prompt")),
        CommandPlace("acp", .carvedOut(reason: "speaks the Agent Client Protocol to the agent host that starts it over its own stdio, such as Xcode, and the app never starts it -- the fields Xcode's Add an Agent takes are in Settings › Xcode, and print at a prompt (apogee acp registration)"), "the agent an ACP host such as Xcode runs over its own stdio (GUI 5a): its registration, acp registration, read for Settings › Xcode (PresentationSettings) and refused here with it", remote: .notRemote(reason: "an agent host on this Mac, such as Xcode, spawns it over its own stdio -- never over a connection")),
        CommandPlace("reset", .carvedOut(reason: "deletes the data directory the running app stands on -- run it at a prompt, with the app closed"), "resets the data directory to a fresh install", remote: .notRemote(reason: "deletes the data directory the server stands on -- run it at the server's own prompt, with the server stopped")),
        CommandPlace("uninstall", .carvedOut(reason: "removes Apogee and the data directory the app drives -- the app never uninstalls the binary it runs; run it at a prompt, with the app closed"), "removes Apogee and its data directory", remote: .notRemote(reason: "removes Apogee and the data directory the server stands on -- run it at the server's own prompt, with the server stopped")),
        CommandPlace("update", .carvedOut(reason: "replaces the binary the app runs and repairs the install it stands on -- the app never updates the binary it runs; run it at a prompt, with the app closed"), "brings the installed binary to the latest release (the CLI's 64a)", remote: .notRemote(reason: "replaces the binary the server is -- run it at the server's own prompt, with the server stopped")),
        // --- verb rows: a family split by verb (GUI 10b), refused bare ----------
        // Each is "<family> <verb>", held to Fixtures/command-verbs.txt; the
        // family's own row stays above, its carve-out refused exactly.
        CommandPlace("serve status", .screen(module: "PresentationServer"), "Apogee Server › Server: whether the server runs, where, who may connect, what it serves, and a change waiting for a restart (the CLI's 62a, with 62b's drift)", remote: .notRemote(reason: "this Mac's own server, administered in the Apogee Server window on the Mac that serves -- run it at the server's own prompt")),
        CommandPlace("serve reload", .screen(module: "PresentationServer"), "Apogee Server › Server's Reload: what applied, what needs a restart, what a flag holds (the CLI's 62b)", remote: .notRemote(reason: "this Mac's own server, reloaded from the Apogee Server window on the Mac that serves -- run it at the server's own prompt")),
        CommandPlace("serve service", .screen(module: "PresentationServer"), "Apogee Server › Server's background service: install, start, stop, restart and remove, Stop, Restart and Remove asked first (the CLI's 62d) -- launchd's child, so quitting the app leaves it running", remote: .notRemote(reason: "this Mac's own launchd service, run from the Apogee Server window on the Mac that serves -- run it at the server's own prompt")),
        CommandPlace("serve activity", .screen(module: "PresentationServer"), "Apogee Server › Activity (GUI 10e): who is connected to this Mac's running server and what each credential is running and has used (the CLI's 62e), read every two seconds while shown -- metadata only, with the honesty line; and the count Stop, Restart and Remove name", remote: .notRemote(reason: "this Mac's own server's activity, the Apogee Server window's on the Mac that serves -- run it at the server's own prompt")),
        // --- plumbing: protocols, not pages -------------------------------------
        CommandPlace("__complete", .plumbing, "the completion protocol the console's Tab asks", remote: .onServer),
        CommandPlace("__mcp-tools", .plumbing, "the MCP stdio server a client spawns", remote: .notRemote(reason: "an MCP stdio server a client spawns on its own machine")),
        CommandPlace("__capabilities", .plumbing, "what a caller may use, as one document (the CLI's 59g) -- served to paired devices and apps, never a page", remote: .notRemote(reason: "the server answers it as its own route, /v1/harness/capabilities, never as a command")),
        CommandPlace("__device-tools", .plumbing, "this Mac's files and shell offered to a session on a paired server (the CLI's 60b): run by the app as a pipe child for a granted folder, never a person's command or a page (GUI 7b)", remote: .notRemote(reason: "this Mac's own files and shell, run here as a pipe child for a server session (GUI 7b)")),
        CommandPlace("__machine-schema", .plumbing, "the machine protocol's JSON Schema: read by the app at launch, and again when the binary changes, for what the binary can do -- never a page", remote: .onServer),
    ]

    /// Every command the console refuses, by its words -- the set the CLI's
    /// exec line refuses (`tui_parity.cpp`'s `kRefusals`, ADR 0010), each in
    /// the app's own words (GUI 4g):
    /// - the doors the app already is (`chat`, `execute`, `tui`): a child on
    ///   the console's closed stdin would read nothing and end, so each names
    ///   where the app opens it;
    /// - the `$EDITOR` verbs, which need a terminal the console has none of;
    /// - the carve-outs, by their rows' reasons.
    public static let refusals: [Refusal] = [
        // The doors: the app already is what they open.
        Refusal("chat", "a conversation is a session in the app -- start one with New session (⌘N), or reopen one from Sessions"),
        Refusal("execute", "an execute session is a session in the app -- open one with New execute session (⌥⌘N)"),
        Refusal("tui", "the app is the full-screen shell's counterpart already -- run it at a prompt for the terminal's own"),
        // The `$EDITOR` wall: the editor needs a terminal.
        Refusal("agents edit", "opens your $EDITOR, which needs a terminal the console doesn't have -- run it at a prompt"),
        Refusal("symphonies edit", "opens your $EDITOR, which needs a terminal the console doesn't have -- run it at a prompt"),
        // A live credential (the CLI's 59a, 59f): said once at a prompt the
        // person sees, never into the console's scrollback.
        Refusal("devices pair", "mints a live pairing code, said once -- run it at the server's own prompt"),
        Refusal("apps pair", "mints a live pairing code or an app's token, said once -- run it at the server's own prompt"),
    ] + places.compactMap { place -> Refusal? in
        // The carve-outs: each refused by its row's reason.
        // The carve-outs: each refused by its row's reason -- exactly, a
        // family split by verb (bare `serve`, its verbs run).
        guard !place.isVerb, case .carvedOut(let reason) = place.kind else { return nil }
        return Refusal(place.command, reason, exact: places.contains { $0.isVerb && $0.family == place.command })
    }

    /// The verbs refused on a server whose command runs there otherwise (GUI
    /// 7c): adding a key, which the server takes from its own prompt alone.
    public static let remoteVerbRefusals: [Refusal] = [
        Refusal("auth add", "a key is added at the server itself -- run apogee auth add at its own prompt"),
    ]

    /// Every command the console refuses while it works against a server
    /// (GUI 7c): the commands not offered there, by the remote column's
    /// reasons -- the carve-outs among them, their reasons naming the server
    /// -- and the verbs refused there; then the doors, the `$EDITOR` verbs
    /// and the pairing codes, as on this Mac.
    public static let remoteRefusals: [Refusal] =
        places.compactMap { place -> Refusal? in
            guard !place.isVerb, !place.command.hasPrefix("__"), case .notRemote(let reason) = place.remote else { return nil }
            return Refusal(place.command, reason)
        } + remoteVerbRefusals
        + refusals.filter { refusal in
            guard let first = refusal.words.first, case .carvedOut = place(of: first)?.kind else { return true }
            return false
        }

    /// The refusal for a command path on the connection in use: the remote
    /// column's on a server, the table's on this Mac.
    public static func refusal(of path: some Collection<String>, onServer: Bool) -> Refusal? {
        guard onServer else { return refusal(of: path) }
        return remoteRefusals.first { $0.refuses(path) }
    }

    /// What breaks the remote column's law over the server's own command
    /// list (GUI 7c): a family the server lists with no place here, and a
    /// command said to run on a server whose every verb the server refuses.
    /// An empty list would pass vacuously.
    public static func remoteViolations(server rows: [ServerCommandRow]) -> [String] {
        guard !rows.isEmpty else { return ["no server commands -- the law would pass vacuously"] }
        var families: [String: [ServerCommandRow]] = [:]
        var order: [String] = []
        for row in rows where row.flag == nil {
            let family = String(row.words.split(separator: " ").first ?? "")
            if families[family] == nil { order.append(family) }
            families[family, default: []].append(row)
        }
        var found: [String] = []
        for family in order {
            guard let place = place(of: family) else {
                // The CLI's hidden helpers it never lists to a person.
                if !family.hasPrefix("__") {
                    found.append("the server runs '\(family)', which has no place in the app -- classify it (ADR 0003)")
                }
                continue
            }
            if case .notRemote = place.remote { continue }
            if families[family, default: []].allSatisfy({ $0.door == "refused" }) {
                found.append("'\(family)' is said to run on a server, but the server refuses every verb of it")
            }
        }
        return found
    }

    /// The place of a command word, if it has one.
    public static func place(of command: String) -> CommandPlace? {
        places.first { $0.command == command }
    }

    /// The refusal for a command path -- the command's own words, past any
    /// root option, as the binary reads them -- when it starts with refused
    /// words: `["agents", "edit", "reviewer"]` is refused as `agents edit`,
    /// `["agents", "list"]` is not.
    public static func refusal(of path: some Collection<String>) -> Refusal? {
        refusals.first { $0.refuses(path) }
    }

    /// What breaks the law over the binary's own command words: a word with
    /// no place, a classified command the binary no longer has (plumbing
    /// aside -- completion never lists it), a command classified twice, a
    /// refusal of a command the binary no longer has or with no reason, and
    /// an empty word list, which would pass vacuously.
    public static func violations(words: [String]) -> [String] {
        violations(words: words, refusals: refusals)
    }

    /// The same law over `refusals` in place of the table's: how a planted
    /// refusal is shown to be named.
    static func violations(words: [String], refusals: [Refusal]) -> [String] {
        guard !words.isEmpty else { return ["no command words -- the law would pass vacuously"] }
        var found: [String] = []
        for word in words where place(of: word) == nil {
            found.append("'\(word)' has no place in the app -- classify it (ADR 0003)")
        }
        for place in places where !place.isVerb && place.kind != .plumbing && !words.contains(place.command) {
            found.append("'\(place.command)' is classified, but the binary no longer has it")
        }
        var seen: Set<String> = []
        for place in places where !seen.insert(place.command).inserted {
            found.append("'\(place.command)' is classified twice")
        }
        for refusal in refusals {
            let said = refusal.words.joined(separator: " ")
            if refusal.words.first.map(words.contains) != true {
                found.append("the console refuses '\(said)', which the binary no longer has")
            }
            if refusal.reason.isEmpty {
                found.append("the console refuses '\(said)' with no reason")
            }
        }
        return found
    }

    /// The families split by verb: each a top-level command with verb rows.
    public static var splitFamilies: [String] {
        var seen: [String] = []
        for place in places where place.isVerb && !seen.contains(place.family) { seen.append(place.family) }
        return seen
    }

    /// What breaks the law over the binary's own verbs of each family split
    /// by verb (GUI 10b), `verbs` as `<family> <verb>` lines: a verb with no
    /// row -- an exact refusal would refuse it, so every verb is classified
    /// -- a verb row the binary no longer has, and a split family with no
    /// verbs recorded, which would pass vacuously.
    public static func violations(verbs: [String]) -> [String] {
        var found: [String] = []
        let unrecorded = splitFamilies.filter { family in !verbs.contains { $0.hasPrefix(family + " ") } }
        for family in unrecorded {
            found.append("no verbs of '\(family)' -- the law would pass vacuously")
        }
        for line in verbs {
            let family = String(line.split(separator: " ").first ?? "")
            guard splitFamilies.contains(family), place(of: line) == nil else { continue }
            found.append("'\(line)' has no place in the app -- classify it (ADR 0003)")
        }
        for place in places where place.isVerb && !unrecorded.contains(place.family) && !verbs.contains(place.command) {
            found.append("'\(place.command)' is classified, but the binary no longer has it")
        }
        return found
    }
}

extension CommandPlace {
    /// Whether this is a verb row -- `serve status` -- of a family split by verb.
    public var isVerb: Bool { command.contains(" ") }
    /// The top-level command it belongs to.
    public var family: String { String(command.split(separator: " ").first ?? "") }
}
