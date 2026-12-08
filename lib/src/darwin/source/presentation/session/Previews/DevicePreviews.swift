#if DEBUG
import BusinessSession
import DataProtocol
import Foundation

/// The device child's questions for this module's previews (GUI 7b), copied
/// byte for byte from tests/data/protocol/Fixtures/device-child.jsonl
/// (scripts/capture-device-fixture.sh), and the relay's own card for a read
/// as `DeviceSession` builds it.
enum DeviceDocuments {
    /// device-child.jsonl, line 4: a write, asked with its diff.
    static let edit = #"""
{"detail":"--- a/notes.md\n+++ b/notes.md\n@@ -1 +1,2 @@\n - buy milk\n+- call home\n","kind":"permission","questions":[{"header":"Permission","multi_select":false,"options":[{"description":"Allow this once","label":"yes"},{"description":"Deny","label":"no"},{"description":"Allow, and remember it in the config","label":"always"},{"description":"Allow for the rest of this session","label":"session"}],"question":"Allow write_file on notes.md?"}],"target":"notes.md","tool":"write_file","tool_call_id":"dt-2","type":"question"}
"""#
    /// device-child.jsonl, line 7: a command.
    static let command = #"""
{"detail":"echo hi\ncwd: /Users/me/project","kind":"permission","questions":[{"header":"Permission","multi_select":false,"options":[{"description":"Allow this once","label":"yes"},{"description":"Deny","label":"no"},{"description":"Allow, and remember it in the config","label":"always"},{"description":"Allow for the rest of this session","label":"session"}],"question":"Allow run_command on echo hi?"}],"target":"echo hi","tool":"run_command","tool_call_id":"dt-3","type":"question"}
"""#
    /// The relay's card for a read, which the child's gate never asks about.
    static let read = #"""
{"detail":"what read_file reads in project goes to studio.local","kind":"permission","on_this_mac":true,"outbound":true,"questions":[{"header":"Permission","multi_select":false,"options":[{"description":"Allow this once","label":"yes"},{"description":"Allow for the rest of this session","label":"session"},{"description":"Deny","label":"no"}],"question":"Allow read_file on notes.md?"}],"target":"notes.md","tool":"read_file","tool_call_id":"dt-1","type":"question"}
"""#
}

extension SessionPreview {
    enum DeviceCall { case edit, read, command }

    /// A card of this Mac's, standing -- or closed, as a Revoke leaves it.
    static func onThisMac(_ call: DeviceCall, closed: Bool = false) -> PermissionCard {
        let line =
            switch call {
            case .edit: DeviceDocuments.edit
            case .read: DeviceDocuments.read
            case .command: DeviceDocuments.command
            }
        var fields = JSONValue.parse(line)!.objectValue!
        fields[DeviceMarks.onThisMac] = .bool(true)
        guard case .question(let question) = EventDecoder.decode(line: JSONValue.object(fields).serialized).kind else {
            fatalError("not a question")
        }
        var card = PermissionCard(question: question, answer: nil, onThisMac: true)
        card.closed = closed
        return card
    }

    /// A served session's ask for its folder.
    static let grantAsk = GrantRequest(
        serverID: "S1", serverName: "studio.local", folder: URL(fileURLWithPath: "/Users/me/project"), refusal: nil)

    /// The same ask for a folder that can never be granted.
    static let grantRefused = GrantRequest(
        serverID: "S1", serverName: "studio.local", folder: URL(fileURLWithPath: "/Users/me"),
        refusal: "/Users/me is the home folder: grant a project folder")
}
#endif
