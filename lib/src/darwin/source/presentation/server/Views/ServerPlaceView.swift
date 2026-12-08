import BusinessServer
import PresentationStyles
import SwiftUI

/// Server (GUI 10b, as 10a draws it): running or stopped, the background
/// service, how clients connect -- each key an editable control whose change
/// is `config set serve.<key>`, read back -- and a change waiting for a
/// restart. Against an older `apogee`, one fallback line.
struct ServerPlaceView: View {
    @Bindable var model: ServerWindowViewModel

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: Spacing.s) {
                VStack(alignment: .leading, spacing: Spacing.xs) {
                    Text(ServerPlace.server.title).font(.apogeeDisplay)
                    Text(ServerPlace.server.lead).font(.apogeeBody).foregroundStyle(Palette.textSecondary)
                }
                .padding(.bottom, Spacing.s)
                if model.offerGone {
                    ServerNote(text: ServerWindowViewModel.goneLine)
                }
                if let fallback = model.fallback {
                    ServerNote(text: fallback)
                } else if model.status == nil {
                    ProgressView().controlSize(.small)
                } else {
                    ServerSection(heading: "Status") {
                        ServerFacts(facts: model.statusFacts)
                        ServerActs(acts: model.statusActs, model: model)
                    }
                    if !model.pendingFacts.isEmpty {
                        ServerSection(heading: "Waiting for a restart") {
                            ServerFacts(facts: model.pendingFacts)
                            ServerLine(text: "A reload applies what it can; these need the server restarted.")
                        }
                    }
                    ServerSection(heading: "Background service") {
                        ServerFacts(facts: model.serviceFacts)
                        ServerActs(acts: model.serviceActs, model: model)
                        ServerLine(text: model.serviceLine)
                    }
                    ServerSection(heading: "How clients connect") {
                        ForEach(model.connectRows) { row in
                            ConnectRowView(row: row, model: model)
                        }
                        ServerLine(text: model.connectLine)
                    }
                }
                if let working = model.working {
                    Text("Running \(working)…").font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
                } else if !model.said.isEmpty {
                    Text(model.said).font(.apogeeSmall).foregroundStyle(Palette.textSecondary).textSelection(.enabled)
                }
            }
            .frame(maxWidth: Layout.mediaContentMax, alignment: .leading)
            .padding(Spacing.xl)
            .frame(maxWidth: .infinity, alignment: .leading)
        }
    }
}

/// A section: its heading in capitals over a rule, then its rows.
struct ServerSection<Content: View>: View {
    let heading: String
    @ViewBuilder let content: Content

    var body: some View {
        VStack(alignment: .leading, spacing: Spacing.xs) {
            Text(heading.uppercased())
                .font(.system(size: TypeScale.label, weight: .medium, design: .monospaced))
                .foregroundStyle(Palette.textTertiary)
            Divider()
            content
        }
        .padding(.vertical, Spacing.s)
    }
}

/// Labelled facts, each its value over a note, in its tone.
private struct ServerFacts: View {
    let facts: [ServerFact]

    var body: some View {
        ForEach(facts) { fact in
            HStack(alignment: .firstTextBaseline, spacing: Spacing.l) {
                Text(fact.label).font(.apogeeBody.weight(.medium)).frame(width: 200, alignment: .leading)
                VStack(alignment: .leading, spacing: Spacing.xxs) {
                    Text(fact.value).font(.apogeeBody).foregroundStyle(color(fact.tone)).textSelection(.enabled)
                    if let note = fact.note, !note.isEmpty {
                        Text(note).font(.apogeeSmall).foregroundStyle(Palette.textTertiary)
                    }
                }
                Spacer(minLength: 0)
            }
            .padding(.vertical, Spacing.xs)
            Divider()
        }
    }

    private func color(_ tone: ServerFact.Tone) -> Color {
        switch tone {
        case .plain: Palette.textPrimary
        case .accent: Palette.accent
        case .warning: Palette.warning
        case .error: Palette.error
        }
    }
}

