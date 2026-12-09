import BusinessConnections
import BusinessDevice
import BusinessJobs
import BusinessReads
import BusinessSession
import DataConnections
import DataDiscovery
import DataPreferences
import Foundation
import InfrastructureConnection
import InfrastructureKeychain
import InfrastructureProcess
import Observation
import PresentationCompose
import PresentationGraph
import PresentationKnowledge
import PresentationLibrary
import PresentationReview
import PresentationServer
import PresentationTraining
import PresentationModels
import PresentationConsole
import PresentationMonitor
import PresentationSessions
import PresentationSettings
import PresentationShell
import PresentationSuites
import PresentationTasks
import PresentationVideo
import PresentationVoice

/// The application's state: its name, the build it is, the window around its
/// screens, and the session library.
///
/// SwiftUI-free (ADR 0002): it reads the bundle's information dictionary as a
/// plain value, and builds the view-models over the client core and the app's
/// preferences -- the composition the views bind to, never reach past.
@MainActor
@Observable
final class AppViewModel {
    /// The CLI's install channel this build drives (GUI M18): the bundle's
    /// `ApogeeChannel`, read here once and handed down -- nothing below the
    /// composition root reads a build setting (ADR 0001).
    let channel: InstallChannel
    /// The build's name: "Apogee Dev" on the dev channel, so a development
    /// build is never taken for the installed app.
    let name: String
    /// The window's name: the build's, and the server's while one is in use
    /// (GUI 7a) -- "Apogee — studio.local".
    var title: String { serverName.map { "\(name) — \($0)" } ?? name }
    /// The paired servers, the one in use, and the way to each (GUI 7a).
    let connections: Connections
    /// A server's own window's connection, fixed (New Window); `nil` in the
    /// main window, which follows the one in use.
    let fixed: ActiveConnection?
    /// The server this window works over, by name; `nil` on This Mac.
    private(set) var serverName: String?
    /// Whether the server in use did not answer the last time it was asked.
    private(set) var unreachable = false
    /// Settings › Connections.
    let connectionsSettings: ConnectionsSettings
    let versionLine: String
    /// Where every session is opened: the client on the build's channel,
    /// unless a test hands in its own.
    let starter: any ChatStarting
    /// The folders this Mac offers its paired servers (GUI 7b): one book for
    /// every window, so a Revoke reaches every session holding the grant.
    let grants: DeviceGrantBook
    let shell: ShellViewModel
    let sessions: SessionLibraryViewModel
    let models: ModelsViewModel
    let store: StoreViewModel
    let downloads: DownloadsViewModel
    let tasks: TasksViewModel
    let monitor: MonitorViewModel
    let console: ConsoleViewModel
    let suites: SuitesViewModel
    let graph: GraphViewModel
    let records: RecordsViewModel
    let collections: CollectionsViewModel
    let training: TrainingViewModel
    let agents: AgentsViewModel
    let symphonies: SymphoniesViewModel
    let mcp: MCPViewModel
    let review: ReviewViewModel
    let video: VideoViewModel
    let compose: ComposeViewModel
    let voice: VoiceViewModel
    let settings: SettingsViewModel
    /// ⌘Q, held until the session library has ended its child and kept its
    /// private fallback's promise, and the running jobs have been stopped:
    /// what the app delegate asks.
    let termination: Termination
    /// Every child the app runs -- each supervised job's and the session's --
    /// as their supervisors list them: what the monitor shows, and what quit
    /// stops (4c).
    let children: ChildRegistry
    /// The place changes, applied one after another (GUI 6b).
    let placeChanges: PlaceChanges
    /// The Apogee Server window (GUI 10b): offered on the Mac that serves,
    /// over a runner of its own on this Mac's process spawner -- never the
    /// router, so it drives this Mac's binary whichever connection is in use.
    let server: ServerWindowViewModel
    /// Whether the launch's reads are done: the offer is read again on the
    /// app's becoming active only after them.
    private var launched = false
    /// This Mac's binary as the server window last found it while the
    /// harness works over a server, with its file's fingerprint.
    private var localFound: (binary: LocalBinary, fingerprint: BinaryFingerprint?)?

