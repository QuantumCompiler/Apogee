import BusinessServer
import PresentationStyles
import SwiftUI

/// Devices (GUI 10d, as 10a's `server:devices` and `server:pending` draw it):
/// the paired devices, each with whose it is, when it paired and was last
/// seen, its apps and the mark; the pairings waiting, each withdrawn with
/// Cancel; Pair…, Rename… and Revoke…. Against an older `apogee`, one
/// fallback line.
struct DevicesView: View {
    @Bindable var model: ServerWindowViewModel

    private var devices: DevicesViewModel { model.devices }

    var body: some View {
        ServerPlaceScroll(place: .devices, model: model) {
            if let fallback = devices.fallback {
                ServerNote(text: fallback)
            } else if devices.list == nil {
                ProgressView().controlSize(.small)
            } else {
                ServerSection(heading: "Paired") {
                    ForEach(devices.rows) { row in
                        DeviceRowView(row: row, devices: devices)
                        Divider()
                    }
                    ForEach(devices.waiting) { row in
                        WaitingRowView(row: row, canCancel: devices.canCancel) { await devices.cancel(row.id) }
                        Divider()
                    }
                    ServerLine(text: devices.empty)
                    if !devices.canMark {
                        ServerLine(text: DevicesViewModel.olderMarkLine)
                    }
                    Button("Pair…") { Task { await devices.pair() } }
                        .padding(.top, Spacing.s)
                }
            }
        }
    }
}

/// One paired device: its name, the mark's badge, its facts, and its controls.
private struct DeviceRowView: View {
    let row: DeviceRow
    let devices: DevicesViewModel

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: Spacing.m) {
            VStack(alignment: .leading, spacing: Spacing.xxs) {
                HStack(spacing: Spacing.s) {
                    Text(row.name).font(.apogeeBody.weight(.medium))
                    if row.admin == true {
                        Text("May administer")
                            .font(.apogeeMeta.monospaced())
                            .foregroundStyle(Palette.accent)
                            .padding(.horizontal, Spacing.xs)
                            .overlay(RoundedRectangle(cornerRadius: Radius.chip).stroke(Palette.accent))
                    }
                }
                Text(row.detail).font(.apogeeSmall).foregroundStyle(Palette.textTertiary)
                if devices.canMark, let admin = row.admin {
                    Toggle(
                        "May administer from this device",
                        isOn: Binding(get: { admin }, set: { on in Task { await devices.setMark(row.name, on: on) } })
                    )
                    .toggleStyle(.checkbox)
                    .font(.apogeeSmall)
                }
            }
            Spacer(minLength: 0)
            if devices.canRename {
                Button("Rename…") { devices.rename(row.name) }.controlSize(.small)
            }
            Button("Revoke…") { devices.revoke(row.name) }.controlSize(.small)
        }
        .padding(.vertical, Spacing.s)
    }
}

/// A pairing still waiting: its words in the warning tone, and Cancel.
struct WaitingRowView: View {
    let row: WaitingRow
    let canCancel: Bool
    let cancel: @MainActor () async -> Void

    var body: some View {
        HStack {
            Text(row.words).font(.apogeeSmall).foregroundStyle(Palette.warning)
            Spacer(minLength: 0)
            if canCancel {
                Button("Cancel") { Task { await cancel() } }.controlSize(.small)
            }
        }
        .padding(.vertical, Spacing.s)
    }
}

/// A place's page: its title and lead, the offer gone where it went, its
/// content, and the line a change left.
struct ServerPlaceScroll<Content: View>: View {
    let place: ServerPlace
    let model: ServerWindowViewModel
    @ViewBuilder let content: Content

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: Spacing.s) {
                VStack(alignment: .leading, spacing: Spacing.xs) {
                    Text(place.title).font(.apogeeDisplay)
                    Text(place.lead).font(.apogeeBody).foregroundStyle(Palette.textSecondary)
                }
                .padding(.bottom, Spacing.s)
                if model.offerGone {
                    ServerNote(text: ServerWindowViewModel.goneLine)
                }
                content
                if let working = model.working {
                    Text("Running \(working)…").font(.apogeeSmall).foregroundStyle(Palette.textSecondary)
                } else if !model.said.isEmpty {
                    Text(model.said).font(.apogeeSmall).foregroundStyle(Palette.textSecondary).textSelection(.enabled)
                }
            }
            .frame(maxWidth: Layout.mediaContentMax, alignment: .leading)
            .padding(Spacing.xl)
            .frame(maxWidth: .infinity, alignment: .leading)
        }
    }
}

#if DEBUG
#Preview("Devices: paired, one marked, a code waiting") {
    DevicesView(model: ServerPreview.window(.devices))
        .frame(width: 820, height: 620)
}

#Preview("Devices: nothing paired") {
    DevicesView(model: ServerPreview.window(.devicesEmpty))
        .frame(width: 820, height: 400)
}

#Preview("Devices: a binary without the mark") {
    DevicesView(model: ServerPreview.window(.devicesUnmarked))
        .frame(width: 820, height: 520)
}

#Preview("Devices: an older apogee") {
    DevicesView(model: ServerPreview.window(.devicesOlder))
        .frame(width: 820, height: 360)
}
#Preview("A pairing waiting, with Cancel") {
    WaitingRowView(row: WaitingRow(id: "1", words: "Work Mac: waiting for its code, 3 tries left"), canCancel: true) {}
        .padding()
        .frame(width: 520)
}

#Preview("A place's page, a change's line under it") {
    ServerPlaceScroll(place: .devices, model: ServerPreview.window(.devices)) {
        ServerLine(text: "Its content draws here.")
    }
    .frame(width: 820, height: 300)
}
#endif
