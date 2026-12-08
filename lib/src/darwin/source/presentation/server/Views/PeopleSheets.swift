import BusinessServer
import PresentationStyles
import SwiftUI

/// Add a person (GUI 10c): a name and a preset, the CLI's own plain words and
/// disk sentence before anything is written (63h), then Add -- or the CLI's
/// refusal in its words.
struct AddPersonSheet: View {
    @Bindable var model: AddPersonViewModel
    let close: @MainActor () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: Spacing.m) {
            Text("Add a person").font(.apogeeHeading)
            Text("A member, by name, at this Mac. Their devices pair for them afterwards.")
                .font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
            TextField("Name", text: $model.name)
                .onSubmit { Task { await model.previewAdd() } }
            Picker("Preset", selection: $model.preset) {
                ForEach(PresetChoice.all) { choice in
                    Text("\(choice.title): \(choice.description)").tag(choice.word)
                }
            }
            .pickerStyle(.radioGroup)
            SheetWords(preview: model.previewStands ? model.preview : nil, refusal: model.refusal)
            HStack {
                Spacer()
                Button("Cancel") { close() }.keyboardShortcut(.cancelAction)
                Button("Say what it allows") { Task { await model.previewAdd() } }
                    .disabled(model.name.trimmingCharacters(in: .whitespaces).isEmpty)
                Button("Add") { Task { await model.add() } }.keyboardShortcut(.defaultAction).disabled(!model.canAdd)
            }
        }
        .padding(Spacing.xl)
        .frame(width: 580)
        .onChange(of: model.preset) { _, _ in Task { await model.previewAdd() } }
    }
}

/// The CLI's words a preview printed, and its disk sentence; or its refusal.
private struct SheetWords: View {
    let preview: PersonPreview?
    let refusal: String?

    var body: some View {
        if let refusal {
            Text(refusal).font(.apogeeBody).foregroundStyle(Palette.warning).textSelection(.enabled)
        } else if let preview {
            VStack(alignment: .leading, spacing: Spacing.xs) {
                Text(preview.words).font(.apogeeBody).textSelection(.enabled)
                if let disk = preview.disk {
                    Text(disk).font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
                }
                if preview.changed == false {
                    Text("Nothing would change.").font(.apogeeSmall).foregroundStyle(Palette.textTertiary)
                }
            }
            .padding(Spacing.m)
            .overlay(RoundedRectangle(cornerRadius: Radius.card).stroke(Palette.border))
        }
    }
}

/// A member's access (GUI 10c): one row per part, each item a toggle; a
/// metered backend shown as not theirs; the files root; the CLI's words
/// first, then Apply -- one `people access`.
struct AccessEditorSheet: View {
    @Bindable var model: AccessEditorViewModel
    let close: @MainActor () -> Void
    @State private var part: AppScope.Part = .backends
    @State private var entry = ""

