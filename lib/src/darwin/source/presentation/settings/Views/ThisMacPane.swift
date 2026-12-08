import PresentationStyles
import SwiftUI

/// Settings › This Mac (GUI 7b): each folder this Mac offers a paired
/// server -- the server, the folder, the day it was granted -- with Revoke,
/// which takes effect at once.
struct ThisMacPane: View {
    let model: ThisMacSettings

    var body: some View {
        Text("The folders this Mac offers its paired servers. A session on a server reads, edits and runs commands in a granted folder through this Mac's own apogee, each call asked here as this Mac's permissions say.")
            .font(.apogeeSmall)
            .foregroundStyle(Palette.textSecondary)
            .fixedSize(horizontal: false, vertical: true)
        if model.rows.isEmpty {
            Text("No folder granted. A session on a server asks for the folder it opens in, once.")
                .font(.apogeeSmall)
                .foregroundStyle(Palette.textTertiary)
        } else {
            VStack(alignment: .leading, spacing: 0) {
                ForEach(model.rows) { row in
                    HStack(spacing: Spacing.s) {
                        Image(systemName: "folder").foregroundStyle(Palette.textSecondary).frame(width: 18)
                        VStack(alignment: .leading, spacing: 2) {
                            Text(row.folder).font(.apogeeBody).textSelection(.enabled)
                            Text("\(row.server) · granted \(row.granted.formatted(date: .abbreviated, time: .omitted))")
                                .font(.apogeeMeta)
                                .foregroundStyle(Palette.textTertiary)
                        }
                        Spacer()
                        Button("Revoke") { model.revoke(row) }
                    }
                    .padding(Spacing.m)
                    if row.id != model.rows.last?.id { Divider() }
                }
            }
            .background(Palette.card, in: RoundedRectangle(cornerRadius: Radius.card))
            .overlay(RoundedRectangle(cornerRadius: Radius.card).stroke(Palette.border))
        }
    }
}

#if DEBUG
#Preview("This Mac: a server paired, nothing granted") {
    VStack(alignment: .leading, spacing: Spacing.xl) { ThisMacPane(model: ThisMacPreview.settings(grants: [])) }
        .padding(Spacing.xl)
        .frame(width: 680)
}

#Preview("This Mac: two folders granted") {
    VStack(alignment: .leading, spacing: Spacing.xl) { ThisMacPane(model: ThisMacPreview.settings()) }
        .padding(Spacing.xl)
        .frame(width: 680)
}

#Preview("This Mac: a grant revoked") {
    let model = ThisMacPreview.settings()
    VStack(alignment: .leading, spacing: Spacing.xl) { ThisMacPane(model: model) }
        .padding(Spacing.xl)
        .frame(width: 680)
        .task { if let row = model.rows.first { model.revoke(row) } }
}
#endif