    /// The composition. `children` is where every job and session the app
    /// starts is listed; `home` holds the media places' folders. A test hands
    /// in its own of each.
    init(
        info: [String: Any]?, preferences: Preferences, starter: (any ChatStarting)? = nil,
        runner: (any CommandRunning)? = nil, jobs: (any JobStarting)? = nil, children: ChildRegistry = .app,
        home: URL = FileManager.default.homeDirectoryForCurrentUser, connections: Connections? = nil,
        fixed: ActiveConnection? = nil, grants: DeviceGrantBook? = nil, serverRunner: (any CommandRunning)? = nil
    ) {
        let version = (info?["CFBundleShortVersionString"] as? String).flatMap { $0.isEmpty ? nil : $0 }
        // Only scripts/build.sh stamps the version; a build from Xcode leaves
        // it empty.
        versionLine = version.map { "Version \($0)" } ?? "Development build"
        let channel = InstallChannel(bundleValue: info?["ApogeeChannel"])
        self.channel = channel
        name = channel == .dev ? "Apogee Dev" : "Apogee"
        // The app's connections (GUI 7a): each server's token and pin in the
        // Keychain under the bundle's own service -- a dev build's apart from
        // the installed app's -- and no transport made until a server is
        // reached.
        let connections =
            connections
            ?? Connections(
                channel: channel, store: ConnectionsStore(preferences: preferences),
                credentials: KeychainStore(service: ((info?["CFBundleIdentifier"] as? String) ?? "com.quantumcompiler.apogee") + ".servers"),
                transport: { URLSessionTransport() })
        self.connections = connections
        self.fixed = fixed
        // Every child any place starts goes through the router: a file to
        // this Mac's process, a server's handle over its connection.
        let router = connections.router(local: ProcessSpawner())
        let connection: @Sendable () -> ActiveConnection = { fixed ?? connections.active }
        let base =
            starter
            ?? ApogeeClient(
                identity: ClientIdentity(name: "Apogee", version: version ?? "development"), spawner: router,
                binaryOverride: { [preferences] in preferences.binaryOverride },
                home: home, children: children, channel: channel,
                locate: { local in await connections.locate(connection(), local: local) })
        // A session on a paired server offers this Mac's files once the
        // person grants its folder (GUI 7b), through this Mac's own apogee on
        // the build's channel -- never the server's; a local session is
        // handed on as it opened.
        let grants = grants ?? DeviceGrantBook(preferences: preferences)
        self.grants = grants
        let starter = DeviceToolHost(
            base: base, book: grants, spawner: ProcessSpawner(),
            server: { binary in
                ConnectionHandle.serverID(of: binary).flatMap { connections.server($0) }.map {
                    DeviceServer(id: $0.id, name: $0.name, device: $0.device)
                }
            },
            locateLocal: { [preferences, home, channel] in
                await BinaryDiscovery(spawner: ProcessSpawner(), home: home).locate(
                    override: preferences.binaryOverride, channel: channel)
            },
            home: home, apogeeHomes: [home.appending(path: ".apogee"), home.appending(path: ".apogee-dev")],
            registry: children)
        self.starter = starter
        let reads: any CommandRunning = runner ?? ReadRunner(spawner: router)
        let runner: (any CommandRunning)? = reads
        // One starter for every place, so every run any of them starts is
        // listed with the session's child, in one registry.
        let jobs = jobs ?? JobStarter(spawner: router, folder: nil, registry: children)
        let shell = ShellViewModel(preferences: preferences)
        let sessions = SessionLibraryViewModel(
            starter: starter, runner: runner ?? ReadRunner(), preferences: preferences, jobs: jobs)
        let models = ModelsViewModel(runner: runner ?? ReadRunner())
        let store = StoreViewModel(runner: runner ?? ReadRunner())
        let downloads = DownloadsViewModel(starter: jobs)
        downloads.streams = { [weak sessions] in sessions?.streamsJobs ?? false }
        downloads.reader = runner ?? ReadRunner()
        // Show the weights: the set a store job made, open under Stored weights.
        downloads.showWeights = { [weak models, weak store] name in
            models?.tab = .store
            Task {
                await store?.refresh()
                let handle = name.contains("/") ? name : store?.handle(forBackend: name) ?? name
                await store?.select(handle)
            }
        }
        // The store's long runs, started from Stored weights, followed on Jobs.
        store.startConvert = { [weak models, weak downloads] form in
            downloads?.convert(form)
            models?.tab = .jobs
        }
        store.startQuantize = { [weak models, weak downloads] form in
            downloads?.quantize(form)
            models?.tab = .jobs
        }
        store.startCheck = { [weak models, weak downloads] name in
            downloads?.check(name)
            models?.tab = .jobs
        }
        models.checkFiles = { [weak models, weak downloads] name in
            downloads?.check(name)
            models?.tab = .jobs
        }
        downloads.finished = { [weak models, weak store] in
            Task {
                await models?.refresh()
                await store?.refresh()
            }
        }
        let tasks = TasksViewModel(runner: runner ?? ReadRunner(), starter: jobs)
        tasks.say = { [weak shell] text in shell?.say(text) }
        let console = ConsoleViewModel(runner: runner ?? ReadRunner(), starter: jobs)
        let monitor = MonitorViewModel(runner: runner ?? ReadRunner())
        // The registry, never a screen's own list: whatever any place runs
        // is seen, the session's child first when it started first.
        // A child on a server has no pid here: listed, its memory the
        // server's to say (GUI 7c).
        monitor.liveChildren = { children.children.map { ($0.label, $0.processIdentifier) } }
        let suites = SuitesViewModel(runner: runner ?? ReadRunner())
        suites.say = { [weak shell] text in shell?.say(text) }
        let graph = GraphViewModel(runner: runner ?? ReadRunner(), starter: jobs)
        graph.say = { [weak shell] text in shell?.say(text) }
        let records = RecordsViewModel(runner: runner ?? ReadRunner(), starter: jobs)
        records.say = { [weak shell] text in shell?.say(text) }
        // Whether Dedupe… and a record's raw conversation are asked as the
        // documents the CLI's M31 gave them: the vocabulary read at launch
        // says (GUI M15).
        graph.vocabulary = { [weak sessions] in sessions?.vocabulary }
        records.vocabulary = { [weak sessions] in sessions?.vocabulary }
        let collections = CollectionsViewModel(runner: runner ?? ReadRunner(), starter: jobs)
        collections.say = { [weak shell] text in shell?.say(text) }
        let training = TrainingViewModel(runner: runner ?? ReadRunner(), starter: jobs)
        training.say = { [weak shell] text in shell?.say(text) }
        // Whether a halt taken during a pass is kept and the pull streams
        // (the CLI's M30): the vocabulary read at launch says (GUI M14).
        training.vocabulary = { [weak sessions] in sessions?.vocabulary }
        let agents = AgentsViewModel(runner: runner ?? ReadRunner())
        agents.say = { [weak shell] text in shell?.say(text) }
        let symphonies = SymphoniesViewModel(runner: runner ?? ReadRunner(), starter: jobs)
        symphonies.say = { [weak shell] text in shell?.say(text) }
        let mcp = MCPViewModel(runner: runner ?? ReadRunner())
        mcp.say = { [weak shell] text in shell?.say(text) }
        let review = ReviewViewModel(runner: runner ?? ReadRunner(), starter: jobs)
        review.say = { [weak shell] text in shell?.say(text) }
        let video = VideoViewModel(starter: jobs, preferences: preferences, home: home)
        video.say = { [weak shell] text in shell?.say(text) }
        video.streams = { [weak sessions] in sessions?.streamsJobs ?? false }
        // The store's video models and the default, for the sheet's engine (3b).
        video.reader = runner ?? ReadRunner()
        let compose = ComposeViewModel(starter: jobs)
        compose.say = { [weak shell] text in shell?.say(text) }
        compose.streams = { [weak sessions] in sessions?.streamsJobs ?? false }
        compose.plansAlone = { [weak sessions] in sessions?.hasTrack52 ?? false }
        compose.folders = { [weak video] in video?.folders ?? [] }
        // The store's voice models and check's captions row, for the sheet (4f).
        compose.reader = runner ?? ReadRunner()
        let voice = VoiceViewModel(runner: runner ?? ReadRunner(), starter: jobs, preferences: preferences, home: home)
        voice.say = { [weak shell] text in shell?.say(text) }
        voice.streams = { [weak sessions] in sessions?.streamsJobs ?? false }
        // One install into the one environment at a time: the registry says
        // whether any place -- or Settings' bootstrap -- runs one now (4f),
        // asked when an install, a rebuild or the bootstrap starts (6c); and
        // whether a run uses the environment's Python, which a rebuild waits
        // for (6c).
        let installElsewhere: @MainActor () -> String? = { AppViewModel.installing(in: children) }
        let usingEnvironment: @MainActor () -> String? = { AppViewModel.usingEnvironment(in: children) }
        // On a server, the media places name its version beside what it
        // does not list yet (GUI 7c): the one the search over it found.
        let serverVersion: @MainActor () -> String? = { [weak sessions] in sessions?.binaryVersion }
        video.serverVersion = serverVersion
        compose.serverVersion = serverVersion
        voice.serverVersion = serverVersion
        video.installElsewhere = installElsewhere
        compose.installElsewhere = installElsewhere
        voice.installElsewhere = installElsewhere
        video.usingEnvironment = usingEnvironment
        compose.usingEnvironment = usingEnvironment
        voice.usingEnvironment = usingEnvironment
        let settings = SettingsViewModel(runner: runner ?? ReadRunner(), starter: jobs, preferences: preferences)
        settings.say = { [weak shell] text in shell?.say(text) }
        let connectionsSettings = ConnectionsSettings(connections: connections)
        settings.attach(connectionsSettings)
        settings.attach(
            ThisMacSettings(
                grants: { grants.grants }, revoke: { grants.revoke($0) },
                serverName: { connections.server($0)?.name }, paired: { !connections.servers.isEmpty }))
        settings.installElsewhere = installElsewhere
        settings.hasTrack52 = { [weak sessions] in sessions?.hasTrack52 ?? false }
        // Whether what recall holds is asked as its listing (the CLI's M31):
        // the vocabulary read at launch says (GUI M15).
        settings.vocabulary = { [weak sessions] in sessions?.vocabulary }
        // What the binary can do is asked at launch, and again when its file
        // changes (GUI 4k): Settings says what it lacks only once it has said.
        settings.capabilitiesKnown = { [weak sessions] in sessions?.capabilitiesKnown ?? false }
        settings.checkCapabilities = { [weak sessions] in await sessions?.checkBinary() }
        // General says which PATH the app's children run with (M6): the app's
        // resolver's answer, waited for at most until the shell's deadline.
        settings.childPathSource = { await ShellPath.app.answer() }
        sessions.say = { [weak shell] text in shell?.say(text) }
        models.say = { [weak shell] text in shell?.say(text) }
        // Whether the list states each mlx entry's drafter, so a row without
        // one has none paired (the CLI's M32): the vocabulary read at launch
        // says (GUI M16). Settings' Register and allowed hosts ask the same.
        models.vocabulary = { [weak sessions] in sessions?.vocabulary }
        store.say = { [weak shell] text in shell?.say(text) }
        models.useInSession = { [weak shell, weak sessions] backend in
            shell?.go(.sessions)
            Task { await sessions?.newSession(on: backend) }
        }
        // Suites' doors into Sessions (GUI 4i): a new chat under a suite, and
        // the open session moved under one, each in Sessions' view.
        suites.openChat = { [weak shell, weak sessions] suite, force in
            shell?.go(.sessions)
            Task { await sessions?.newSession(under: suite, force: force) }
        }
        suites.switchSession = { [weak shell, weak sessions] suite, force in
            shell?.go(.sessions)
            Task { await sessions?.switchSuite(to: suite, force: force) }
        }
        suites.sessionSwitchable = { [weak sessions] in sessions?.canSwitchSuite ?? false }
        // Sessions in view or not: the library keeps its one child to the
        // session on screen. A place coming into view reads again. Each change
        // is applied once the one before it has been (GUI 6b): one made while
        // an earlier one waits on the binary's re-ask never runs ahead of it,
        // so the last place chosen is the one in force.
        let placeChanges = PlaceChanges()
        shell.routeChanged = { [weak sessions, weak models, weak store, weak tasks, weak suites, weak graph, weak video, weak compose, weak voice, weak records, weak collections, weak training, weak agents, weak symphonies, weak mcp, weak review] destination in
            placeChanges.apply {
                // A binary changed under the app is asked again before the
                // place it opens reads or runs anything (GUI 4k).
                await sessions?.checkBinary()
                if destination == .sessions { await sessions?.cameIntoView() } else { await sessions?.leftView() }
                if destination == .models {
                    await models?.appeared()
                    if models?.tab == .store { await store?.refresh() }
                }
                if destination == .tasks { await tasks?.appeared() }
                if destination == .suites { await suites?.appeared() }
                if destination == .graph { await graph?.appeared() }
                if destination == .training { await training?.appeared() }
                if destination == .review { await review?.appeared() }
                if destination == .library {
                    await agents?.refresh()
                    await symphonies?.refresh()
                    await mcp?.refresh()
                }
                if destination == .knowledge {
                    await records?.appeared()
                    await collections?.appeared()
                }
                if destination == .voice { await voice?.appeared() }
                if destination == .video {
                    video?.appeared()
                    compose?.appeared()
                }
            }
        }
        self.shell = shell
        self.sessions = sessions
        self.models = models
        self.store = store
        self.downloads = downloads
        self.tasks = tasks
        self.monitor = monitor
        self.console = console
        self.suites = suites
        self.graph = graph
        self.records = records
        self.collections = collections
        self.training = training
        self.agents = agents
        self.symphonies = symphonies
        self.mcp = mcp
        self.review = review
        self.video = video
        self.compose = compose
        self.voice = voice
        self.settings = settings
        self.connectionsSettings = connectionsSettings
        self.children = children
        self.placeChanges = placeChanges
        let server = ServerWindowViewModel(
            runner: serverRunner ?? ReadRunner(spawner: ProcessSpawner()), remembered: preferences.serverRoute)
        server.remember = { [preferences] place in preferences.serverRoute = place.rawValue }
        self.server = server
        termination = Termination(
            pending: { [weak sessions] in sessions?.needsShutdown ?? false },
            shutDown: { [weak sessions] in await sessions?.quit() ?? ShutdownReport(ended: true, deleteFailure: nil) },
            jobsRunning: { children.children(.job).count },
            stopJobs: { await children.stop(.job, grace: Termination.jobGrace) },
            serverChanging: { server.changing }, finishServerChanges: { await server.finishChanges() })
        // A binary the library adopts after launch -- Try again's -- is
        // handed to every place as the launch hands one (GUI 6b).
        sessions.binaryAdopted = { [weak self] _ in await self?.connectPlaces() }
        // The connection, used from Settings or the indicator: the session
        // ended, the binary found again over it, every place handed it.
        connectionsSettings.use = { [weak self] _ in Task { await self?.restart() } }
        shell.chooseConnection = { [weak self] id in self?.choose(id) }
        shell.reconnect = { [weak self] in await self?.restart() }
        shell.showConnections = { [weak settings] in settings?.pane = .connections }
        server.locate = { [weak self, preferences, home, channel] in
            await self?.localBinary(override: preferences.binaryOverride, home: home, channel: channel)
        }
        describeConnection()
    }

