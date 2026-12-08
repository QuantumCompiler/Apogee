import BusinessReads
import Foundation

/// Every line the Apogee Server window runs, in one place (GUI 10b, 10d,
/// 10e): each a verb a person types at a prompt, run by the local
/// `apogee` over pipes. The reads take `--output-format json` from the
/// runner; the commands run as typed.
public enum ServerVerbs {
    /// What this install's servers are doing (62a).
    public static let status = ["serve", "status"]
    /// The background service (62d).
    public static let service = ["serve", "service", "status"]
    /// How clients connect (62c).
    public static let settings = ["config", "get", "serve"]
    /// The config file applied to the running server (62b).
    public static let reload = ["serve", "reload"]
    /// The server installed as a launchd user agent, and started.
    public static let install = ["serve", "service", "install"]
    public static let start = ["serve", "service", "start"]
    public static let stop = ["serve", "service", "stop"]
    public static let restart = ["serve", "service", "restart"]
    public static let uninstall = ["serve", "service", "uninstall"]

    /// The words the binary's completion answers under a family: `serve`'s
    /// verbs, which say what the window may offer (the parity fixture's
    /// protocol). A completion ask, so exempt from `Argv`'s name rule.
    public static func verbs(of family: String) -> [String] {
        ["__complete", family, ""]
    }

    // MARK: - Activity and Audit (GUI 10e)

    /// Who is connected to the running server and what each credential used (62e).
    public static let activity = ["serve", "activity"]

    /// The audit log, newest first (62f), filtered by the CLI's own flags:
    /// `--actor KIND` and `--door DOOR`, each a fixed word, never a name.
    public static func audit(_ filter: AuditFilter = AuditFilter()) -> [String] {
        var options: [Argv.Option] = []
        if let actor = filter.who.actor { options.append(.value("--actor", actor)) }
        if let door = filter.kind.door { options.append(.value("--door", door)) }
        return Argv.line(["audit", "list"], options: options)
    }

    // MARK: - Devices and Apps (GUI 10d)

    /// The paired devices, their apps by device, and the pairings (59a, 62h).
    public static let devices = ["devices", "list"]
    /// The paired apps, each scope beside what it asked for (59f, 62h).
    public static let apps = ["apps", "list"]
    /// Every pairing and how it ended (62h): what the pairing sheet reads back.
    public static let pending = ["devices", "pending"]
    /// A device's pairing code minted: read for its offer, the one document
    /// that carries a live code, in the pairing sheet alone.
    public static let pair = ["devices", "pair"]

    public static func revokeDevice(_ name: String) -> [String] {
        Argv.line(["devices", "revoke"], names: [name])
    }

    public static func revokeApp(_ name: String) -> [String] {
        Argv.line(["apps", "revoke"], names: [name])
    }

    public static func renameDevice(_ name: String, to new: String) -> [String] {
        Argv.line(["devices", "rename"], names: [name, new])
    }

    public static func renameApp(_ name: String, to new: String) -> [String] {
        Argv.line(["apps", "rename"], names: [name, new])
    }

    /// 62g's mark: `devices admin NAME on|off`.
    public static func mark(_ name: String, on: Bool) -> [String] {
        Argv.line(["devices", "admin"], names: [name, on ? "on" : "off"])
    }

    /// A waiting code withdrawn (62h), by its pairing's id.
    public static func cancel(_ id: String) -> [String] {
        Argv.line(["devices", "pending", "cancel"], names: [id])
    }

    /// Grant what an app asked for at its pairing (62h).
    public static func grantRequested(_ app: String) -> [String] {
        Argv.line(["apps", "scope"], options: [.flag("--grant-requested")], names: [app])
    }

    /// One item added to an app's scope (`AppScope.Part.item`). `--allow`
    /// collects several items and eats a `--` directly after it
    /// (`Argv.endOfOptionsEaters`), so `--output-format text` -- the verb's
    /// own default -- stands between them and the name stays a name.
    public static func scope(_ app: String, allow item: String) -> [String] {
        Argv.line(["apps", "scope"], options: [.value("--allow", item), .value("--output-format", "text")], names: [app])
    }

    /// One item taken from an app's scope: `--deny` eats a `--` as `--allow` does.
    public static func scope(_ app: String, deny item: String) -> [String] {
        Argv.line(["apps", "scope"], options: [.value("--deny", item), .value("--output-format", "text")], names: [app])
    }

    /// `config set serve.<key> <value>`: the value after the end of options,
    /// as a name (`Argv`), so a host that begins with a dash stays a value.
    public static func set(_ key: ServeKey, to value: String) -> [String] {
        Argv.line(["config", "set"], names: [key.path, value])
    }
}
