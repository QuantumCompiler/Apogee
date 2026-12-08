import BusinessServer
import PresentationStyles
import SwiftUI

/// Audit (GUI 10e, as 10a's `server:audit` draws it): the filters by who and
/// by kind, what the log keeps, then the entries newest first -- when, who,
/// what, and how it ended, a refusal in the warning tone. Read-only: no
/// control here changes or clears the log. Against an older `apogee`, one
/// line in place of it.
struct AuditView: View {
    @Bindable var model: ServerWindowViewModel

    private var audit: AuditViewModel { model.audit }

    var body: some View {
        ServerPlaceScroll(place: .audit, model: model) {
            if let fallback = audit.fallback {
                ServerNote(text: fallback)
            } else if audit.list == nil {
                ProgressView().controlSize(.small)
            } else {
                Picker("Who", selection: Binding(get: { audit.filter.who }, set: { who in Task { await audit.choose(who: who) } })) {
                    ForEach(AuditViewModel.whoWords, id: \.0) { Text($0.1).tag($0.0) }
                }
                .pickerStyle(.segmented)
                .fixedSize()
                Picker("Kind", selection: Binding(get: { audit.filter.kind }, set: { kind in Task { await audit.choose(kind: kind) } })) {
                    ForEach(AuditViewModel.kindWords, id: \.0) { Text($0.1).tag($0.0) }
                }
                .pickerStyle(.segmented)
                .fixedSize()
                HonestyLine(text: audit.keeps)
                ServerSection(heading: "Newest first") {
                    Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: Spacing.m, verticalSpacing: Spacing.xs) {
                        GridRow {
                            ForEach(["When", "Who", "What", "Outcome"], id: \.self) {
                                Text($0).font(.apogeeSmall.weight(.medium)).foregroundStyle(Palette.textTertiary)
                            }
                        }
                        ForEach(audit.rows) { row in
                            GridRow {
                                Text(row.time).font(.apogeeSmall.monospaced()).foregroundStyle(Palette.textSecondary)
                                Text(row.who).font(.apogeeSmall)
                                Text(row.what).font(.apogeeSmall).textSelection(.enabled)
                                Text(row.outcome).font(.apogeeSmall).foregroundStyle(row.refused ? Palette.warning : Palette.textSecondary)
                            }
                        }
                    }
                    ServerLine(text: audit.empty)
                    ServerLine(text: audit.more)
                }
            }
        }
    }
}

#if DEBUG
#Preview("Audit: everyone, newest first") {
    AuditView(model: ServerPreview.window(.audit))
        .frame(width: 900, height: 700)
}

#Preview("Audit: the devices' alone") {
    AuditView(model: ServerPreview.window(.auditDevices))
        .frame(width: 900, height: 400)
}

#Preview("Audit: nothing recorded matches") {
    AuditView(model: ServerPreview.window(.auditEmpty))
        .frame(width: 900, height: 320)
}

#Preview("Audit: an older apogee") {
    AuditView(model: ServerPreview.window(.auditOlder))
        .frame(width: 900, height: 320)
}
#endif