    // MARK: - The Apogee Server window (GUI 10b)

    /// This Mac's binary for the server window: the library's own on This
    /// Mac; while the harness works over a server, the one discovery finds
    /// on the build's channel, found again only when its file changes.
    private func localBinary(override: URL?, home: URL, channel: InstallChannel) async -> LocalBinary? {
        if connection == .thisMac, let url = sessions.binaryURL {
            return LocalBinary(
                url: url, versionLine: sessions.binaryVersionLine ?? sessions.binaryVersion.map { "apogee \($0)" } ?? "",
                identity: Self.identity(url))
        }
        if let found = localFound, BinaryFingerprint(of: found.binary.url) == found.fingerprint, found.fingerprint != nil {
            return found.binary
        }
        guard case .found(let found, _) = await BinaryDiscovery(spawner: ProcessSpawner(), home: home).locate(override: override, channel: channel)
        else { return nil }
        let binary = LocalBinary(url: found.url, versionLine: found.versionLine, identity: Self.identity(found.url))
        localFound = (binary, BinaryFingerprint(of: found.url))
        return binary
    }

    /// A binary's identity: its path and its file's fingerprint (4k), so what
    /// it offers is asked again when the file changes.
    static func identity(_ url: URL) -> String {
        guard let print = BinaryFingerprint(of: url) else { return url.path }
        return "\(url.path)#\(print.fileNumber)-\(print.size)-\(print.modified.timeIntervalSince1970)"
    }

