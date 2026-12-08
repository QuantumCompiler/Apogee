import BusinessSession
import PresentationStyles
import SwiftUI

/// The grant sheet (GUI 7b): a session on a paired server opened in a folder
/// of this Mac's, and the person is asked once whether that server may work
/// there -- read, edit and run commands, each call still asked on its card.
/// A folder that can never be granted says why, and offers only Not now.
struct GrantSheet: View {
    let model: SessionViewModel
    let ask: GrantRequest
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        VStack(alignment: .leading, spacing: Spacing.l) {
            Text(ask.question).font(.apogeeHeading)
            Text(ask.folder.path)
                .font(.apogeeCode)
                .foregroundStyle(Palette.textPrimary)
                .textSelection(.enabled)
                .padding(Spacing.s)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Palette.code, in: RoundedRectangle(cornerRadius: Radius.control))
            if let refusal = ask.refusal {
                Text("This folder can't be offered: \(refusal).")
                    .font(.apogeeSmall)
                    .foregroundStyle(Palette.error)
                    .fixedSize(horizontal: false, vertical: true)
            } else {
                Text("\(ask.serverName)'s model could read, edit and run commands in this folder, with this Mac's own apogee. Each call is asked on its card, marked On this Mac, and what it reads goes to \(ask.serverName). Revoke it any time in Settings › This Mac.")
                    .font(.apogeeSmall)
                    .foregroundStyle(Palette.textSecondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            Text("Not now: the session runs on \(ask.serverName)'s own tools, and this Mac's files are not offered.")
                .font(.apogeeSmall)
                .foregroundStyle(Palette.textTertiary)
                .fixedSize(horizontal: false, vertical: true)
            HStack {
                Spacer()
                Button("Not now", role: .cancel) {
                    let asked = ask
                    Task { await model.decideGrant(asked, allow: false) }
                    dismiss()
                }
                .keyboardShortcut(.cancelAction)
                if ask.refusal == nil {
                    Button("Allow") {
                        let asked = ask
                        Task { await model.decideGrant(asked, allow: true) }
                        dismiss()
                    }
                    .keyboardShortcut(.defaultAction)
                }
            }
        }
        .padding(Spacing.xl)
        .frame(width: 480)
    }
}

#if DEBUG
#Preview("Asking for a folder") {
    GrantSheet(model: SessionViewModel(starter: PreviewChats(lines: SessionPreview.mockActor, holdsStop: true)), ask: SessionPreview.grantAsk)
}

#Preview("A folder that can never be granted") {
    GrantSheet(model: SessionViewModel(starter: PreviewChats(lines: SessionPreview.mockActor, holdsStop: true)), ask: SessionPreview.grantRefused)
}
#endif
