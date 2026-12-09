import PresentationShell
import PresentationStyles
import SwiftUI
import UniformTypeIdentifiers

/// Settings › Connections (GUI 7a): This Mac and the paired servers, each
/// used, tested, opened in a window of its own or forgotten, and Pair….
struct ConnectionsPane: View {
    @Bindable var model: ConnectionsSettings

    var body: some View {
        Text("Where this app runs Apogee: the apogee on this Mac, over its pipes, or your own apogee serve on another machine, paired once.")
            .font(.apogeeSmall)
            .foregroundStyle(Palette.textSecondary)
            .fixedSize(horizontal: false, vertical: true)
        VStack(alignment: .leading, spacing: 0) {
            ForEach(model.rows) { row in
                ConnectionRow(model: model, row: row)
                if row.id != model.rows.last?.id { Divider() }
            }
        }
        .background(Palette.card, in: RoundedRectangle(cornerRadius: Radius.card))
        .overlay(RoundedRectangle(cornerRadius: Radius.card).stroke(Palette.border))
        if model.nothingPaired {
            Text("No server paired. On the machine that serves, run apogee devices pair, then choose Pair… here.")
                .font(.apogeeSmall)
                .foregroundStyle(Palette.textTertiary)
        }
        Button("Pair…") { model.beginPairing() }
            .sheet(isPresented: $model.pairing) { PairSheet(model: model) }
            .confirmationDialog(
                model.pendingForget.map { model.forgetQuestion($0).title } ?? "",
                isPresented: Binding(get: { model.pendingForget != nil }, set: { if !$0 { model.pendingForget = nil } }),
                titleVisibility: .visible
            ) {
                // The answer is captured where the button is built (GUI M20).
                if let answer = model.pendingForget {
                    Button("Forget", role: .destructive) { model.confirmForget(answer) }
                }
                Button("Cancel", role: .cancel) { model.pendingForget = nil }
            } message: {
                Text(model.pendingForget.map { model.forgetQuestion($0).message } ?? "")
            }
    }
}

/// One connection's row: its name and line, and its acts.
struct ConnectionRow: View {
    let model: ConnectionsSettings
    let row: ConnectionsSettings.Row
    @Environment(\.openWindow) private var openWindow

    var body: some View {
        VStack(alignment: .leading, spacing: Spacing.xs) {
            HStack(spacing: Spacing.s) {
                Image(systemName: row.serverID == nil ? "laptopcomputer" : "server.rack")
                    .foregroundStyle(Palette.textSecondary)
                    .frame(width: 18)
                VStack(alignment: .leading, spacing: 2) {
                    Text(row.name).font(.apogeeBody)
                    Text(row.detail).font(.apogeeMeta).foregroundStyle(Palette.textTertiary).textSelection(.enabled)
                }
                Spacer()
                if row.inUse {
                    Text("In use")
                        .font(.apogeeMeta)
                        .foregroundStyle(Palette.accent)
                        .padding(.horizontal, Spacing.s)
                        .padding(.vertical, 2)
                        .background(Palette.selection, in: RoundedRectangle(cornerRadius: Radius.tag))
                } else {
                    Button("Use") { model.choose(row) }
                }
                if let id = row.serverID {
                    Button("Test") { Task { await model.test(row) } }
                    Button("New Window") { openWindow(id: ConnectionState.serverWindow, value: id) }
                    Button("Forget…") { model.pendingForget = row }
                }
            }
            if let id = row.serverID, let line = model.tested[id] {
                Text(line)
                    .font(.apogeeMeta)
                    .foregroundStyle(model.testFailed.contains(id) ? Palette.error : Palette.textSecondary)
                    .textSelection(.enabled)
                    .padding(.leading, 26)
            }
        }
        .padding(Spacing.m)
    }
}

/// Pair with a server: a code and an address, or a QR code's image; then the
/// server's name and pin, compared before the person agrees.
struct PairSheet: View {
    @Bindable var model: ConnectionsSettings
    @State private var choosing = false
    @State private var dropping = false

    var body: some View {
        VStack(alignment: .leading, spacing: Spacing.m) {
            Text("Pair with a server").font(.apogeeHeading)
            switch model.step {
            case .confirming(let name, let pinGroups):
                confirm(name: name, pinGroups: pinGroups)
            case .entering, .working:
                offer
            }
            if let refusal = model.refusal {
                Text(refusal)
                    .font(.apogeeSmall)
                    .foregroundStyle(Palette.error)
                    .textSelection(.enabled)
                    .fixedSize(horizontal: false, vertical: true)
            }
            if case .working(let line) = model.step {
                HStack(spacing: Spacing.s) {
                    ProgressView().controlSize(.small)
                    Text(line).font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
                }
            }
            HStack {
                Spacer()
                Button("Cancel", role: .cancel) { model.cancelPairing() }
                    .keyboardShortcut(.cancelAction)
                if case .confirming = model.step {
                    Button("Pair") { Task { await model.pair() } }
                        .keyboardShortcut(.defaultAction)
                } else {
                    Button("Connect") { Task { await model.connect() } }
                        .keyboardShortcut(.defaultAction)
                        .disabled(!model.canConnect)
                }
            }
        }
        .padding(Spacing.xl)
        .frame(width: 480)
        .fileImporter(isPresented: $choosing, allowedContentTypes: [.image]) { result in
            if case .success(let url) = result { model.readImage(url) }
        }
    }

