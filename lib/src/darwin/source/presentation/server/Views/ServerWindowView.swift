import AppKit
import BusinessServer
import PresentationStyles
import SwiftUI

/// The Apogee Server window (GUI 10b, drawn by 10a): its own sidebar of the
/// places built, each on its ⌘ key, beside the place shown -- Server, and
/// since 10d Devices and Apps, with the pairing, scope and rename sheets, and
/// since 10e Activity and Audit, and since 10c People with its add,
/// access and household-key sheets; titled Apogee
/// Server, its subtitle the binary's version line. The window publishes its
/// view-model as the focused scene's, so its keys are live only while it is
/// the key window, and tells the view-model when it opens, closes, and can or
/// cannot be seen -- only a visible window polls.
public struct ServerWindowView: View {
    @Bindable private var model: ServerWindowViewModel

    public init(model: ServerWindowViewModel) {
        self.model = model
    }

    public var body: some View {
        NavigationSplitView {
            List(selection: Binding(get: { model.route }, set: { if let place = $0 { model.go(place) } })) {
                ForEach(ServerKeyMap.places) { binding in
                    HStack {
                        Text(binding.label)
                        Spacer()
                        Text(binding.symbols).font(.apogeeSmall).foregroundStyle(Palette.textTertiary)
                    }
                    .tag(binding.place)
                }
            }
            .navigationSplitViewColumnWidth(min: 180, ideal: 200)
        } detail: {
            switch model.route {
            case .server: ServerPlaceView(model: model)
            case .devices: DevicesView(model: model)
            case .apps: AppsView(model: model)
            case .activity: ActivityView(model: model)
            case .audit: AuditView(model: model)
            case .people: PeopleView(model: model)
            }
        }
        .sheet(item: Binding(get: { model.sheet }, set: { if $0 == nil { Task { await model.dismissSheet() } } })) { sheet in
            switch sheet {
            case .pair:
                if let pairing = model.pairing {
                    PairSheet(model: pairing) { await model.closePairing() }
                }
            case .scope:
                if let editor = model.scopeEditor {
                    ScopeSheet(model: editor) { model.closeScope() }
                }
            case .rename(let subject):
                RenameSheet(subject: subject, rename: { await model.rename(subject, to: $0) }, cancel: { model.sheet = nil })
            case .addPerson:
                if let add = model.addPerson {
                    AddPersonSheet(model: add) { model.closePeopleSheet() }
                }
            case .access:
                if let editor = model.accessEditor {
                    AccessEditorSheet(model: editor) { model.closePeopleSheet() }
                }
            case .grant:
                if let grant = model.keyGrant {
                    KeyGrantSheet(model: grant) { model.closePeopleSheet() }
                }
            }
        }
        .navigationTitle(model.title)
        .navigationSubtitle(model.subtitle.isEmpty ? model.whereLine : "\(model.whereLine) · \(model.subtitle)")
        .confirmationDialog(
            model.confirming.map { model.words($0).title } ?? "",
            isPresented: Binding(get: { model.confirming != nil }, set: { if !$0 { model.confirming = nil } }),
            titleVisibility: .visible
        ) {
            // The answer is captured where the button is built: the dialog's
            // closing clears the question before the Task runs (GUI M20).
            if let answer = model.confirming {
                let words = model.words(answer)
                Button(words.confirm, role: words.destructive ? .destructive : nil) {
                    Task { await model.confirm(answer) }
                }
                Button("Cancel", role: .cancel) {}
            }
        } message: {
            if let answer = model.confirming {
                Text(model.words(answer).body)
            }
        }
        .focusedSceneValue(\.serverWindow, model)
        .background(WindowVisibility { model.visibility($0) })
        .task { await model.opened() }
        .onDisappear { model.closed() }
    }
}

/// Reports whether the window holding it can be seen: occluded -- minimized,
/// fully covered, on another Space -- or not.
private struct WindowVisibility: NSViewRepresentable {
    let changed: @MainActor (Bool) -> Void

    func makeNSView(context: Context) -> Watcher {
        let view = Watcher()
        view.changed = changed
        return view
    }

    func updateNSView(_ view: Watcher, context: Context) {
        view.changed = changed
    }

    final class Watcher: NSView {
        var changed: @MainActor (Bool) -> Void = { _ in }
        private var observer: NSObjectProtocol?

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            if let observer { NotificationCenter.default.removeObserver(observer) }
            observer = nil
            guard let window else { return }
            observer = NotificationCenter.default.addObserver(
                forName: NSWindow.didChangeOcclusionStateNotification, object: window, queue: .main
            ) { [weak self] _ in
                MainActor.assumeIsolated {
                    guard let self, let window = self.window else { return }
                    self.changed(window.occlusionState.contains(.visible))
                }
            }
            changed(window.occlusionState.contains(.visible))
        }
    }
}

#if DEBUG
#Preview("Apogee Server: running as a background service") {
    ServerWindowView(model: ServerPreview.window(.running))
        .frame(width: 1040, height: 760)
}

#Preview("Apogee Server: Devices") {
    ServerWindowView(model: ServerPreview.window(.devices))
        .frame(width: 1040, height: 620)
}

#Preview("Apogee Server: Activity") {
    ServerWindowView(model: ServerPreview.window(.activity))
        .frame(width: 1040, height: 620)
}

#Preview("Apogee Server: Audit") {
    ServerWindowView(model: ServerPreview.window(.audit))
        .frame(width: 1040, height: 700)
}

#Preview("Apogee Server: People") {
    ServerWindowView(model: ServerPreview.window(.people))
        .frame(width: 1040, height: 700)
}

#Preview("Apogee Server: an older apogee") {
    ServerWindowView(model: ServerPreview.window(.older))
        .frame(width: 1040, height: 480)
}
#endif
