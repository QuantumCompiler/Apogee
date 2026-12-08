import BusinessServer
import PresentationStyles
import SwiftUI

/// The pairing sheet (GUI 10d, 10a's `server:pair`), the only place a code
/// shows: the code, the QR code the Mac draws from the offer's payload, where
/// to connect, the pin, the expiry counted down from the CLI's own, then
/// "Paired as". Cancel withdraws a code still waiting; Done closes it paired.
struct PairSheet: View {
    let model: PairingViewModel
    let close: @MainActor () async -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: Spacing.l) {
            VStack(alignment: .leading, spacing: Spacing.xxs) {
                Text(model.title).font(.apogeeHeading)
                Text("The code shows here, at this Mac, and nowhere else.").font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
            }
            if let code = model.code {
                HStack(alignment: .center, spacing: Spacing.l) {
                    if let payload = model.qrPayload {
                        PairingQRCode(payload: payload).frame(width: 132, height: 132)
                    }
                    VStack(alignment: .leading, spacing: Spacing.xs) {
                        Text("PAIRING CODE").font(.system(size: TypeScale.label, weight: .medium, design: .monospaced))
                            .foregroundStyle(Palette.textTertiary)
                        Text(code).font(.system(size: TypeScale.scaled(TypeScale.h2), weight: .semibold, design: .monospaced))
                            .textSelection(.enabled)
                        TimelineView(.periodic(from: .now, by: 1)) { context in
                            Text(model.expiryWords(at: context.date)).font(.apogeeSmall).foregroundStyle(Palette.textTertiary)
                        }
                    }
                }
                if model.qrPayload == nil {
                    Text(PairingViewModel.noQRLine).font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
                }
                SheetFact(label: "Connect to", value: model.whereLine)
                SheetFact(label: "Certificate pin", value: model.pin)
            }
            Text(model.words)
                .font(.apogeeBody)
                .foregroundStyle(model.isPaired ? Palette.accent : Palette.textSecondary)
            HStack {
                Spacer()
                if model.isPaired {
                    Button("Done") { Task { await close() } }.keyboardShortcut(.defaultAction)
                } else {
                    Button("Cancel") { Task { await close() } }.keyboardShortcut(.cancelAction)
                }
            }
        }
        .padding(Spacing.xl)
        .frame(width: 580)
    }
}

/// A label and its value, as the sheets draw them.
private struct SheetFact: View {
    let label: String
    let value: String

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: Spacing.m) {
            Text(label).font(.apogeeBody.weight(.medium)).frame(width: 140, alignment: .leading)
            Text(value).font(.apogeeCode).foregroundStyle(Palette.textSecondary).textSelection(.enabled)
            Spacer(minLength: 0)
        }
        Divider()
    }
}

/// An app's scope (GUI 10d, 10a's `server:scope`): part by part what it may
/// use, each item with a way to take it away, what it asks for beyond that,
/// an item added, the ceiling, and Grant what it asked for.
struct ScopeSheet: View {
    let model: ScopeEditorViewModel
    let close: @MainActor () -> Void
    @State private var part: AppScope.Part = .backends
    @State private var entry = ""