    @ViewBuilder private var offer: some View {
        Picker("", selection: $model.way) {
            ForEach(ConnectionsSettings.Way.allCases) { way in Text(way.title).tag(way) }
        }
        .pickerStyle(.segmented)
        .labelsHidden()
        switch model.way {
        case .code:
            TextField("Pairing code", text: $model.code, prompt: Text("XXXXX-XXXXX"))
                .textFieldStyle(.roundedBorder)
                .font(.apogeeCode)
            HStack {
                TextField("Address", text: $model.address, prompt: Text("studio.local or 192.168.1.20"))
                    .textFieldStyle(.roundedBorder)
                TextField("Port", text: $model.port)
                    .textFieldStyle(.roundedBorder)
                    .frame(width: 80)
            }
            Text("On the server, run apogee devices pair. It prints the code, its addresses, the port and the pin.")
                .font(.apogeeMeta)
                .foregroundStyle(Palette.textTertiary)
        case .qr:
            VStack(spacing: Spacing.s) {
                Image(systemName: "qrcode.viewfinder").font(.system(size: 28)).foregroundStyle(Palette.textTertiary)
                Text("Drop a screenshot or photo of the QR code here").font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
                Button("Choose an image…") { choosing = true }
            }
            .frame(maxWidth: .infinity, minHeight: 120)
            .background(dropping ? Palette.selection : Palette.control, in: RoundedRectangle(cornerRadius: Radius.card))
            .dropDestination(for: URL.self) { urls, _ in
                guard let url = urls.first else { return false }
                model.readImage(url)
                return true
            } isTargeted: { dropping = $0 }
            if let line = model.scannedLine {
                Text(line).font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
            }
        }
    }

    @ViewBuilder private func confirm(name: String, pinGroups: String) -> some View {
        Text("Server: \(name)").font(.apogeeBody)
        Text("Pin: \(pinGroups)").font(.apogeeCode).textSelection(.enabled)
        Text("Compare the pin with the server's start line (apogee serve: TLS pin sha256//…). Pair only if they match.")
            .font(.apogeeSmall)
            .foregroundStyle(Palette.textSecondary)
            .fixedSize(horizontal: false, vertical: true)
    }
}

#if DEBUG
#Preview("Connections: nothing paired") {
    VStack(alignment: .leading, spacing: Spacing.xl) { ConnectionsPane(model: ConnectionsPreview.settings()) }
        .padding(Spacing.xl)
        .frame(width: 680)
}

#Preview("Connections: a server paired, This Mac in use") {
    VStack(alignment: .leading, spacing: Spacing.xl) {
        ConnectionsPane(model: ConnectionsPreview.settings(servers: [ConnectionsPreview.studio]))
    }
    .padding(Spacing.xl)
    .frame(width: 680)
}

#Preview("Connections: the server in use, tested") {
    let model = ConnectionsPreview.settings(servers: [ConnectionsPreview.studio], inUse: "studio")
    VStack(alignment: .leading, spacing: Spacing.xl) { ConnectionsPane(model: model) }
        .padding(Spacing.xl)
        .frame(width: 680)
        .task { if let row = model.rows.last { await model.test(row) } }
}

#Preview("Connections: a server that cannot be reached") {
    let model = ConnectionsPreview.settings(PreviewServer(reachable: false), servers: [ConnectionsPreview.studio])
    VStack(alignment: .leading, spacing: Spacing.xl) { ConnectionsPane(model: model) }
        .padding(Spacing.xl)
        .frame(width: 680)
        .task { if let row = model.rows.last { await model.test(row) } }
}

#Preview("Connection row: a paired server") {
    let model = ConnectionsPreview.settings(servers: [ConnectionsPreview.studio])
    ConnectionRow(model: model, row: model.rows[1]).frame(width: 640)
}

#Preview("Pair: a code and an address") {
    PairSheet(model: ConnectionsPreview.typed(ConnectionsPreview.settings()))
}

#Preview("Pair: a QR code read") {
    let model = ConnectionsPreview.settings()
    PairSheet(model: model)
        .task {
            model.beginPairing()
            model.way = .qr
            model.readImage(URL(fileURLWithPath: "/tmp/pair.png"))
        }
}

#Preview("Pair: the server's name and pin, to compare") {
    let model = ConnectionsPreview.typed(ConnectionsPreview.settings())
    PairSheet(model: model).task { await model.connect() }
}

#Preview("Pair: a server on the other channel") {
    let model = ConnectionsPreview.typed(ConnectionsPreview.settings(PreviewServer(channel: "release")))
    PairSheet(model: model)
        .task {
            await model.connect()
            await model.pair()
        }
}

#Preview("Pair: this Mac's own address") {
    let model = ConnectionsPreview.typed(ConnectionsPreview.settings(), host: "localhost")
    PairSheet(model: model).task { await model.connect() }
}
#endif
