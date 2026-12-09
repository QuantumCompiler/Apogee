import PresentationCompose
import PresentationGraph
import PresentationKnowledge
import PresentationLibrary
import PresentationReview
import PresentationTraining
import PresentationModels
import PresentationConsole
import PresentationMonitor
import PresentationServer
import PresentationSessions
import PresentationSettings
import PresentationShell
import PresentationStyles
import PresentationSuites
import PresentationTasks
import PresentationVideo
import PresentationVoice
import SwiftUI

extension View {
    /// The person's Appearance setting, applied: `styles`' theme and text
    /// size set, the window's scheme to match, and the views drawn again when
    /// either changes.
    func appearance(_ theme: ThemeSettings) -> some View {
        let applied: Appearance.Theme =
            switch theme.choice {
            case .system: .system
            case .light: .light
            case .dark: .dark
            case .contrast: .contrast
            }
        Appearance.apply(theme: applied, scale: theme.size.factor)
        return self
            .preferredColorScheme(Appearance.colorScheme)
            .id("\(theme.choice.rawValue)-\(theme.size.rawValue)")
    }
}

/// The application: one main window -- the shell around every screen -- a
/// window per paired server, the Apogee Server window on the Mac that
/// serves, and the Settings scene. Started by the `Apogee` target's entry point (source/main),
/// which holds nothing else.
public struct ApogeeApp: App {
    /// Holds the app's state, and ⌘Q until the sessions have ended
    /// (`applicationShouldTerminate`).
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate

    private var model: AppViewModel { delegate.model }

    public init() {}

    public var body: some Scene {
        // One main window: the app holds one live session on its connection,
        // and a second main window would mean a second. The rule is about
        // sessions: the Apogee Server window below holds none.
        Window(model.name, id: "main") {
            AppWindow(model: model, theme: model.settings.theme)
                // The window closing ends its session: the turn cancelled,
                // the child asked to go, terminated only if it will not. ⌘Q
                // waits on the same shutdown (`AppDelegate`).
                .onDisappear { Task { await model.sessions.shutDown() } }
        }
        .windowResizability(.contentMinSize)
        .commands {
            WindowCommands(model: model)
        }

        // A paired server's own window (GUI 7a, New Window): its own session
        // over that server, beside the main window's -- the one-window rule
        // is the main window's, one live session per connection.
        WindowGroup(id: ConnectionState.serverWindow, for: String.self) { $server in
            if let server, let window = delegate.serverWindow(server) {
                AppWindow(model: window, theme: model.settings.theme)
                    .onDisappear {
                        Task {
                            await window.sessions.shutDown()
                            delegate.closed(server, window)
                        }
                    }
            }
        }
        .windowResizability(.contentMinSize)

        // The Apogee Server window (GUI 10b): one, offered from the Apogee
        // menu while the local CLI says this Mac serves. It drives this Mac's
        // binary over pipes and holds no session; closing it ends its polls
        // and nothing else, and quitting leaves the server running.
        Window(model.server.title, id: ServerKeyMap.windowID) {
            ServerWindowView(model: model.server)
                .frame(minWidth: 760, minHeight: 520)
                .appearance(model.settings.theme)
        }
        .windowResizability(.contentMinSize)
        // Opened only by its way in: never at launch, never restored onto a
        // Mac that may no longer serve.
        .defaultLaunchBehavior(.suppressed)
        .restorationBehavior(.disabled)

        Settings {
            SettingsView(model: model.settings)
                .appearance(model.settings.theme)
        }
    }
}

/// A window's content: the shell around every screen, over one composition
/// -- the main window's, or a server's own.
private struct AppWindow: View {
    let model: AppViewModel
    /// The person's Appearance: the main composition's, every window's.
    let theme: ThemeSettings

    var body: some View {
        ShellView(model: model.shell) {
            SessionList(library: model.sessions, shell: model.shell)
        } screen: { destination in
            switch destination {
            case .sessions: SessionsScreen(library: model.sessions, shell: model.shell)
            case .models:
                ModelsScreen(model: model.models, store: model.store, shell: model.shell) {
                    DownloadsView(model: model.downloads)
                }
            case .tasks: TasksScreen(model: model.tasks)
            case .voice: VoiceScreen(model: model.voice)
            case .knowledge: KnowledgeScreen(records: model.records, collections: model.collections)
            case .training: TrainingScreen(model: model.training)
            case .library: LibraryScreen(agents: model.agents, symphonies: model.symphonies, mcp: model.mcp)
            case .review: ReviewScreen(model: model.review)
            case .suites: SuitesScreen(model: model.suites)
            case .graph: GraphScreen(model: model.graph, shell: model.shell)
            case .video:
                VideoScreen(model: model.video) {
                    ComposeView(model: model.compose)
                }
            }
        } overlay: { overlay in
            switch overlay {
            case .monitor: MonitorView(model: model.monitor, close: model.shell.closeOverlay)
            case .console: ConsoleView(model: model.console, close: model.shell.closeOverlay)
            }
        }
        .frame(minWidth: Layout.windowMinWidth, minHeight: Layout.windowMinHeight)
        .appearance(theme)
        .navigationTitle(model.title)
        .navigationSubtitle(model.versionLine)
        // Opened again, it starts once the shutdown before it is done.
        .task { await model.start() }
    }
}

/// The menus' commands, routed by the key window (GUI 10b): the harness's
/// keys live while no window with keys of its own is the key window, the
/// Apogee Server window's while it is -- so ⌘1 moves one window's place,
/// never the other's -- and the way in, from either window, on the Mac that
/// serves alone.
private struct WindowCommands: Commands {
    let model: AppViewModel
    @FocusedValue(\.serverWindow) private var serverWindow

    var body: some Commands {
        ShellCommands(model: model.shell, active: serverWindow == nil)
        SessionCommands(library: model.sessions, shell: model.shell)
        ServerCommands(model: model.server)
    }
}