    /// The app became active: the offer read again, once the launch's own
    /// reads are done -- the main window's composition alone.
    func becameActive() async {
        guard launched, fixed == nil else { return }
        await server.refreshOffer()
    }

    // MARK: - The connection (GUI 7a)

    /// The connection this window works over.
    var connection: ActiveConnection { fixed ?? connections.active }

    /// Uses server `id`, or This Mac (`nil`), app-wide: the main window
    /// only -- a server's own window keeps its server.
    func choose(_ id: String?) {
        guard fixed == nil else { return }
        let chosen: ActiveConnection = id.map { .server(id: $0) } ?? .thisMac
        guard chosen != connections.active else { return }
        connections.choose(chosen)
        connectionsSettings.reload()
        unreachable = false
        describeConnection()
        shell.say(id.flatMap { connections.server($0)?.name }.map { "Using \($0)" } ?? "Using This Mac")
        Task { await restart() }
    }

    /// The session ended and started again over the connection in use, and
    /// every place handed the binary found there -- or nothing, said, when
    /// the server is unreachable: never this Mac's binary in its place.
    func restart() async {
        unreachable = false
        describeConnection()
        await sessions.start(inView: shell.route == .sessions)
        await connectPlaces()
    }

    /// The window's title, the indicator and its menu, from the connection
    /// and what the last search found over it.
    func describeConnection() {
        let connection = connection
        let server = connection.serverID.flatMap { connections.server($0) }
        serverName = connection.serverID.map { _ in server?.name ?? "a server no longer paired" }
        if case .server = connection, sessions.binaryURL == nil, sessions.listing == .missing {
            unreachable = true
        }
        let servers = connections.servers
        guard !servers.isEmpty || serverName != nil else {
            shell.connection = nil
            return
        }
        let choices =
            [ConnectionState.Choice(serverID: nil, name: "This Mac", inUse: connection == .thisMac)]
            + servers.map { ConnectionState.Choice(serverID: $0.id, name: $0.name, inUse: connection == .server(id: $0.id)) }
        let kind: ConnectionState.Kind = serverName == nil ? .thisMac : unreachable ? .unreachable : .server
        shell.connection = ConnectionState(
            name: serverName ?? "This Mac", kind: kind, choices: fixed == nil ? choices : choices.filter { $0.inUse },
            fixed: fixed != nil)
    }

