import BusinessServer
import PresentationStyles
import SwiftUI

/// A member's page (GUI 10c, as 10a's `server:member` draws it): the honesty
/// line, then six parts in 10a's order -- Access (with their standing
/// answers), Devices and apps, Cloud key, Usage, Personal data, Tasks -- each
/// part whose verb the binary lacks one line instead. Metadata only.
struct MemberPage: View {
    @Bindable var model: ServerWindowViewModel

    private var people: PeopleViewModel { model.people }

    var body: some View {
        ServerPlaceScroll(place: .people, model: model) {
            if let member = people.member {
                HStack(alignment: .firstTextBaseline) {
                    Button("‹ People") { people.close() }.buttonStyle(.borderless)
                    Spacer()
                    if people.canRename {
                        Button("Rename…") { people.rename(member.name) }.controlSize(.small)
                    }
                    if people.canRemove {
                        Button("Remove…") { people.remove(member.name) }.controlSize(.small)
                    }
                }
                VStack(alignment: .leading, spacing: Spacing.xxs) {
                    Text(member.name).font(.apogeeHeading)
                    Text(people.subtitle).font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
                }
                HonestyLine(text: people.honesty)
                ServerSection(heading: "Access") {
                    ForEach(people.accessParts) { part in
                        HStack(alignment: .firstTextBaseline, spacing: Spacing.m) {
                            Text(part.title).font(.apogeeBody.weight(.medium)).frame(width: 140, alignment: .leading)
                            Text(part.items).font(.apogeeBody).foregroundStyle(Palette.textSecondary)
                            Spacer(minLength: 0)
                        }
                    }
                    PageLines(lines: people.grantLines)
                    HStack {
                        Button("Edit access…") { Task { await people.editAccess(member.name) } }.controlSize(.small)
                        if people.canForgetGrants {
                            Button("Forget their standing answers…") { people.forgetGrants(member.name) }.controlSize(.small)
                        }
                    }
                }
                ServerSection(heading: "Devices and apps") {
                    PageLines(lines: people.deviceLines + people.appLines)
                    if people.deviceLines.isEmpty && people.appLines.isEmpty {
                        ServerLine(text: "Nothing paired for \(member.name) yet.")
                    }
                    Button("Pair a device for \(member.name)…") { Task { await people.pairDevice(for: member.name) } }.controlSize(.small)
                }
                ServerSection(heading: "Cloud key") {
                    PageLines(lines: people.keyLines + [people.grantLine])
                    HStack {
                        Button(people.hasGrant ? "Change the grant…" : "Grant the household key…") {
                            Task { await people.grantKey(member.name) }
                        }
                        .controlSize(.small)
                        if people.hasGrant {
                            Button("Take it away…") { people.revokeGrant(member.name) }.controlSize(.small)
                        }
                    }
                }
                ServerSection(heading: "Usage") {
                    Picker("Period", selection: Binding(get: { people.period }, set: { period in Task { await people.choose(period: period) } })) {
                        ForEach(UsagePeriod.allCases) { Text("This \($0.rawValue)").tag($0) }
                    }
                    .pickerStyle(.segmented)
                    .fixedSize()
                    PageLines(lines: people.usageLines)
                }
                ServerSection(heading: "Personal data") {
                    PageLines(lines: people.dataLines)
                }
                ServerSection(heading: "Tasks") {
                    ForEach(people.taskLines, id: \.key) { line in
                        TaskLimitRow(key: line.key, value: line.value) { value in await people.setTaskLimit(line.key, to: value) }
                    }
                    ServerLine(text: people.tasksNote)
                }
            }
        }
    }
}

/// A page's lines, each in its tone: billed in `model.api`, beyond struck through.
struct PageLines: View {
    let lines: [PageLine]

    var body: some View {
        ForEach(lines) { line in
            switch line.tone {
            case .plain: Text(line.text).font(.apogeeBody).foregroundStyle(Palette.textSecondary)
            case .billed: Text(line.text).font(.apogeeBody).foregroundStyle(Palette.api)
            case .warning: Text(line.text).font(.apogeeBody).foregroundStyle(Palette.warning)
            case .beyond: Text(line.text).font(.apogeeSmall).strikethrough().foregroundStyle(Palette.warning)
            }
        }
    }
}

/// One task limit: its words and its value, set on Return.
private struct TaskLimitRow: View {
    let key: TaskLimitKey
    let value: String
    let set: @MainActor (String) async -> Void
    @State private var text = ""

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: Spacing.m) {
            Text(key.words).font(.apogeeBody.weight(.medium)).frame(width: 280, alignment: .leading)
            TextField(key.path, text: $text).labelsHidden().frame(width: 80)
                .onSubmit {
                    let typed = text
                    Task { await set(typed) }
                }
            Text(key.path).font(.apogeeCode).foregroundStyle(Palette.textTertiary)
            Spacer(minLength: 0)
        }
        .onAppear { text = value }
        .onChange(of: value) { _, new in text = new }
    }
}

#if DEBUG
#Preview("A member: Family, edited, with the household key under its limit") {
    MemberPage(model: ServerPreview.window(.member("bob")))
        .frame(width: 860, height: 1100)
}

#Preview("A member: the household key at its limit") {
    MemberPage(model: ServerPreview.window(.memberAtLimit))
        .frame(width: 860, height: 1100)
}

#Preview("A member: Family") {
    MemberPage(model: ServerPreview.window(.member("erin")))
        .frame(width: 860, height: 1000)
}

#Preview("A member: Limited, nothing kept") {
    MemberPage(model: ServerPreview.window(.member("carol")))
        .frame(width: 860, height: 1000)
}

#Preview("A page's lines: plain, billed, a warning, beyond") {
    PageLines(lines: [
        PageLine("actor: 1 request, 3 tokens"), PageLine("household: 2 requests, 800 tokens · billed", .billed),
        PageLine("1 call refused at the limit", .warning), PageLine("beyond bob’s access: tool classes: read", .beyond),
    ])
    .padding()
}

#Preview("A member: an apogee without grants or task limits") {
    MemberPage(model: ServerPreview.window(.memberOlderParts))
        .frame(width: 860, height: 1000)
}
#endif
