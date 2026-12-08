import PresentationStyles
import SwiftUI

/// The window around every screen: the sidebar, the place it shows, the
/// overlays and the toast.
///
/// The shell knows places, not screens: the composition (`PresentationApp`)
/// hands it each place's screen and the sidebar's session list, so a new
/// screen is mounted there and the shell never links it.
public struct ShellView<Screen: View, Sessions: View, OverlayContent: View>: View {
    @Bindable private var model: ShellViewModel
    private let sessions: () -> Sessions
    private let screen: (Destination) -> Screen
    private let overlay: (Overlay) -> OverlayContent
    /// The width when a drag on the divider began; `nil` between drags.
    @State private var dragStart: Double?

    public init(
        model: ShellViewModel, @ViewBuilder sessions: @escaping () -> Sessions,
        @ViewBuilder screen: @escaping (Destination) -> Screen,
        @ViewBuilder overlay: @escaping (Overlay) -> OverlayContent
    ) {
        self.model = model
        self.sessions = sessions
        self.screen = screen
        self.overlay = overlay
    }

    public var body: some View {
        let layout = model.layout
        HStack(spacing: 0) {
            if layout.sidebar != .hidden {
                Sidebar(model: model, compact: layout.sidebar == .icons, sessions: sessions)
                    .frame(width: layout.sidebar == .full ? CGFloat(model.sidebarWidth) : Layout.sidebarCollapsed)
                Divider()
                    .overlay {
                        Color.clear
                            .frame(width: 8)
                            .contentShape(Rectangle())
                            .pointerStyle(.frameResize(position: .trailing))
                            .gesture(
                                DragGesture(coordinateSpace: .global)
                                    .onChanged { value in
                                        let start = dragStart ?? model.sidebarWidth
                                        dragStart = start
                                        model.setSidebarWidth(start + value.translation.width)
                                    }
                                    .onEnded { _ in dragStart = nil }
                            )
                    }
                    .zIndex(1)
            }
            VStack(spacing: 0) {
                if let connection = model.connection, connection.kind == .unreachable {
                    UnreachableBanner(model: model, name: connection.name, fixed: connection.fixed)
                }
                if let text = model.connection?.localOnly(model.route) {
                    LocalOnlyView(text: text, fixed: model.connection?.fixed ?? false) { model.chooseConnection(nil) }
                } else {
                    screen(model.route)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .toolbar {
            if let connection = model.connection {
                ToolbarItem(placement: .primaryAction) { ConnectionMenu(model: model, connection: connection) }
            }
        }
        .background(Palette.window)
        .onGeometryChange(for: Double.self) { Double($0.size.width) } action: { model.windowResized(width: $0) }
        .sheet(item: Binding(get: { model.overlay }, set: { if $0 == nil { model.closeOverlay() } })) { which in
            overlay(which)
        }
        .overlay(alignment: .bottom) {
            if let toast = model.toast {
                ToastView(text: toast.text)
                    .padding(.bottom, Spacing.xl)
                    .task(id: toast.id) {
                        try? await Task.sleep(for: Toast.lifetime)
                        model.dismissToast(toast.id)
                    }
            }
        }
    }
}

/// The toolbar's connection indicator (GUI 7a), and its menu: This Mac and
/// each server to use, a window of its own per server, and Settings ›
/// Connections.
struct ConnectionMenu: View {
    let model: ShellViewModel
    let connection: ConnectionState
    @Environment(\.openWindow) private var openWindow
    @Environment(\.openSettings) private var openSettings

    var body: some View {
        Menu {
            if !connection.fixed {
                ForEach(connection.choices) { choice in
                    Toggle(choice.name, isOn: Binding(get: { choice.inUse }, set: { if $0 { model.chooseConnection(choice.serverID) } }))
                }
                Divider()
            }
            ForEach(connection.servers) { server in
                if let id = server.serverID {
                    Button("New Window on \(server.name)") { openWindow(id: ConnectionState.serverWindow, value: id) }
                }
            }
            Button("Connections…") {
                model.showConnections()
                openSettings()
            }
        } label: {
            Label(connection.label, systemImage: connection.symbol)
                .labelStyle(.titleAndIcon)
                .foregroundStyle(connection.kind == .unreachable ? Palette.warning : Palette.textPrimary)
        }
        .help(connection.fixed ? "This window works over \(connection.name)" : "The connection this window works over")
    }
}

/// A server in use that cannot be reached: said across the place, never a
/// fallback to this Mac.
struct UnreachableBanner: View {
    let model: ShellViewModel
    let name: String
    let fixed: Bool

    var body: some View {
        HStack(alignment: .top, spacing: Spacing.m) {
            Image(systemName: "exclamationmark.triangle").foregroundStyle(Palette.warning)
            VStack(alignment: .leading, spacing: 2) {
                Text("\(name) is unreachable").font(.apogeeBody.weight(.semibold))
                Text("The app never falls back to this Mac. A session in flight runs on at the server; Try again reattaches it.")
                    .font(.apogeeSmall)
                    .foregroundStyle(Palette.textSecondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            Spacer()
            Button("Try again") { Task { await model.reconnect() } }
            if !fixed {
                Button("Use this Mac") { model.chooseConnection(nil) }
            }
        }
        .padding(Spacing.m)
        .background(Palette.card)
        .overlay(alignment: .bottom) { Divider() }
    }
}

/// A place whose work is this Mac's own files, while a server is in use.
struct LocalOnlyView: View {
    let text: String
    let fixed: Bool
    let useThisMac: () -> Void

    var body: some View {
        VStack(spacing: Spacing.m) {
            Image(systemName: "desktopcomputer").font(.system(size: 32)).foregroundStyle(Palette.textTertiary)
            Text("On this Mac only for now").font(.apogeeHeading)
            Text(text)
                .font(.apogeeSmall)
                .foregroundStyle(Palette.textSecondary)
                .multilineTextAlignment(.center)
                .frame(maxWidth: 420)
            if !fixed {
                Button("Use This Mac", action: useThisMac)
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(Palette.window)
    }
}

/// A place whose screen is not built: its header, and what will be there.
public struct PlaceholderScreen: View {
    private let destination: Destination

    public init(_ destination: Destination) {
        self.destination = destination
    }

    public var body: some View {
        VStack(spacing: 0) {
            ScreenHeader(title: destination.title)
            Divider()
            if let placeholder = destination.placeholder {
                PlaceholderView(symbol: destination.symbol, placeholder: placeholder)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
    }
}

/// A screen's header: its title, and room for its own controls.
public struct ScreenHeader<Controls: View>: View {
    private let title: String
    private let controls: Controls

    public init(title: String, @ViewBuilder controls: () -> Controls) {
        self.title = title
        self.controls = controls()
    }

    public var body: some View {
        HStack(spacing: Spacing.s) {
            Text(title)
                .font(.apogeeTitle)
                .foregroundStyle(Palette.textPrimary)
            Spacer()
            controls
        }
        .padding(.horizontal, Spacing.l)
        .frame(height: Layout.header)
    }
}

extension ScreenHeader where Controls == EmptyView {
    public init(title: String) {
        self.init(title: title) { EmptyView() }
    }
}

/// What a placeholder says: not built, what will be here, and the command.
public struct PlaceholderView: View {
    let symbol: String
    let placeholder: Placeholder

    public init(symbol: String, placeholder: Placeholder) {
        self.symbol = symbol
        self.placeholder = placeholder
    }

    public var body: some View {
        VStack(spacing: Spacing.m) {
            EmptyState(symbol: symbol, title: placeholder.title, message: placeholder.about)
            Text("Until then, the command line has it:")
                .font(.apogeeMeta)
                .foregroundStyle(Palette.textTertiary)
            Text(placeholder.command)
                .font(.apogeeCode)
                .foregroundStyle(Palette.textSecondary)
                .textSelection(.enabled)
                .padding(.horizontal, Spacing.m)
                .padding(.vertical, Spacing.s)
                .background(Palette.code, in: RoundedRectangle(cornerRadius: Radius.control))
        }
        .padding(Spacing.xxl)
    }
}

#if DEBUG
#Preview("The window, on Models") {
    ShellView(model: ShellPreview.shell(at: .models)) {
        Text("The saved sessions").font(.apogeeSmall).padding(Spacing.m)
    } screen: { destination in
        PlaceholderScreen(destination)
    } overlay: { _ in
        EmptyView()
    }
    .frame(width: 1200, height: 720)
}

#Preview("A place with nothing drawn") {
    PlaceholderScreen(.knowledge)
        .frame(width: 800, height: 400)
}

#Preview("A screen's header and its controls") {
    ScreenHeader(title: "Models") {
        Button("New task…") {}
    }
    .frame(width: 800)
}

#Preview("A place not built yet") {
    PlaceholderView(symbol: Destination.models.symbol, placeholder: ShellPreview.placeholder)
        .frame(width: 800, height: 500)
}

#Preview("The window on a server") {
    ShellView(model: ShellPreview.shell(at: .models, connection: ShellPreview.onServer)) {
        Text("The saved sessions").font(.apogeeSmall).padding(Spacing.m)
    } screen: { destination in
        PlaceholderScreen(destination)
    } overlay: { _ in
        EmptyView()
    }
    .frame(width: 1200, height: 720)
}

#Preview("The window: the server unreachable") {
    ShellView(model: ShellPreview.shell(at: .models, connection: ShellPreview.unreachable)) {
        Text("The saved sessions").font(.apogeeSmall).padding(Spacing.m)
    } screen: { destination in
        PlaceholderScreen(destination)
    } overlay: { _ in
        EmptyView()
    }
    .frame(width: 1200, height: 720)
}

#Preview("The indicator's menu") {
    ConnectionMenu(model: ShellPreview.shell(), connection: ShellPreview.onServer).padding(Spacing.xl)
}

#Preview("The unreachable banner") {
    UnreachableBanner(model: ShellPreview.shell(), name: "studio.local", fixed: false).frame(width: 900)
}

#Preview("Video on a server: on this Mac only for now") {
    LocalOnlyView(text: ShellPreview.onServer.localOnly(.video) ?? "", fixed: false) {}
        .frame(width: 900, height: 500)
}
#endif