    /// The run in `registry` that installs into Apogee's Python environment,
    /// as the registry labels it (`apogee train setup`), or `nil` when none
    /// does: a `train setup` -- a media place's consented install or
    /// rebuild, one typed in the console -- or the bootstrap, which runs
    /// them. What an install, a rebuild and Settings' bootstrap ask when
    /// they start (4f, 6c).
    static func installing(in registry: ChildRegistry) -> String? {
        first(of: installs, in: registry)
    }

    /// The run in `registry` that uses the environment's Python, as the
    /// registry labels it, or `nil` when none does: a clip, a composition, a
    /// speech or anything of training -- what a rebuild, which moves the
    /// environment aside, waits for (GUI 6c). A plain install adds to the
    /// environment and does not wait for them.
    static func usingEnvironment(in registry: ChildRegistry) -> String? {
        first(of: environmentRuns, in: registry)
    }

    /// The commands that install into the environment.
    static let installs = ["apogee train setup", "apogee bootstrap"]

    /// The commands that run on the environment's Python.
    static let environmentRuns = ["apogee video generate", "apogee video compose", "apogee voice say", "apogee train"]

    /// The label of the first job in `registry` running one of `commands`
    /// -- the command itself, or it and more words -- in the order they
    /// started.
    private static func first(of commands: [String], in registry: ChildRegistry) -> String? {
        registry.children(.job).first { child in
            commands.contains { child.label == $0 || child.label.hasPrefix($0 + " ") }
        }?.label
    }