    var body: some View {
        VStack(alignment: .leading, spacing: Spacing.m) {
            Text("\(model.person)’s access").font(.apogeeHeading)
            ScrollView {
                VStack(alignment: .leading, spacing: Spacing.s) {
                    ForEach(model.rows) { row in
                        HStack(alignment: .firstTextBaseline, spacing: Spacing.m) {
                            Text(row.title).font(.apogeeBody.weight(.medium)).frame(width: 120, alignment: .leading)
                            VStack(alignment: .leading, spacing: Spacing.xxs) {
                                if row.items.isEmpty { Text("none").foregroundStyle(Palette.textTertiary) }
                                ForEach(row.items) { item in
                                    Toggle(item.entry, isOn: Binding(get: { item.on }, set: { _ in model.toggle(row.part, item.entry) }))
                                }
                                if row.part == .backends {
                                    ForEach(model.metered, id: \.self) { backend in
                                        Text("\(backend): not theirs -- \(PeopleViewModel.meteredLine)")
                                            .font(.apogeeSmall).foregroundStyle(Palette.api)
                                    }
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
                        TextField("a backend, a collection, a command's words, goal", text: $entry).onSubmit { add() }
                        Button("Add") { add() }.disabled(entry.trimmingCharacters(in: .whitespaces).isEmpty)
                    }
                    HStack(spacing: Spacing.s) {
                        Text("Files root").font(.apogeeBody.weight(.medium)).frame(width: 120, alignment: .leading)
                        TextField("unchanged -- an absolute folder, or default", text: $model.filesRoot)
                    }
                }
            }
            .frame(maxHeight: 420)
            SheetWords(preview: model.preview, refusal: model.refusal)
            if !model.appliesWords.isEmpty {
                Text(model.appliesWords).font(.apogeeSmall).foregroundStyle(model.change.narrows ? Palette.warning : Palette.textSecondary)
            }
            HStack {
                Spacer()
                Button("Cancel") { close() }.keyboardShortcut(.cancelAction)
                Button("Say what it allows") { Task { await model.previewChange() } }.disabled(model.change.isEmpty)
                Button("Apply") { Task { await model.apply() } }.keyboardShortcut(.defaultAction).disabled(!model.canApply)
            }
        }
        .padding(Spacing.xl)
        .frame(width: 640)
    }

    private func add() {
        let typed = entry
        entry = ""
        model.add(part, typed)
    }
}

/// The household key for a member (GUI 10c): the metered backends, a limit
/// and its period, previewed then granted; a key added on standard input,
/// never shown.
struct KeyGrantSheet: View {
    @Bindable var model: KeyGrantViewModel
    let close: @MainActor () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: Spacing.m) {
            Text("The household key for \(model.person)").font(.apogeeHeading)
            Text("Billed on your key, up to the limit you set. Local models stay unlimited.")
                .font(.apogeeSmall).foregroundStyle(Palette.api)
            if model.backends.isEmpty {
                Text("No metered backend is configured.").foregroundStyle(Palette.textTertiary)
            }
            ForEach(model.backends, id: \.self) { backend in
                Toggle(backend, isOn: Binding(get: { model.chosen.contains(backend) }, set: { _ in model.toggle(backend) }))
            }
            HStack(spacing: Spacing.s) {
                Text("Limit").font(.apogeeBody.weight(.medium))
                TextField("amount", text: $model.amount).frame(width: 100)
                Picker("Unit", selection: $model.unit) {
                    Text("tokens").tag("tokens")
                    Text("estimated cost").tag("cost")
                }
                .labelsHidden().fixedSize()
                Picker("Period", selection: $model.period) {
                    ForEach(UsagePeriod.allCases) { Text("a \($0.rawValue)").tag($0) }
                }
                .labelsHidden().fixedSize()
            }
            SheetWords(preview: model.preview, refusal: model.refusal)
            Divider()
            Text("A key not yet stored").font(.apogeeBody.weight(.medium))
            HStack(spacing: Spacing.s) {
                Picker("Provider", selection: $model.provider) {
                    ForEach(KeyGrantViewModel.providers, id: \.self) { Text($0).tag($0) }
                }
                .labelsHidden().fixedSize()
                SecureField("Key", text: $model.key)
                Button("Store the key") { Task { await model.addKey() } }.disabled(model.key.isEmpty)
            }
            HStack {
                Spacer()
                Button("Cancel") { close() }.keyboardShortcut(.cancelAction)
                Button("Say what it allows") { Task { await model.previewGrant() } }.disabled(model.chosen.isEmpty)
                Button("Grant") { Task { await model.grant() } }.keyboardShortcut(.defaultAction).disabled(!model.canGrant)
            }
        }
        .padding(Spacing.xl)
        .frame(width: 600)
    }
}

#if DEBUG
#Preview("Add a person: Family, said before it is written") {
    AddPersonSheet(model: ServerPreview.addPerson(), close: {})
}

#Preview("Access: a metered backend refused") {
    AccessEditorSheet(model: ServerPreview.access(refused: true), close: {})
}

#Preview("Access: narrowed, applying now") {
    AccessEditorSheet(model: ServerPreview.access(refused: false), close: {})
}

#Preview("The household key: granted, with its limit") {
    KeyGrantSheet(model: ServerPreview.grant(), close: {})
}
#endif
