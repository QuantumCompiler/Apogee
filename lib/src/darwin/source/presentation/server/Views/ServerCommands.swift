import BusinessServer
import SwiftUI

extension FocusedValues {
    /// The Apogee Server window's view-model while that window is the key
    /// window: what makes its keys live and the harness window's step aside.
    @Entry public var serverWindow: ServerWindowViewModel?
}

/// The Apogee Server window's menu items (GUI 10b, 10a's keys): its way in,
/// "Apogee Server…" on ⌥⌘S in the Apogee menu from either window while the
/// local CLI says this Mac serves -- and nothing at all otherwise, no item
/// and no key -- and its places on ⌘1… in the View menu while it is the key
/// window alone.
public struct ServerCommands: Commands {
    private let model: ServerWindowViewModel
    @FocusedValue(\.serverWindow) private var focused
    @Environment(\.openWindow) private var openWindow

    public init(model: ServerWindowViewModel) {
        self.model = model
    }

    public var body: some Commands {
        CommandGroup(after: .appSettings) {
            ForEach(ServerKeyMap.wayIn(offered: model.offered)) { way in
                Button(way.label) { openWindow(id: ServerKeyMap.windowID) }
                    .keyboardShortcut(KeyEquivalent(Character(way.key)), modifiers: [.command, .option])
            }
        }
        CommandGroup(after: .sidebar) {
            ForEach(ServerKeyMap.live(whenKey: focused != nil)) { binding in
                Button(binding.label) { focused?.perform(binding) }
                    .keyboardShortcut(KeyEquivalent(Character(binding.key)), modifiers: .command)
            }
        }
    }
}