    /// The application's own composition. The person's login shell is asked
    /// for its PATH first, before any child: the ask runs off the main actor
    /// and nothing waits on it, so a child spawned before it answers gets the
    /// fallback (M6). The tests compose through `init(info:preferences:)`,
    /// which never asks.
    convenience init(bundle: Bundle) {
        ShellPath.app.begin()
        self.init(info: bundle.infoDictionary, preferences: .standard())
    }

    /// A paired server's own window (GUI 7a): its connection fixed to
    /// `server`, the main composition's connections and registry shared, and
    /// its window state -- the place shown, the sidebar -- in memory: the
    /// main window's preferences stay the main window's.
    convenience init(server: String, beside main: AppViewModel, bundle: Bundle) {
        self.init(
            info: bundle.infoDictionary, preferences: Preferences(store: MemoryStore()), children: main.children,
            connections: main.connections, fixed: .server(id: server), grants: main.grants)
    }

    /// The app started: the library finds the binary and asks what it can do
    /// -- `__machine-schema`, before any session starts, whatever place is in
    /// view (GUI 4k) -- then reads and opens what is in view, and every place
    /// is handed the binary.
    func start() async {
        describeConnection()
        await sessions.start(inView: shell.route == .sessions)
        await connectPlaces()
        // Whether this Mac serves (GUI 10b): read after the harness's own
        // launch reads, silent against an older binary; the main window's
        // composition alone, once.
        guard fixed == nil, !launched else { return }
        launched = true
        await server.refreshOffer()
    }

