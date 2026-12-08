import BusinessServer
import PresentationStyles
import SwiftUI

/// People (GUI 10c, as 10a's `server:people` draws it): the honesty line,
/// then the owner -- Rename, never Remove -- and each member with their
/// preset, devices, apps and use against their limit, billed use marked, each
/// opening their page; Add…. A member's page replaces the list while it is
/// open. Against an older `apogee`, one fallback line.
struct PeopleView: View {
    @Bindable var model: ServerWindowViewModel

    private var people: PeopleViewModel { model.people }

    var body: some View {
        if people.member != nil {
            MemberPage(model: model)
        } else {
            ServerPlaceScroll(place: .people, model: model) {
                if let fallback = people.fallback {
                    ServerNote(text: fallback)
                } else if people.list == nil {
                    ProgressView().controlSize(.small)
                } else {
                    HonestyLine(text: people.honesty)
                    ServerSection(heading: "People") {
                        ForEach(people.rows) { row in
                            PersonRowView(row: row, people: people)
                            Divider()
                        }
                        ServerLine(text: people.empty)
                    }
                    if people.canAdd {
                        Button("Add a person…") { people.add() }
                    }
                }
            }
        }
    }
}

/// One person: name, standing, devices and apps, use; Open, Rename, Remove.
private struct PersonRowView: View {
    let row: PersonRow
    let people: PeopleViewModel

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: Spacing.m) {
            VStack(alignment: .leading, spacing: Spacing.xxs) {
                HStack(alignment: .firstTextBaseline, spacing: Spacing.s) {
                    Text(row.name).font(.apogeeBody.weight(.medium))
                    Text(row.standing).font(.apogeeSmall).foregroundStyle(Palette.textTertiary)
                }
                Text(row.devices).font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
                if !row.use.isEmpty {
                    Text(row.use).font(.apogeeSmall).foregroundStyle(row.billed ? Palette.api : Palette.textSecondary)
                }
                if !row.drift.isEmpty {
                    Text(row.drift).font(.apogeeSmall).foregroundStyle(Palette.warning)
                }
            }
            Spacer(minLength: 0)
            if !row.drift.isEmpty {
                Button("Apply the preset") { Task { await people.applyPreset(row.name) } }.controlSize(.small)
            }
            if !row.isOwner {
                Button("Open") { Task { await people.open(row.name) } }.controlSize(.small)
            }
            if people.canRename {
                Button("Rename…") { people.rename(row.name) }.controlSize(.small)
            }
            if !row.isOwner && people.canRemove {
                Button("Remove…") { people.remove(row.name) }.controlSize(.small)
            }
        }
        .padding(.vertical, Spacing.s)
    }
}

#if DEBUG
#Preview("People: the owner alone") {
    PeopleView(model: ServerPreview.window(.peopleOwner))
        .frame(width: 820, height: 420)
}

#Preview("People: a household") {
    PeopleView(model: ServerPreview.window(.people))
        .frame(width: 820, height: 640)
}

#Preview("People: a small team") {
    PeopleView(model: ServerPreview.window(.peopleTeam))
        .frame(width: 820, height: 860)
}

#Preview("People: an older apogee") {
    PeopleView(model: ServerPreview.window(.peopleOlder))
        .frame(width: 820, height: 320)
}

#Preview("People: a failed read") {
    PeopleView(model: ServerPreview.window(.peopleFailed))
        .frame(width: 820, height: 320)
}
#endif
