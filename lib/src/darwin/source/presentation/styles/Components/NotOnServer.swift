import SwiftUI

/// The one "not on this server" state (GUI 7c): a place, sheet or button a
/// server cannot serve says why in a line -- the reason, and the server's
/// version where that is the reason -- never by failing. Every place draws it
/// the same, given its words.
public struct NotOnServerNote: View {
    private let text: String

    /// `text` is the whole line, as the place's view-model says it.
    public init(_ text: String) {
        self.text = text
    }

    public var body: some View {
        Label {
            Text(text)
                .font(.apogeeSmall)
                .foregroundStyle(Palette.textSecondary)
                .fixedSize(horizontal: false, vertical: true)
        } icon: {
            Image(systemName: "server.rack").foregroundStyle(Palette.textTertiary)
        }
        .padding(Spacing.m)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(Palette.card, in: RoundedRectangle(cornerRadius: Radius.row))
    }
}

/// A path a sheet hands a command while the place works against a server
/// (GUI 7c): typed, a path on the server, since this Mac's open panel names
/// this Mac's files -- never the server's.
public struct ServerPathField: View {
    private let title: String
    @Binding private var path: String

    /// `title` names what the path is: "The folder on the server".
    public init(_ title: String, path: Binding<String>) {
        self.title = title
        _path = path
    }

    public var body: some View {
        VStack(alignment: .leading, spacing: Spacing.xs) {
            TextField(title, text: $path)
                .textFieldStyle(.roundedBorder)
                .font(.apogeeBody.monospaced())
            Text("A path on the server, as it would be typed at its own prompt.")
                .font(.apogeeMeta)
                .foregroundStyle(Palette.textTertiary)
        }
    }
}

/// A sheet's optional path, its row as each sheet draws it: on this Mac
/// the chosen file and Choose… or Clear; on a server a typed path there
/// (GUI 7c), since this Mac's open panel never names the server's files.
public struct PathChoice: View {
    private let label: String
    @Binding private var path: String?
    private let onServer: Bool
    private let choose: () -> Void

    public init(_ label: String, path: Binding<String?>, onServer: Bool, choose: @escaping () -> Void) {
        self.label = label
        _path = path
        self.onServer = onServer
        self.choose = choose
    }

    public var body: some View {
        LabeledContent(label) {
            if onServer {
                ServerPathField(
                    "A path on the server, or none",
                    path: Binding(get: { path ?? "" }, set: { path = $0.isEmpty ? nil : $0 }))
            } else {
                HStack {
                    Text(path ?? "none").lineLimit(1).truncationMode(.middle)
                    Button(path == nil ? "Choose…" : "Clear") {
                        if path == nil { choose() } else { path = nil }
                    }
                }
            }
        }
    }
}

#if DEBUG
#Preview("Not on this server: the media list") {
    NotOnServerNote("This server doesn't list its media yet -- what you generate runs there, and its files stay on the server (it runs apogee 0.2.4).")
        .padding(Spacing.xl)
        .frame(width: 420)
}

#Preview("A path on the server") {
    @Previewable @State var path = "~/projects/site"
    ServerPathField("The folder on the server", path: $path)
        .padding(Spacing.xl)
        .frame(width: 420)
}

#Preview("A path chosen on this Mac, and one typed for the server") {
    @Previewable @State var here: String? = "/Users/me/Pictures/seed.png"
    @Previewable @State var there: String? = nil
    Form {
        PathChoice("Seed image", path: $here, onServer: false) {}
        PathChoice("Seed image", path: $there, onServer: true) {}
    }
    .padding(Spacing.xl)
    .frame(width: 520)
}
#endif