    /// Every place handed the binary the library holds, each reading what it
    /// reads on it: at launch, and again whenever the library adopts one
    /// later -- the one a session's Try again found (GUI 6b).
    func connectPlaces() async {
        await models.connect(binary: sessions.binaryURL)
        await store.connect(binary: sessions.binaryURL)
        downloads.connect(binary: sessions.binaryURL)
        await tasks.connect(binary: sessions.binaryURL)
        monitor.connect(binary: sessions.binaryURL)
        console.connect(binary: sessions.binaryURL)
        await suites.connect(binary: sessions.binaryURL)
        await graph.connect(binary: sessions.binaryURL)
        await records.connect(binary: sessions.binaryURL)
        await collections.connect(binary: sessions.binaryURL)
        await training.connect(binary: sessions.binaryURL)
        await agents.connect(binary: sessions.binaryURL)
        await symphonies.connect(binary: sessions.binaryURL)
        mcp.use(binary: sessions.binaryURL)
        await review.connect(binary: sessions.binaryURL)
        await video.connect(binary: sessions.binaryURL).value
        compose.connect(binary: sessions.binaryURL)
        await voice.connect(binary: sessions.binaryURL)
        await settings.connect(
            binary: sessions.binaryURL, version: sessions.binaryVersion, skippedOverride: sessions.skippedOverride)
        connectionsSettings.reload()
        describeConnection()
    }
}
