import BusinessServer
import PresentationStyles
import SwiftUI

/// Activity (GUI 10e, as 10a's `server:activity` draws it): the honesty
/// line, then every credential -- connected first -- with its kind, whether
/// it is connected, what it is running, its requests by outcome and its use
/// per backend. Read-only, metadata only. Against an older `apogee`, or with
/// no server running, one line in place of it.
struct ActivityView: View {
    @Bindable var model: ServerWindowViewModel

    private var activity: ActivityViewModel { model.activity }

    var body: some View {
        ServerPlaceScroll(place: .activity, model: model) {
            if let fallback = activity.fallback {
                ServerNote(text: fallback)
            } else if activity.list == nil {
                ProgressView().controlSize(.small)
            } else {
                HonestyLine(text: activity.honesty)
                ServerSection(heading: activity.since) {
                    ForEach(activity.rows) { row in
                        ActivityRowView(row: row)
                        Divider()
                    }
                    ServerLine(text: activity.empty)
                }
            }
        }
    }
}

/// The line Activity and Audit carry above their rows: what the place never
/// shows, and the honest limit.
struct HonestyLine: View {
    let text: String

    var body: some View {
        if !text.isEmpty {
            Text(text).font(.apogeeSmall).foregroundStyle(Palette.textSecondary).padding(.bottom, Spacing.xs)
        }
    }
}

/// One credential: its name, kind and state over its lines.
private struct ActivityRowView: View {
    let row: ActivityFace

    var body: some View {
        VStack(alignment: .leading, spacing: Spacing.xxs) {
            HStack(alignment: .firstTextBaseline, spacing: Spacing.s) {
                Text(row.name).font(.apogeeBody.weight(.medium))
                Text(row.kind).font(.apogeeSmall).foregroundStyle(Palette.textTertiary)
                Spacer(minLength: 0)
                Text(row.state).font(.apogeeSmall).foregroundStyle(row.connected ? Palette.accent : Palette.textTertiary)
            }
            ForEach(row.running, id: \.self) { line in
                Text(line).font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
            }
            Text(row.requests).font(.apogeeSmall).foregroundStyle(Palette.textTertiary)
            ForEach(row.use, id: \.self) { line in
                Text(line).font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
            }
        }
        .padding(.vertical, Spacing.s)
    }
}

#if DEBUG
#Preview("Activity: connected, queued, revoked") {
    ActivityView(model: ServerPreview.window(.activity))
        .frame(width: 820, height: 620)
}

#Preview("Activity: as recorded") {
    ActivityView(model: ServerPreview.window(.activityRecorded))
        .frame(width: 820, height: 520)
}

#Preview("Activity: nobody yet") {
    ActivityView(model: ServerPreview.window(.activityIdle))
        .frame(width: 820, height: 320)
}

#Preview("Activity: no server running") {
    ActivityView(model: ServerPreview.window(.activityNoServer))
        .frame(width: 820, height: 320)
}

#Preview("Activity: an older apogee") {
    ActivityView(model: ServerPreview.window(.activityOlder))
        .frame(width: 820, height: 320)
}

#Preview("The honesty line") {
    HonestyLine(text: ActivityViewModel.honestyLine)
        .padding()
        .frame(width: 620)
}
#endif
