import BusinessServer
import PresentationStyles
import SwiftUI

/// Apps (GUI 10d, as 10a's `server:apps` draws it): each paired app, its
/// device and person, what it may use in plain words and what it asks for
/// beyond that; Scope… (the editor, with Grant), Rename… and Revoke…; an
/// app's code still waiting, with Cancel. Against an older `apogee`, one
/// fallback line.
struct AppsView: View {
    @Bindable var model: ServerWindowViewModel

    private var apps: AppsViewModel { model.apps }

    var body: some View {
        ServerPlaceScroll(place: .apps, model: model) {
            if let fallback = apps.fallback {
                ServerNote(text: fallback)
            } else if apps.list == nil {
                ProgressView().controlSize(.small)
            } else {
                ServerSection(heading: "Paired") {
                    ForEach(apps.rows) { row in
                        AppRowView(row: row, apps: apps)
                        Divider()
                    }
                    ForEach(apps.waiting) { row in
                        WaitingRowView(row: row, canCancel: apps.canCancel) { await apps.cancel(row.id) }
                        Divider()
                    }
                    ServerLine(text: apps.empty)
                }
            }
        }
    }
}

private struct AppRowView: View {
    let row: AppRow
    let apps: AppsViewModel

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: Spacing.m) {
            VStack(alignment: .leading, spacing: Spacing.xxs) {
                Text(row.name).font(.apogeeBody.weight(.medium))
                Text(row.detail).font(.apogeeSmall).foregroundStyle(Palette.textTertiary)
                Text(row.may).font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
                if !row.asks.isEmpty {
                    Text(row.asks).font(.apogeeSmall).foregroundStyle(Palette.warning)
                }
                if !row.beyond.isEmpty {
                    Text(row.beyond).font(.apogeeSmall).strikethrough().foregroundStyle(Palette.warning)
                }
            }
            Spacer(minLength: 0)
            Button("Scope…") { apps.scope(row.name) }.controlSize(.small)
            if apps.canRename {
                Button("Rename…") { apps.rename(row.name) }.controlSize(.small)
            }
            Button("Revoke…") { apps.revoke(row.name) }.controlSize(.small)
        }
        .padding(.vertical, Spacing.s)
    }
}

#if DEBUG
#Preview("Apps: paired, one asking for more") {
    AppsView(model: ServerPreview.window(.apps))
        .frame(width: 820, height: 520)
}

#Preview("Apps: a code waiting") {
    AppsView(model: ServerPreview.window(.appsWaiting))
        .frame(width: 820, height: 520)
}

#Preview("Apps: nothing paired") {
    AppsView(model: ServerPreview.window(.appsEmpty))
        .frame(width: 820, height: 360)
}

#Preview("Apps: an older apogee") {
    AppsView(model: ServerPreview.window(.appsOlder))
        .frame(width: 820, height: 360)
}
#endif