/// A section's buttons.
private struct ServerActs: View {
    let acts: [ServerAct]
    let model: ServerWindowViewModel

    var body: some View {
        if !acts.isEmpty {
            HStack(spacing: Spacing.s) {
                ForEach(acts) { act in
                    Button(act.label) { Task { await model.act(act) } }
                        .disabled(model.working != nil && act == .reload)
                }
            }
            .padding(.top, Spacing.s)
        }
    }
}

/// A line under a section.
struct ServerLine: View {
    let text: String

    var body: some View {
        if !text.isEmpty {
            Text(text).font(.apogeeSmall).foregroundStyle(Palette.textSecondary).padding(.top, Spacing.xs)
        }
    }
}

/// One line in place of a part: a fallback, or a read's failure.
struct ServerNote: View {
    let text: String

    var body: some View {
        Text(text)
            .font(.apogeeBody)
            .foregroundStyle(Palette.textSecondary)
            .padding(Spacing.m)
            .frame(maxWidth: .infinity, alignment: .leading)
            .overlay(RoundedRectangle(cornerRadius: Radius.card).stroke(Palette.border))
    }
}

/// One key of How clients connect: its control, its source and whether the
/// running server waits for it.
private struct ConnectRowView: View {
    let row: ConnectRow
    let model: ServerWindowViewModel
    @State private var text = ""

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: Spacing.l) {
            Text(row.label).font(.apogeeBody.weight(.medium)).frame(width: 200, alignment: .leading)
            VStack(alignment: .leading, spacing: Spacing.xxs) {
                control
                Text(row.note).font(.apogeeSmall).foregroundStyle(row.owed ? Palette.warning : Palette.textTertiary)
            }
            Spacer(minLength: 0)
        }
        .padding(.vertical, Spacing.xs)
        .onAppear { text = model.setting(row.key) }
        .onChange(of: model.setting(row.key)) { _, value in text = value }
    }

    @ViewBuilder private var control: some View {
        switch row.key.kind {
        case .flag:
            Toggle(row.value, isOn: Binding(
                get: { model.setting(row.key) == "true" },
                set: { on in Task { await model.set(row.key, to: on ? "true" : "false") } }))
        case .choice(let words):
            Picker(row.label, selection: Binding(
                get: { model.setting(row.key) },
                set: { word in Task { await model.set(row.key, to: word) } })) {
                ForEach(words, id: \.self) { Text($0).tag($0) }
            }
            .labelsHidden()
            .fixedSize()
        case .host, .number:
            TextField(row.label, text: $text)
                .labelsHidden()
                .frame(maxWidth: 220)
                .onSubmit { Task { await model.set(row.key, to: text) } }
        }
    }
}

#if DEBUG
#Preview("Server: running as a background service") {
    ServerPlaceView(model: ServerPreview.window(.running))
        .frame(width: 820, height: 760)
}

#Preview("Server: stopped, its record left") {
    ServerPlaceView(model: ServerPreview.window(.stopped))
        .frame(width: 820, height: 640)
}

#Preview("Server: a change waiting for a restart") {
    ServerPlaceView(model: ServerPreview.window(.pending))
        .frame(width: 820, height: 760)
}

#Preview("Server: an older apogee") {
    ServerPlaceView(model: ServerPreview.window(.older))
        .frame(width: 820, height: 400)
}

#Preview("Server: no longer served while open") {
    ServerPlaceView(model: ServerPreview.window(.gone))
        .frame(width: 820, height: 640)
}
#Preview("A section, its line and a note") {
    VStack(alignment: .leading) {
        ServerSection(heading: "Paired") {
            ServerLine(text: "No device is paired.")
        }
        ServerNote(text: "This apogee doesn’t pair devices yet.")
    }
    .padding()
    .frame(width: 520)
}
#endif
