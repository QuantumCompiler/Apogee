import BusinessReads
import Foundation

/// Every line the Apogee Server window runs, in one place (GUI 10b; 10d and
/// 10e add theirs): each a verb a person types at a prompt, run by the local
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

    /// `config set serve.<key> <value>`: the value after the end of options,
    /// as a name (`Argv`), so a host that begins with a dash stays a value.
    public static func set(_ key: ServeKey, to value: String) -> [String] {
        Argv.line(["config", "set"], names: [key.path, value])
    }
}
