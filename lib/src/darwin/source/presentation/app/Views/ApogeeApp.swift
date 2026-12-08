import PresentationCompose
import PresentationGraph
import PresentationKnowledge
import PresentationLibrary
import PresentationReview
import PresentationTraining
import PresentationModels
import PresentationConsole
import PresentationMonitor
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

/// The application: one window -- the shell around every screen -- and the
/// Settings scene. Started by the `Apogee` target's entry point (source/main),
/// which holds nothing else.
public struct ApogeeApp: App {
    /// Holds the app's state, and ⌘Q until the sessions have ended
    /// (`applicationShouldTerminate`).
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate

    private var model: AppViewModel { delegate.model }

    public init() {}

    public var body: some Scene {
        // One main window: the app holds one live session on its connection,
        // and a second window would mean a second.
        Window(model.name, id: "main") {
            AppWindow(model: model, theme: model.settings.theme)
                // The window closing ends its session: the turn cancelled,
                // the child asked to go, terminated only if it will not. ⌘Q
                // waits on the same shutdown (`AppDelegate`).
                .onDisappear { Task { await model.sessions.shutDown() } }
        }
        .windowResizability(.contentMinSize)
        .commands {
            ShellCommands(model: model.shell)
            SessionCommands(library: model.sessions, shell: model.shell)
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