    var body: some View {
        VStack(alignment: .leading, spacing: Spacing.m) {
            VStack(alignment: .leading, spacing: Spacing.xxs) {
                Text(model.app).font(.apogeeHeading)
                Text(model.subtitle).font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
            }
            if model.gone {
                Text("\(model.app) is no longer paired.").font(.apogeeBody).foregroundStyle(Palette.textSecondary)
            } else {
                ForEach(model.rows) { row in
                    HStack(alignment: .firstTextBaseline, spacing: Spacing.m) {
                        Text(row.title).font(.apogeeBody.weight(.medium)).frame(width: 120, alignment: .leading)
                        VStack(alignment: .leading, spacing: Spacing.xxs) {
                            if row.allowed.isEmpty {
                                Text("none").font(.apogeeBody).foregroundStyle(Palette.textTertiary)
                            }
                            ForEach(row.allowed, id: \.self) { item in
                                HStack(spacing: Spacing.xs) {
                                    Text(item).font(.apogeeBody)
                                    Button {
                                        Task { await model.remove(row.part, item) }
                                    } label: {
                                        Image(systemName: "minus.circle")
                                    }
                                    .buttonStyle(.borderless)
                                    .help("Take \(item) away")
                                }
                            }
                            if !row.asks.isEmpty {
                                Text("Asks for: \(row.asks.joined(separator: ", "))").font(.apogeeSmall).foregroundStyle(Palette.warning)
                            }
                        }
                        Spacer(minLength: 0)
                    }
                    Divider()
                }
                HStack(spacing: Spacing.s) {
                    Picker("Part", selection: $part) {
                        ForEach(AppScope.Part.allCases) { Text($0.words).tag($0) }
                    }
                    .labelsHidden()
                    .fixedSize()
                    TextField("a name, a tool class, a command's words", text: $entry)
                        .onSubmit { add() }
                    Button("Add") { add() }.disabled(entry.trimmingCharacters(in: .whitespaces).isEmpty)
                }
                Text(model.ceiling).font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
                if !model.beyond.isEmpty {
                    Text(model.beyond).font(.apogeeSmall).strikethrough().foregroundStyle(Palette.warning)
                }
            }
            HStack {
                Spacer()
                Button("Close") { close() }.keyboardShortcut(.cancelAction)
                if model.canGrant {
                    Button("Grant what it asked for") { Task { await model.grant() } }.keyboardShortcut(.defaultAction)
                }
            }
        }
        .padding(Spacing.xl)
        .frame(width: 580)
    }

    private func add() {
        let typed = entry
        entry = ""
        Task { await model.add(part, typed) }
    }
}

/// Rename a device or an app: its new name, unique ignoring case, as the CLI
/// says; the change read back.
struct RenameSheet: View {
    let subject: RenameSubject
    let rename: @MainActor (String) async -> Void
    let cancel: @MainActor () -> Void
    @State private var name = ""

    var body: some View {
        VStack(alignment: .leading, spacing: Spacing.m) {
            Text("Rename \(subject.name)").font(.apogeeHeading)
            Text(note)
            .font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
            TextField("New name", text: $name).onSubmit { done() }
            HStack {
                Spacer()
                Button("Cancel") { cancel() }.keyboardShortcut(.cancelAction)
                Button("Rename") { done() }.keyboardShortcut(.defaultAction)
                    .disabled(name.trimmingCharacters(in: .whitespaces).isEmpty)
            }
        }
        .padding(Spacing.xl)
        .frame(width: 420)
        .onAppear { name = subject.name }
    }

    private var note: String {
        switch subject.kind {
        case .device: "From its next request; its token is unchanged and its apps name it anew."
        case .app: "From its next request; its token and scope are unchanged."
        case .person, .owner: "Every device and app stays theirs."
        }
    }

    private func done() {
        let typed = name
        Task { await rename(typed) }
    }
}

#if DEBUG
#Preview("Pair: the code waiting, with its QR code") {
    PairSheet(model: ServerPreview.pairing(.waiting), close: {})
}

#Preview("Pair: paired") {
    PairSheet(model: ServerPreview.pairing(.paired), close: {})
}

#Preview("Pair: an older apogee") {
    PairSheet(model: ServerPreview.pairing(.older), close: {})
}

#Preview("Scope: an app asking for more") {
    ScopeSheet(model: ServerPreview.scope(), close: {})
}

#Preview("Rename a member") {
    RenameSheet(subject: RenameSubject(.person, "bob"), rename: { _ in }, cancel: {})
}

#Preview("Rename a device") {
    RenameSheet(subject: RenameSubject(.device, "Sam's iPhone"), rename: { _ in }, cancel: {})
}
#endif
